"""SparkLife board-to-PC voice link and DeepSeek ASR, Chat and TTS."""
import argparse
from array import array
import getpass
import http.client
import io
import json
import os
from pathlib import Path
import socket
import struct
import sys
import time
import uuid
import wave


PORT = 37420
BOARD_RATE = 16000
MAX_RECORDING = 8 * BOARD_RATE * 2
MAX_REPLY = 15 * BOARD_RATE * 2
FRAME_BYTES = 960
META = struct.Struct("!BhhI")


class VoiceError(Exception):
    pass


def exact(sock, size):
    data = bytearray()
    while len(data) < size:
        block = sock.recv(size - len(data))
        if not block:
            raise EOFError("board disconnected")
        data.extend(block)
    return bytes(data)


def wav_bytes(pcm):
    output = io.BytesIO()
    with wave.open(output, "wb") as wav:
        wav.setparams((1, 2, BOARD_RATE, 0, "NONE", "not compressed"))
        wav.writeframes(pcm)
    return output.getvalue()


def pcm_samples(pcm):
    samples = array("h")
    samples.frombytes(pcm)
    if sys.byteorder != "little":
        samples.byteswap()
    return samples


class VoiceResampler:
    """Area averaging for the 24 kHz to 16 kHz conversion, across chunk boundaries."""

    def __init__(self):
        self.tail = b""

    def feed(self, chunk, final=False):
        data = self.tail + chunk
        if final and len(data) % 2:
            raise VoiceError("incomplete TTS sample")
        if final and data and len(data) % 6:
            data += data[-2:] * ((6 - len(data) % 6) // 2)
        end = len(data) - len(data) % 6
        self.tail = data[end:]
        samples = pcm_samples(data[:end])
        out = array("h")
        for i in range(0, len(samples), 3):
            left, mid, right = samples[i:i + 3]
            out.extend(((2 * left + mid) // 3, (mid + 2 * right) // 3))
        if sys.byteorder != "little":
            out.byteswap()
        return out.tobytes()


class DeepSeekVoice:
    def __init__(self, key, voice):
        self.key = key
        self.voice = voice
        self.connection = http.client.HTTPSConnection("api.deepseek.com", timeout=12)
        self.history = []
        self.frog = None

    def post(self, path, payload, mime="application/json"):
        if isinstance(payload, dict):
            payload = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.connection.request("POST", path, body=payload, headers={
            "Authorization": "Bearer " + self.key,
            "Content-Type": mime,
        })
        response = self.connection.getresponse()
        if response.status != 200:
            status = response.status
            response.close()
            self.connection.close()
            raise VoiceError(f"{path}: HTTP {status}")
        return response

    def transcribe(self, pcm):
        boundary = uuid.uuid4().hex
        part = (f'--{boundary}\r\nContent-Disposition: form-data; name="file"; '
                'filename="voice.wav"\r\nContent-Type: audio/wav\r\n\r\n').encode("ascii")
        end = f"\r\n--{boundary}--\r\n".encode("ascii")
        body = part + wav_bytes(pcm) + end
        with self.post("/v1/tools/asr", body, f"multipart/form-data; boundary={boundary}") as response:
            text = json.load(response).get("text", "").strip()
        if not text:
            raise VoiceError("no speech recognized")
        return text

    def reply(self, text, meta):
        mask, temperature, humidity, lux = meta
        frog = bool(mask & 16)
        if frog != self.frog:
            self.frog = frog
            self.history.clear()
        context = []
        if mask & 4:
            context += [f"温度 {temperature / 10:.1f} 摄氏度", f"湿度 {humidity / 10:.1f}%"]
        if mask & 2:
            context.append(f"光照 {lux / 10:.1f} 勒克斯")
        name = "奶蛙" if frog else "小龙"
        system = (f"你是星火桌宠{name}，用自然、简短的普通话回答，最多两句、50个字，"
                  "适合直接朗读。用户询问现场环境时依据当前实测，缺少的读数就说没测到。"
                  "不要把室内实测当成室外天气。")
        system += " 当前板上传感器：" + ("，".join(context) if context else "暂无有效读数") + "。"
        user = {"role": "user", "content": text[:500]}
        with self.post("/chat/completions", {
            "model": "deepseek-flash",
            "thinking": {"type": "disabled"},
            "max_tokens": 100,
            "messages": [{"role": "system", "content": system}, *self.history, user],
            "stream": False,
        }) as response:
            answer = json.load(response)["choices"][0]["message"]["content"].strip()
        if not answer:
            raise VoiceError("empty chat reply")
        answer = answer[:160]
        self.history = (self.history + [user, {"role": "assistant", "content": answer}])[-4:]
        return answer

    def speech(self, text):
        with self.post("/v1/tools/tts", {"text": text, "voice_id": self.voice, "format": "pcm"}) as response:
            mime = response.getheader("Content-Type", "").split(";", 1)[0].strip().lower()
            if mime not in {"audio/pcm", "audio/x-pcm", "audio/l16", "application/octet-stream", "audio/raw"}:
                raise VoiceError(f"unexpected TTS content type: {mime}")
            resampler = VoiceResampler()
            while True:
                block = response.read1(4096)
                if not block:
                    break
                yield resampler.feed(block)
            yield resampler.feed(b"", final=True)


def packet(sock, kind, body=b""):
    sock.sendall(kind + struct.pack("!H", len(body)) + body)


def read_recording(sock):
    data = bytearray()
    while True:
        size, = struct.unpack("!H", exact(sock, 2))
        if size == 0xffff:
            return None
        if size == 0:
            return bytes(data)
        if size % 2 or size > FRAME_BYTES or len(data) + size > MAX_RECORDING:
            raise VoiceError("invalid recording block")
        data.extend(exact(sock, size))


def answer_request(sock, cloud, show_text):
    meta = META.unpack(exact(sock, META.size))
    pcm = read_recording(sock)
    if pcm is None:
        return
    begin = time.monotonic()
    if len(pcm) < BOARD_RATE // 2 or max((abs(x) for x in pcm_samples(pcm)), default=0) < 25:
        packet(sock, b"E", b"speech")
        print("[voice] recording too short or silent", flush=True)
        return
    try:
        text = cloud.transcribe(pcm)
        asr = time.monotonic()
        if show_text:
            print("[voice] user:", text, flush=True)
        answer = cloud.reply(text, meta)
        chat = time.monotonic()
        if show_text:
            print("[voice] dragon:", answer, flush=True)
        count = 0
        for block in cloud.speech(answer):
            if not block:
                continue
            if not count:
                print(f"[voice] first audio {time.monotonic() - begin:.2f}s "
                      f"(ASR {asr - begin:.2f}s, Chat {chat - asr:.2f}s)", flush=True)
            for i in range(0, len(block), FRAME_BYTES):
                packet(sock, b"A", block[i:i + FRAME_BYTES])
            count += len(block)
            if count > MAX_REPLY:
                raise VoiceError("TTS reply too long")
        if not count:
            raise VoiceError("empty TTS reply")
        packet(sock, b"D")
        print(f"[voice] {len(pcm) / (2 * BOARD_RATE):.2f}s in, "
              f"{count / (2 * BOARD_RATE):.2f}s out", flush=True)
    except (VoiceError, http.client.HTTPException, ValueError, KeyError, OSError) as exc:
        cloud.connection.close()
        description = str(exc) if isinstance(exc, VoiceError) else type(exc).__name__
        print(f"[voice] cloud failure: {description}", flush=True)
        packet(sock, b"E", b"cloud")


def connect(board, token, cloud, show_text):
    with socket.create_connection((board, PORT), timeout=4) as sock:
        sock.settimeout(3)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.sendall(b"SLV1" + token)
        if exact(sock, 1) != b"+":
            raise VoiceError("board rejected the LAN session token")
        print(f"[voice] connected to board {board}:{PORT}", flush=True)
        while True:
            # A short polling timeout lets Ctrl+C interrupt even while idle.
            try:
                command = exact(sock, 1)
            except socket.timeout:
                continue
            if command == b"V":
                sock.settimeout(15)
                answer_request(sock, cloud, show_text)
                sock.settimeout(3)
            elif command == b"P":
                sock.sendall(b"+")
            else:
                raise VoiceError("unrecognized board frame")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", help="board's hotspot IPv4 address")
    parser.add_argument("--token-file", type=Path, required=True, help="private binary LAN session token")
    parser.add_argument("--voice", choices=["stella", "tide"], default="stella")
    parser.add_argument("--show-text", action="store_true", help="show the transcript and reply on this PC")
    args = parser.parse_args()
    token = args.token_file.read_bytes()
    if len(token) != 16:
        parser.error("expected a 16-byte LAN session token")
    key = os.environ.get("DEEPSEEK_API_KEY") or getpass.getpass("DeepSeek API key: ")
    if not key.strip():
        parser.error("an API key is needed")
    cloud = DeepSeekVoice(key.strip(), args.voice)
    try:
        while True:
            try:
                connect(args.board, token, cloud, args.show_text)
            except (OSError, EOFError, VoiceError) as error:
                print(f"[voice] link: {error}", flush=True)
                time.sleep(2)
    except KeyboardInterrupt:
        print("[voice] stopped", flush=True)
    finally:
        cloud.connection.close()


if __name__ == "__main__":
    main()
