"""Package the self-contained Studio project and the verified SCons binary."""
from pathlib import Path
import hashlib
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
INCLUDE_DIRS = ("applications", "assets", "board", "libraries", "packages", "rt-thread", ".settings",
                "tools", "tests")
INCLUDE_FILES = (".project", ".cproject", ".config", ".gitignore", ".gitattributes",
                 "build.cmd", "cconfig.h", "FONT-LICENSE.txt", "Kconfig",
                 "makefile.targets", "README.md", "rtconfig.h", "rtconfig.py",
                 "rtconfig_preinc.h", "rtthread.bin", "SConstruct", "SConscript",
                 "docs/LCD-preview.png", "docs/验证记录.md")
BUILD_DIRS = {"__pycache__", ".git", "build", "Debug", ".metadata"}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    output = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else (
        ROOT.parent / "lab07_sparklife_Studio_20261126.zip")
    files = [ROOT / file for file in INCLUDE_FILES]
    for directory in INCLUDE_DIRS:
        for path in sorted((ROOT / directory).rglob("*")):
            relative = path.relative_to(ROOT)
            if path.is_file() and not BUILD_DIRS.intersection(relative.parts):
                files.append(path)
    with zipfile.ZipFile(output, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
        for path in files:
            bundle.write(path, ROOT.name + "/" + path.relative_to(ROOT).as_posix())
    binary = ROOT / "rtthread.bin"
    with zipfile.ZipFile(output) as bundle:
        if bundle.testzip():
            raise RuntimeError("Archive checksum failure")
        if hashlib.sha256(bundle.read(ROOT.name + "/rtthread.bin")).hexdigest() != sha(binary):
            raise RuntimeError("Packaged binary differs from compiled output")
    print(f"{output}\nFiles: {len(files)}\nFirmware SHA256: {sha(binary)}")


if __name__ == "__main__":
    main()
