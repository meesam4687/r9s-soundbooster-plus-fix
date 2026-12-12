# SoundBoosterPlus Fix for AOSP

Restores Samsung **SoundBoosterPlus** (`libsamsungSoundbooster_plus.so`, UUID `50de45f0-5d4c-11e5-a837-0800200c9a66`) speaker DSP processing on AOSP ROMs for the Samsung Galaxy S21 FE (`SM-G990E`, Exynos 2100).

**Note:** a LOT of AI usage while making this.

---

## Background & Root Cause

On Stock OneUI, LineageOS (`r9s`) already ships identical hardware mixer gains (`Left/Right AMP PCM Gain = 18`, `Left/Right Digital PCM Volume = 817` in `mixer_paths.xml`), `/vendor/etc/SoundBoosterParam.txt`, `lib_SoundBooster_ver1070.so`, and `libsamsungSoundbooster_plus.so`. However, SoundBoosterPlus does not process audio on AOSP due to five distinct issues discovered:

1. **Missing stage attachment (`libcorefx.so` absent on AOSP):**
   - Stock `audioserver` uses Samsung's proprietary `libcorefx.so` (`EffectStage` / `EffectStageChain`) to attach `SoundBoosterPlus` directly to the speaker endpoint outside `audio_effects.xml`.
   - LineageOS only declared `soundbooster_plus` in `<libraries>`/`<effects>` in `/vendor/etc/audio_effects.xml` without attaching it to `<postprocess>`. (And `<deviceEffects>` in `audio_effects.xml` was ignored by LineageOS's `AudioPolicyEffects`.)
2. **32-bit HAL architecture (`android.hardware.audio.service`):**
   - The audio HAL process is **ELF 32-bit ARM**, loading `/vendor/lib/soundfx/libsamsungSoundbooster_plus.so` (`AELI` `0x41454c54`), not `lib64`.
3. **Broken out-of-place & non-16-bit buffer handling in `SB_process` (`0x2c98`):**
   - Stock `EffectStage` only calls `SoundBoosterPlus` strictly in-place (`inBuf->raw == outBuf->raw`).
   - Under AOSP `<postprocess>`, buffers can be out-of-place (`inBuf->raw != outBuf->raw`), `EFFECT_BUFFER_ACCESS_ACCUMULATE` (`2`), `PCM_FLOAT` (`0x5`), or `PCM_8_24_BIT` (`0x4`).
   - Disassembly of 32-bit `SBLib_Create` (`0x2bc8`) and `SB_process` (`0x2c98`) showed `outputCfg.accessMode` (`+0x41`) is never initialized (`SB_setConfig` never writes it). When `in->raw != out->raw`, `SB_process` either clobbers `out` with dry `in` via `__aeabi_memcpy` (`0x2d68`), or runs a hardcoded 16-bit integer `ldrsh.w`/`strh.w` accumulate loop (`0x2d06..0x2d56`) that corrupts `PCM_FLOAT` and `PCM_8_24_BIT`. Only `in->raw == out->raw` (`0x2cf4..0x2cf6`) skips both broken branches cleanly.
4. **`EFFECT_CMD_ENABLE` failing with `-38` (`-ENOSYS`):**
   - Disassembly of `SB_init` (`0x2bae`) showed Samsung initializes `mState = 2` (already enabled), whereas `SB_command` (`0x2df8`) rejects `EFFECT_CMD_ENABLE` with `-38` (`-ENOSYS`) whenever `mState != 1`.
   - AOSP `AudioFlinger` therefore aborted enabling the effect and called `process()` zero times (`processCalls=0`).
5. **Preset mode (`Lite` `-7 dB` cut vs `Legacy` boost) & uninitialized volume:**
   - Calling `SB_init` with `cmdSize >= 28` and `mode = 0` (`Lite`, `AF`/`BF`) attenuated output by ~`-7.0 dB` (`absSum in=266.55 -> out=118.67`), while **Mode 2 (`Legacy`, `AL`/`BL` + `ALA`/`BLA`)** enables the full FFT 5-band MBDRC + PreDRC + PostDRC + 10-band AMF EQ (`+2.8 dB` to `+5.0 dB` boost and peak limiting).
   - `SBLib_Create` also initializes `mVolumeDb = -100.0f` (`0xc2c80000`), below `SoundBooster_Legacy`'s `-50.0f` dB threshold.

---

## How the Fix Works

1. **C11 ABI Wrapper (`sb_wrapper/sb_wrapper.cpp` -> `libsamsungSoundbooster_plus.so`):**
   - Compiled in pure C11 (`-x c -std=c11`) for both `armeabi-v7a` and `arm64-v8a` with compile-time layout assertions (`audio_effect_abi.h`), linking only `liblog.so`, `libdl.so`, and `libc.so` (compatible with the vendor HAL linker namespace).
   - Loads the unmodified Stock library renamed to `libsamsungSoundbooster_plus_orig.so` via `dlopen`.
   - Strips proprietary flag bit `0x01000000` (`flags = 0x00000290`, keeping `INSERT_LAST | VOLUME_IND | DEVICE_IND`).
   - Sends `EFFECT_CMD_INIT` with **Mode 2 (`Legacy`)** by default, initializes `AUDIO_DEVICE_OUT_SPEAKER` (`0x2`) and unity volume (`0x01000000`), and runs `EFFECT_CMD_DISABLE` (`2 -> 1`) post-init so AOSP's `EFFECT_CMD_ENABLE` (`1 -> 2`) succeeds (`rc=0`).
   - Enforces strictly in-place execution on `orig->process` via an internal scratch buffer, then performs format-accurate `WRITE` (`memcpy`) or `ACCUMULATE` for `PCM_16_BIT`, `PCM_8_24_BIT` (`int64 -> int32` clamp), and `PCM_FLOAT`.
   - Provides non-NULL stack reply storage (`safe_reply_args`) for `SB_command` paths that unconditionally dereference `pReplyData`.
   - Normalizes multi-device masks containing `AUDIO_DEVICE_OUT_SPEAKER` (`0x2`) and clamps low volumes above `-30 dB` when `unity_vol` guard is enabled.
   - Supports mid-playback live dry bypass (`bypass`) and live mode hot-swap (`0` Lite / `1` Music / `2` Legacy) without pausing audio.
2. **`/vendor/etc/audio_effects.xml` attachment:**
   - Attaches `soundbooster_plus` inside `<postprocess>` for `music`, `ring`, `alarm`, `notification`, and `system` streams.
   - Leaves LineageOS's Dolby Atmos (`org.lineageos.dap` / `DAX3` on Session `0`) completely independent.
3. **KernelSU WebUI (`webroot/index.html`):**
   - Uses `ksu.exec(...)` to toggle `bypass` (enable/disable DSP), switch presets (`Mode 2 Legacy`, `Mode 1 Music`, `Mode 0 Lite`), toggle the low-volume threshold guard, or restart `android.hardware.audio.service` / `audioserver`.

---

## Repository Structure

```text
├── README.md
├── module.prop                      # KernelSU / Magisk module manifest
├── customize.sh                     # Installer script (sets vendor & webroot SELinux labels)
├── META-INF/com/google/android/     # Magisk / KSU installer metadata
├── webroot/
│   └── index.html                   # KernelSU WebUI controller
├── system/vendor/etc/
│   └── audio_effects.xml            # Patched <postprocess> config for r9s
├── build_ksu_module.py              # Builds r9s-SoundBoosterPlus-KSU.zip
└── sb_wrapper/
    ├── audio_effect_abi.h           # 32/64-bit AOSP audio_effect ABI & _Static_asserts
    ├── sb_wrapper.cpp               # C11 SoundBoosterPlus wrapper implementation
    ├── build_wrapper.py             # NDK build script (armeabi-v7a + arm64-v8a)
    ├── mock_orig.c                  # Mock orig library matching Samsung mState & in-place rules
    ├── sb_test.c                    # On-device ARMv7 ABI & ACCUMULATE unit test
    └── run_device_test.py           # Compiles & runs sb_test on device over ADB
```

---

## Building From Source

### Prerequisites
- Android NDK (tested with NDK `30.0.16248370`)
- Python 3
- Unmodified Samsung `libsamsungSoundbooster_plus.so` (32-bit + 64-bit) from `r9s` (`/vendor/lib/soundfx/` and `/vendor/lib64/soundfx/`), and patched `r9s` `audio_effects.xml`

### Steps
1. Compile the 32-bit and 64-bit wrapper `.so` binaries:
   ```bash
   python sb_wrapper/build_wrapper.py
   ```
2. *(Optional)* Run the ARMv7 ABI & buffer accumulation unit test on a connected device:
   ```bash
   python sb_wrapper/run_device_test.py
   ```
3. Stage `system/vendor/lib(64)/soundfx/libsamsungSoundbooster_plus_orig.so` and `system/vendor/etc/audio_effects.xml`, then package the zip:
   ```bash
   python build_ksu_module.py
   ```
   Output zip: `r9s-SoundBoosterPlus-KSU.zip`

---

## Compatibility

- **Verified working:** Samsung Galaxy S21 FE (`SM-G990E`, `r9s`, Exynos 2100, LineageOS).
- **Other Devices:** Because the bugs (`CMD_ENABLE` `-38`, out-of-place/`ACCUMULATE` corruption in `SB_process`, `Lite` vs `Legacy` mode default, and missing `<postprocess>` attachment) are inside Samsung's `SoundBoosterPlus` wrapper (`AELI`), this wrapper approach should likely work on the rest of the Exynos 2100 S21 lineup (**S21 `o1s`**, **S21+ `t2s`**, **S21 Ultra `p3s`**) and other Samsung AOSP ports that still load `/vendor/lib(64)/soundfx/libsamsungSoundbooster_plus.so` via legacy `AELI`.
- **Files you must change for another device:**
  - `/vendor/lib/soundfx/libsamsungSoundbooster_plus.so` (and `lib64` if present) renamed to `libsamsungSoundbooster_plus_orig.so` (different Samsung models/generations may link against different `lib_SoundBooster_ver*.so` engines and use different `/vendor/etc/SoundBoosterParam.txt` curves).
  - Target device's own `/vendor/etc/audio_effects.xml` patched with `<apply effect="soundbooster_plus"/>` inside `<postprocess>`.
