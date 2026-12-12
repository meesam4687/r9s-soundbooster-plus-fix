import os
import subprocess
from pathlib import Path

WRAP_DIR = Path(__file__).resolve().parent

def find_ndk_bin() -> Path:
    env_ndk = os.environ.get("ANDROID_NDK_HOME") or os.environ.get("ANDROID_NDK_ROOT")
    candidates = []
    if env_ndk:
        candidates.append(Path(env_ndk))
    candidates.append(Path(r"C:\Users\meesa\AppData\Local\Android\Sdk\ndk\30.0.16248370"))
    for root in candidates:
        for host in ("windows-x86_64", "linux-x86_64", "darwin-x86_64"):
            p = root / "toolchains" / "llvm" / "prebuilt" / host / "bin"
            if p.exists():
                return p
    raise FileNotFoundError("Android NDK LLVM bin directory not found. Set ANDROID_NDK_HOME.")

NDK_BIN = find_ndk_bin()
EXT = ".cmd" if os.name == "nt" else ""
EXE = ".exe" if os.name == "nt" else ""

SRC = WRAP_DIR / "sb_wrapper.cpp"
OUT_DIR = WRAP_DIR / "out"
(OUT_DIR / "armeabi-v7a").mkdir(parents=True, exist_ok=True)
(OUT_DIR / "arm64-v8a").mkdir(parents=True, exist_ok=True)

READELF = str(NDK_BIN / f"llvm-readelf{EXE}")
NM = str(NDK_BIN / f"llvm-nm{EXE}")

targets = [
    ("armeabi-v7a", f"armv7a-linux-androideabi35-clang{EXT}"),
    ("arm64-v8a",   f"aarch64-linux-android35-clang{EXT}"),
]

for abi, cc in targets:
    out_so = OUT_DIR / abi / "libsamsungSoundbooster_plus.so"
    cmd = [
        str(NDK_BIN / cc),
        "-x", "c", "-std=c11",
        "-shared", "-fPIC", "-O2", "-Wall", "-Wextra",
        "-fvisibility=hidden",
        "-Wl,-soname,libsamsungSoundbooster_plus.so",
        str(SRC),
        "-llog", "-ldl",
        "-o", str(out_so),
    ]
    print("Building", abi)
    subprocess.check_call(cmd)
    print("Built:", out_so, out_so.stat().st_size, "bytes")
    print("--- NM -D ---")
    print(subprocess.check_output([NM, "-D", str(out_so)], text=True))
    print("--- NEEDED ---")
    for l in subprocess.check_output([READELF, "-d", str(out_so)], text=True).splitlines():
        if "NEEDED" in l or "SONAME" in l:
            print(l)
