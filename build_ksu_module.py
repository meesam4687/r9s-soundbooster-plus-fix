import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent
OUT_ZIP = REPO / "r9s-SoundBoosterPlus-KSU.zip"

WRAP_32 = REPO / "sb_wrapper" / "out" / "armeabi-v7a" / "libsamsungSoundbooster_plus.so"
WRAP_64 = REPO / "sb_wrapper" / "out" / "arm64-v8a" / "libsamsungSoundbooster_plus.so"
ORIG_32 = REPO / "system" / "vendor" / "lib" / "soundfx" / "libsamsungSoundbooster_plus_orig.so"
ORIG_64 = REPO / "system" / "vendor" / "lib64" / "soundfx" / "libsamsungSoundbooster_plus_orig.so"
PATCHED_XML = REPO / "system" / "vendor" / "etc" / "audio_effects.xml"
WEBUI_HTML = REPO / "webroot" / "index.html"
MODULE_PROP = REPO / "module.prop"
CUSTOMIZE_SH = REPO / "customize.sh"
META_INF = REPO / "META-INF"

# Fallback to sibling audio_work/ if staging fresh on dev machine
AUDIO_WORK = REPO.parent / "audio_work"
if not ORIG_32.exists() and (AUDIO_WORK / "lineage" / "vendor_lib_soundfx" / "libsamsungSoundbooster_plus.so").exists():
    ORIG_32.parent.mkdir(parents=True, exist_ok=True)
    ORIG_32.write_bytes((AUDIO_WORK / "lineage" / "vendor_lib_soundfx" / "libsamsungSoundbooster_plus.so").read_bytes())
if not ORIG_64.exists() and (AUDIO_WORK / "lineage" / "vendor_lib64_soundfx" / "libsamsungSoundbooster_plus.so").exists():
    ORIG_64.parent.mkdir(parents=True, exist_ok=True)
    ORIG_64.write_bytes((AUDIO_WORK / "lineage" / "vendor_lib64_soundfx" / "libsamsungSoundbooster_plus.so").read_bytes())

for p in (WRAP_32, WRAP_64, ORIG_32, ORIG_64, PATCHED_XML, WEBUI_HTML, MODULE_PROP, CUSTOMIZE_SH, META_INF):
    assert p.exists(), f"Missing required file: {p}"

(REPO / "system" / "vendor" / "lib" / "soundfx" / "libsamsungSoundbooster_plus.so").write_bytes(WRAP_32.read_bytes())
(REPO / "system" / "vendor" / "lib64" / "soundfx" / "libsamsungSoundbooster_plus.so").write_bytes(WRAP_64.read_bytes())

include_roots = [MODULE_PROP, CUSTOMIZE_SH, META_INF, REPO / "webroot", REPO / "system"]

with zipfile.ZipFile(OUT_ZIP, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    files = []
    for root in include_roots:
        if root.is_file():
            files.append(root)
        else:
            files.extend(p for p in root.rglob("*") if p.is_file())
    for f in sorted(files):
        rel = f.relative_to(REPO).as_posix()
        zf.write(f, rel)

print("Built KSU module:", OUT_ZIP, OUT_ZIP.stat().st_size, "bytes")
with zipfile.ZipFile(OUT_ZIP, "r") as zf:
    for info in zf.infolist():
        print(f"  {info.file_size:8d}  {info.filename}")
