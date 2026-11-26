"""Build using the installed Studio toolchain; never change global environment."""
import os
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
studio = Path(os.environ.get("RTT_STUDIO_HOME", r"D:\RT-ThreadStudio"))
env = os.environ.copy()
wheel = studio / "platform/env_released/env-new/tools/scripts/offline_packages/scons-4.10.1-py3-none-any.whl"
gcc = studio / "repo/Extract/ToolChain_Support_Packages/ARM/GNU_Tools_for_ARM_Embedded_Processors/5.4.1/bin"
if not wheel.is_file() or not (gcc / "arm-none-eabi-gcc.exe").is_file():
    sys.exit("Studio toolchain not found. Set RTT_STUDIO_HOME to your Studio installation.")
env["PYTHONPATH"] = str(wheel)
env["RTT_EXEC_PATH"] = str(gcc)
env["PYTHONUTF8"] = "1"
args = sys.argv[1:] or ["-j4"]
(root / "docs").mkdir(exist_ok=True)
with (root / "docs/build.log").open("w", encoding="utf-8") as log:
    process = subprocess.Popen([sys.executable, "-X", "utf8", "-m", "SCons", *args],
                               cwd=root, env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True,
                               encoding="utf-8", errors="replace")
    for line in process.stdout:
        print(line, end="")
        log.write(line)
    code = process.wait()
if code == 0 and "--target=eclipse" in args:
    code = subprocess.call([sys.executable, "-X", "utf8", str(root / "tools/configure_studio.py")], env=env)
if code == 0 and "--target=eclipse" not in args and "-c" not in args:
    elf, binary = root / "rt-thread.elf", root / "rtthread.bin"
    if not elf.is_file() or not binary.is_file():
        sys.exit("No firmware produced; do not flash stale output.")
    print(f"Firmware: {elf}\nBinary: {binary} ({binary.stat().st_size} bytes)")
sys.exit(code)
