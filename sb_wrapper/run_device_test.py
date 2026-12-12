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
TEST_OUT = WRAP_DIR / "out" / "test32"
TEST_OUT.mkdir(parents=True, exist_ok=True)

CC32 = str(NDK_BIN / f"armv7a-linux-androideabi35-clang{EXT}")

subprocess.check_call([
    CC32, "-x", "c", "-std=c11", "-DSB_TEST_CWD", "-shared", "-fPIC", "-O2",
    "-Wall", "-Wextra", "-fvisibility=hidden",
    str(WRAP_DIR / "sb_wrapper.cpp"), "-llog", "-ldl",
    "-o", str(TEST_OUT / "libsamsungSoundbooster_plus.so"),
])
subprocess.check_call([
    CC32, "-x", "c", "-std=c11", "-shared", "-fPIC", "-O2",
    "-Wall", "-Wextra", "-fvisibility=hidden",
    str(WRAP_DIR / "mock_orig.c"),
    "-o", str(TEST_OUT / "libsamsungSoundbooster_plus_orig.so"),
])
subprocess.check_call([
    CC32, "-x", "c", "-std=c11", "-O2", "-Wall", "-Wextra",
    str(WRAP_DIR / "sb_test.c"), "-ldl",
    "-o", str(TEST_OUT / "sb_test"),
])

subprocess.check_call(["adb", "shell", "mkdir -p /data/local/tmp/sbtest"])
for f in ["libsamsungSoundbooster_plus.so", "libsamsungSoundbooster_plus_orig.so", "sb_test"]:
    subprocess.check_call(["adb", "push", str(TEST_OUT / f), f"/data/local/tmp/sbtest/{f}"])
subprocess.check_call(["adb", "shell", "chmod 755 /data/local/tmp/sbtest/sb_test && cd /data/local/tmp/sbtest && ./sb_test && rm -rf /data/local/tmp/sbtest"])
