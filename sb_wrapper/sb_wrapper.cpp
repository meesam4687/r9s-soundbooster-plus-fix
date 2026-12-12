#include "audio_effect_abi.h"

#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/system_properties.h>

#define LOG_TAG "SBPlusWrap"
#define LOGI(fmt, ...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, fmt, ##__VA_ARGS__)
#define LOGW(fmt, ...) __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, fmt, ##__VA_ARGS__)
#define LOGE(fmt, ...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, fmt, ##__VA_ARGS__)

#if defined(SB_TEST_CWD)
static const char *kOrigLibPaths[] = {
    "./libsamsungSoundbooster_plus_orig.so",
};
#elif defined(__LP64__)
static const char *kOrigLibPaths[] = {
    "/vendor/lib64/soundfx/libsamsungSoundbooster_plus_orig.so",
    "/vendor/lib64/soundfx/libsamsungSoundbooster_plus.orig.so",
};
#else
static const char *kOrigLibPaths[] = {
    "/vendor/lib/soundfx/libsamsungSoundbooster_plus_orig.so",
    "/vendor/lib/soundfx/libsamsungSoundbooster_plus.orig.so",
};
#endif

static void *gOrigDl = NULL;
static audio_effect_library_t *gOrigLib = NULL;

static bool ensure_orig_loaded(void) {
    if (gOrigLib != NULL) {
        return true;
    }
    for (size_t i = 0; i < sizeof(kOrigLibPaths) / sizeof(kOrigLibPaths[0]); ++i) {
        void *dl = dlopen(kOrigLibPaths[i], RTLD_NOW | RTLD_LOCAL);
        if (!dl) {
            LOGW("dlopen(%s) failed: %s", kOrigLibPaths[i], dlerror());
            continue;
        }
        audio_effect_library_t *sym = (audio_effect_library_t *)dlsym(dl, "AELI");
        if (!sym || sym->tag != AUDIO_EFFECT_LIBRARY_TAG) {
            LOGE("dlsym(AELI) invalid in %s", kOrigLibPaths[i]);
            dlclose(dl);
            continue;
        }
        gOrigDl = dl;
        gOrigLib = sym;
        LOGI("Loaded orig library %s (version=0x%08x, name=%s)",
             kOrigLibPaths[i], sym->version, sym->name ? sym->name : "null");
        return true;
    }
    return false;
}

static uint32_t read_prop_u32(const char *name, const char *altName, uint32_t defVal) {
    char buf[PROP_VALUE_MAX] = {0};
    if (altName && __system_property_get(altName, buf) > 0) {
        char *end = NULL;
        unsigned long v = strtoul(buf, &end, 0);
        if (end != buf) return (uint32_t)v;
    }
    memset(buf, 0, sizeof(buf));
    if (name && __system_property_get(name, buf) > 0) {
        char *end = NULL;
        unsigned long v = strtoul(buf, &end, 0);
        if (end != buf) return (uint32_t)v;
    }
    return defVal;
}

static void patch_descriptor(effect_descriptor_t *desc) {
    if (!desc) return;
    // Strip proprietary bit 0x01000000 by default while keeping INSERT_LAST | VOLUME_IND | DEVICE_IND (0x290).
    // Allow live flag experiment via debug.sbplus.flags or persist.vendor.sbplus.flags (hex or dec).
    uint32_t flags = read_prop_u32("persist.vendor.sbplus.flags", "debug.sbplus.flags", 0x00000290u);
    desc->flags = flags;
}

typedef struct WrapContext {
    const struct effect_interface_s *itf;
    effect_handle_t orig;
    effect_uuid_t uuid;
    int32_t sessionId;
    int32_t ioId;
    uint32_t mode;
    uint32_t samplingRate;
    uint32_t channels;
    uint32_t channelCount;
    uint8_t format;
    uint8_t inAccessMode;
    uint8_t outAccessMode;
    bool configured;
    bool hasCfg;
    effect_config_t lastCfg;
    bool enabled;
    bool bypass;
    uint32_t processCount;
    uint32_t lastDevice;
    uint32_t lastVolL;
    uint32_t lastVolR;
    uint8_t *scratch;
    size_t scratchCap;
} WrapContext;

static inline uint32_t count_channels(uint32_t chMask) {
    if (chMask == 0) return 2;
    uint32_t n = (uint32_t)__builtin_popcount(chMask);
    return n > 0 ? n : 2;
}

static inline size_t format_sample_bytes(uint8_t fmt) {
    switch (fmt) {
        case AUDIO_FORMAT_PCM_16_BIT: return 2;
        case AUDIO_FORMAT_PCM_8_24_BIT:
        case AUDIO_FORMAT_PCM_FLOAT: return 4;
        default: return 2;
    }
}

static bool ensure_scratch(WrapContext *ctx, size_t needed) {
    if (ctx->scratchCap >= needed) return true;
    size_t newCap = (needed + 4095u) & ~4095u;
    void *p = realloc(ctx->scratch, newCap);
    if (!p) return false;
    ctx->scratch = (uint8_t *)p;
    ctx->scratchCap = newCap;
    return true;
}

static void send_default_device_and_vol(WrapContext *ctx) {
    if (!ctx->orig || !(*ctx->orig)->command) return;

    uint32_t reply = 0;
    uint32_t replySz = sizeof(reply);
    uint32_t dev = AUDIO_DEVICE_OUT_SPEAKER;
    int32_t rDev = (*ctx->orig)->command(ctx->orig, EFFECT_CMD_SET_DEVICE, sizeof(dev), &dev, &replySz, &reply);
    ctx->lastDevice = dev;

    uint32_t vol[2] = {0x01000000u, 0x01000000u};
    reply = 0;
    replySz = sizeof(reply);
    int32_t rVol = (*ctx->orig)->command(ctx->orig, EFFECT_CMD_SET_VOLUME, sizeof(vol), vol, &replySz, &reply);
    ctx->lastVolL = vol[0];
    ctx->lastVolR = vol[1];

    LOGI("session=%d default init dev=0x%x(rc=%d) vol=0x%x(rc=%d)",
         ctx->sessionId, dev, rDev, vol[0], rVol);
}

static void hot_switch_mode_if_needed(WrapContext *ctx, uint32_t desiredMode) {
    if (!ctx || !gOrigLib || !ctx->hasCfg || desiredMode > 2u || desiredMode == ctx->mode) {
        return;
    }
    effect_handle_t newOrig = NULL;
    if (gOrigLib->create_effect(&ctx->uuid, ctx->sessionId, ctx->ioId, &newOrig) != 0 || !newOrig) {
        LOGW("hot_switch create_effect failed mode=%u", desiredMode);
        return;
    }

    uint8_t initCmd[28];
    memset(initCmd, 0, sizeof(initCmd));
    memcpy(initCmd + 24, &desiredMode, sizeof(desiredMode));
    uint32_t rSz = sizeof(int32_t);
    int32_t reply = 0;

    if ((*newOrig)->command(newOrig, EFFECT_CMD_INIT, sizeof(initCmd), initCmd, &rSz, &reply) != 0 || reply != 0) {
        LOGW("hot_switch CMD_INIT failed mode=%u", desiredMode);
        gOrigLib->release_effect(newOrig);
        return;
    }

    rSz = sizeof(int32_t); reply = 0;
    if ((*newOrig)->command(newOrig, EFFECT_CMD_SET_CONFIG, sizeof(effect_config_t), &ctx->lastCfg, &rSz, &reply) != 0) {
        LOGW("hot_switch CMD_SET_CONFIG failed mode=%u", desiredMode);
        gOrigLib->release_effect(newOrig);
        return;
    }

    uint32_t dev = ctx->lastDevice ? ctx->lastDevice : AUDIO_DEVICE_OUT_SPEAKER;
    rSz = sizeof(int32_t); reply = 0;
    (*newOrig)->command(newOrig, EFFECT_CMD_SET_DEVICE, sizeof(dev), &dev, &rSz, &reply);

    uint32_t vol[2] = { ctx->lastVolL ? ctx->lastVolL : 0x01000000u, ctx->lastVolR ? ctx->lastVolR : 0x01000000u };
    rSz = sizeof(int32_t); reply = 0;
    (*newOrig)->command(newOrig, EFFECT_CMD_SET_VOLUME, sizeof(vol), vol, &rSz, &reply);

    // Sync SB_init state (2 -> 1 -> 2) cleanly if needed, then enable if ctx->enabled
    rSz = sizeof(int32_t); reply = 0;
    (*newOrig)->command(newOrig, EFFECT_CMD_DISABLE, 0, NULL, &rSz, &reply);
    if (ctx->enabled) {
        rSz = sizeof(int32_t); reply = 0;
        (*newOrig)->command(newOrig, EFFECT_CMD_ENABLE, 0, NULL, &rSz, &reply);
    }

    uint32_t oldMode = ctx->mode;
    effect_handle_t oldOrig = ctx->orig;
    ctx->orig = newOrig;
    ctx->mode = desiredMode;
    if (oldOrig) {
        gOrigLib->release_effect(oldOrig);
    }
    LOGI("hot-switched mode sess=%d %u -> %u", ctx->sessionId, oldMode, desiredMode);
}

static int32_t wrap_process(effect_handle_t self, audio_buffer_t *inBuf, audio_buffer_t *outBuf) {
    WrapContext *ctx = (WrapContext *)self;
    if (!ctx || !ctx->orig || !inBuf || !outBuf || !inBuf->raw || !outBuf->raw) {
        return -EINVAL;
    }
    if (inBuf->frameCount == 0) {
        return 0;
    }

    if ((ctx->processCount & 31u) == 0u) {
        ctx->bypass = (read_prop_u32("persist.vendor.sbplus.bypass", "debug.sbplus.bypass", 0u) != 0u);
        if (!ctx->bypass) {
            uint32_t desiredMode = read_prop_u32("persist.vendor.sbplus.mode", "debug.sbplus.mode", 2u);
            if (desiredMode > 2u) desiredMode = 2u;
            if (desiredMode != ctx->mode) {
                hot_switch_mode_if_needed(ctx, desiredMode);
            }
        }
    }

    size_t sampleBytes = format_sample_bytes(ctx->format);
    size_t samples = inBuf->frameCount * (size_t)ctx->channelCount;
    size_t totalBytes = samples * sampleBytes;

    // Force orig->process to run strictly IN-PLACE so SB_process skips its broken
    // non-in-place fallback (which either memcpy-overwrites out with dry in, or runs
    // a hardcoded int16 accumulate loop that corrupts PCM_8_24_BIT and PCM_FLOAT).
    if (!ensure_scratch(ctx, totalBytes)) {
        return -ENOMEM;
    }

    memcpy(ctx->scratch, inBuf->raw, totalBytes);
    int32_t rc = 0;
    if (!ctx->bypass) {
        audio_buffer_t workBuf;
        workBuf.frameCount = inBuf->frameCount;
        workBuf.raw = ctx->scratch;
        rc = (*ctx->orig)->process(ctx->orig, &workBuf, &workBuf);
    }

    uint32_t n = ctx->processCount++;
    if (n == 0u || n == 25u || (n % 500u) == 0u) {
        double inSum = 0.0, outSum = 0.0;
        if (ctx->format == AUDIO_FORMAT_PCM_FLOAT) {
            const float *inF = inBuf->f32;
            const float *outF = (const float *)ctx->scratch;
            for (size_t i = 0; i < samples; ++i) {
                float a = inF[i] < 0 ? -inF[i] : inF[i];
                float b = outF[i] < 0 ? -outF[i] : outF[i];
                inSum += a; outSum += b;
            }
        } else if (ctx->format == AUDIO_FORMAT_PCM_8_24_BIT) {
            const int32_t *inI = inBuf->s32;
            const int32_t *outI = (const int32_t *)ctx->scratch;
            for (size_t i = 0; i < samples; ++i) {
                double a = inI[i] < 0 ? -(double)inI[i] : (double)inI[i];
                double b = outI[i] < 0 ? -(double)outI[i] : (double)outI[i];
                inSum += a / 8388608.0; outSum += b / 8388608.0;
            }
        } else {
            const int16_t *inS = inBuf->s16;
            const int16_t *outS = (const int16_t *)ctx->scratch;
            for (size_t i = 0; i < samples; ++i) {
                double a = inS[i] < 0 ? -(double)inS[i] : (double)inS[i];
                double b = outS[i] < 0 ? -(double)outS[i] : (double)outS[i];
                inSum += a / 32768.0; outSum += b / 32768.0;
            }
        }
        LOGI("process: sess=%d mode=%u byp=%d call=#%u rc=%d in==out:%d outAcc=%u fmt=%u ch=%u sr=%u fr=%zu vol=(0x%x,0x%x) absSum in=%.4f out=%.4f",
             ctx->sessionId, ctx->mode, ctx->bypass ? 1 : 0, n, rc, (inBuf->raw == outBuf->raw) ? 1 : 0,
             ctx->outAccessMode, ctx->format, ctx->channelCount, ctx->samplingRate,
             inBuf->frameCount, ctx->lastVolL, ctx->lastVolR, inSum, outSum);
    }

    if (rc != 0) {
        // Fallback passthrough on orig error
        if (ctx->outAccessMode == EFFECT_BUFFER_ACCESS_ACCUMULATE && inBuf->raw != outBuf->raw) {
            memcpy(ctx->scratch, inBuf->raw, totalBytes);
        } else {
            if (inBuf->raw != outBuf->raw) memcpy(outBuf->raw, inBuf->raw, totalBytes);
            return rc;
        }
    }

    if (inBuf->raw != outBuf->raw && ctx->outAccessMode == EFFECT_BUFFER_ACCESS_ACCUMULATE) {
        if (ctx->format == AUDIO_FORMAT_PCM_FLOAT) {
            const float *src = (const float *)ctx->scratch;
            float *dst = outBuf->f32;
            for (size_t i = 0; i < samples; ++i) {
                dst[i] += src[i];
            }
        } else if (ctx->format == AUDIO_FORMAT_PCM_8_24_BIT) {
            const int32_t *src = (const int32_t *)ctx->scratch;
            int32_t *dst = outBuf->s32;
            for (size_t i = 0; i < samples; ++i) {
                int64_t sum = (int64_t)dst[i] + (int64_t)src[i];
                if (sum > INT32_MAX) sum = INT32_MAX;
                else if (sum < INT32_MIN) sum = INT32_MIN;
                dst[i] = (int32_t)sum;
            }
        } else {
            const int16_t *src = (const int16_t *)ctx->scratch;
            int16_t *dst = outBuf->s16;
            for (size_t i = 0; i < samples; ++i) {
                int32_t sum = (int32_t)dst[i] + (int32_t)src[i];
                if (sum > INT16_MAX) sum = INT16_MAX;
                else if (sum < INT16_MIN) sum = INT16_MIN;
                dst[i] = (int16_t)sum;
            }
        }
    } else {
        memcpy(outBuf->raw, ctx->scratch, totalBytes);
    }

    return rc;
}

static void safe_reply_args(uint32_t *replySize, void *pReplyData,
                            uint32_t **outSz, void **outData,
                            uint32_t *localSz, int32_t *localData) {
    if (replySize && pReplyData) {
        *outSz = replySize;
        *outData = pReplyData;
    } else {
        *localSz = sizeof(*localData);
        *localData = 0;
        *outSz = localSz;
        *outData = localData;
    }
}

static int32_t wrap_command(effect_handle_t self,
                            uint32_t cmdCode,
                            uint32_t cmdSize,
                            void *pCmdData,
                            uint32_t *replySize,
                            void *pReplyData) {
    WrapContext *ctx = (WrapContext *)self;
    if (!ctx || !ctx->orig || !(*ctx->orig)->command) {
        return -EINVAL;
    }

    uint32_t localReplySz = 0;
    int32_t localReply = 0;
    uint32_t *rSz = NULL;
    void *rData = NULL;
    safe_reply_args(replySize, pReplyData, &rSz, &rData, &localReplySz, &localReply);

    if (cmdCode == EFFECT_CMD_INIT) {
        // Default to mode 2 (SoundBooster_Legacy: AL/BL + ALA/BLA params, full FFT MBDRC + PreDRC + PostDRC + 10-band AMF),
        // matching Samsung SB_init's default (Mode 0 Lite's AF/BF applies ~7 dB cut on AOSP postprocess).
        // Live override via debug.sbplus.mode or persist.vendor.sbplus.mode (0=Lite, 1=Music, 2=Legacy).
        uint32_t mode = read_prop_u32("persist.vendor.sbplus.mode", "debug.sbplus.mode", 2u);
        if (mode > 2u) mode = 0u;
        ctx->mode = mode;

        uint8_t initCmd[28];
        memset(initCmd, 0, sizeof(initCmd));
        if (pCmdData && cmdSize > 0) {
            size_t cpy = cmdSize < sizeof(initCmd) ? cmdSize : sizeof(initCmd);
            memcpy(initCmd, pCmdData, cpy);
        }
        if (!pCmdData || cmdSize < 28) {
            memcpy(initCmd + 24, &mode, sizeof(mode));
        }

        int32_t rc = (*ctx->orig)->command(ctx->orig, EFFECT_CMD_INIT,
                                           sizeof(initCmd), initCmd, rSz, rData);
        LOGI("CMD_INIT sess=%d io=%d mode=%u rc=%d reply=%d",
             ctx->sessionId, ctx->ioId, mode, rc, *(int32_t *)rData);
        if (rc == 0 && *(int32_t *)rData == 0) {
            send_default_device_and_vol(ctx);
            // SB_init leaves orig->mState = 2 (enabled), causing orig's CMD_ENABLE to fail with -ENOSYS (-38).
            // Transition orig state 2 -> 1 cleanly via CMD_DISABLE so AOSP's CMD_ENABLE succeeds (1 -> 2).
            uint32_t disSz = sizeof(int32_t);
            int32_t disReply = 0;
            int32_t drc = (*ctx->orig)->command(ctx->orig, EFFECT_CMD_DISABLE, 0, NULL, &disSz, &disReply);
            LOGI("post-init state sync DISABLE sess=%d rc=%d reply=%d", ctx->sessionId, drc, disReply);
        }
        return rc;
    }

    if (cmdCode == EFFECT_CMD_SET_CONFIG && pCmdData && cmdSize >= sizeof(effect_config_t)) {
        const effect_config_t *cfg = (const effect_config_t *)pCmdData;
        ctx->samplingRate = cfg->outputCfg.samplingRate;
        ctx->channels = cfg->outputCfg.channels;
        ctx->channelCount = count_channels(cfg->outputCfg.channels);
        ctx->format = cfg->outputCfg.format;
        ctx->inAccessMode = cfg->inputCfg.accessMode;
        ctx->outAccessMode = cfg->outputCfg.accessMode;
        memcpy(&ctx->lastCfg, cfg, sizeof(effect_config_t));
        ctx->hasCfg = true;
        ctx->configured = true;

        int32_t rc = (*ctx->orig)->command(ctx->orig, cmdCode, cmdSize, pCmdData, rSz, rData);
        LOGI("CMD_SET_CONFIG sess=%d sr=%u ch=0x%x(%u) fmt=%u inAcc=%u outAcc=%u rc=%d reply=%d",
             ctx->sessionId, ctx->samplingRate, ctx->channels, ctx->channelCount,
             ctx->format, ctx->inAccessMode, ctx->outAccessMode,
             rc, *(int32_t *)rData);
        return rc;
    }

    if (cmdCode == EFFECT_CMD_SET_DEVICE && pCmdData && cmdSize >= sizeof(uint32_t)) {
        uint32_t origDev = *(const uint32_t *)pCmdData;
        uint32_t fwdDev = origDev;
        // Samsung SB_setDevice only enables when device == 2 (AUDIO_DEVICE_OUT_SPEAKER).
        // If multi-device bitmask includes speaker, normalize to 2; optional force-all prop for testing.
        if (read_prop_u32("persist.vendor.sbplus.force_spk", "debug.sbplus.force_spk", 0u) != 0u ||
            (origDev & AUDIO_DEVICE_OUT_SPEAKER) != 0u) {
            fwdDev = AUDIO_DEVICE_OUT_SPEAKER;
        }
        ctx->lastDevice = fwdDev;
        int32_t rc = (*ctx->orig)->command(ctx->orig, cmdCode, sizeof(fwdDev), &fwdDev, rSz, rData);
        LOGI("CMD_SET_DEVICE sess=%d inDev=0x%x fwdDev=0x%x rc=%d",
             ctx->sessionId, origDev, fwdDev, rc);
        return rc;
    }

    if (cmdCode == EFFECT_CMD_SET_VOLUME && pCmdData && cmdSize >= 2 * sizeof(uint32_t)) {
        const uint32_t *inVol = (const uint32_t *)pCmdData;
        uint32_t fwdVol[2] = { inVol[0], inVol[1] };
        // Keep LEGACY mode active cleanly if AOSP passes 0 (mute/uninit) or if unity lock is enabled.
        if (read_prop_u32("persist.vendor.sbplus.unity_vol", "debug.sbplus.unity_vol", 1u) != 0u) {
            if (fwdVol[0] == 0 && fwdVol[1] == 0) {
                fwdVol[0] = 0x01000000u;
                fwdVol[1] = 0x01000000u;
            } else {
                // Clamp low attenuation floor at -30 dB (~0.0316 -> 0x00081800) so Legacy doesn't dead-cut below -50dB
                const uint32_t kMinVol = 0x00081800u;
                if (fwdVol[0] > 0 && fwdVol[0] < kMinVol) fwdVol[0] = kMinVol;
                if (fwdVol[1] > 0 && fwdVol[1] < kMinVol) fwdVol[1] = kMinVol;
            }
        }
        ctx->lastVolL = fwdVol[0];
        ctx->lastVolR = fwdVol[1];
        int32_t rc = (*ctx->orig)->command(ctx->orig, cmdCode, sizeof(fwdVol), fwdVol, rSz, rData);
        LOGI("CMD_SET_VOLUME sess=%d in=(0x%x,0x%x) fwd=(0x%x,0x%x) rc=%d",
             ctx->sessionId, inVol[0], inVol[1], fwdVol[0], fwdVol[1], rc);
        return rc;
    }

    if (cmdCode == EFFECT_CMD_ENABLE) {
        ctx->enabled = true;
        int32_t rc = (*ctx->orig)->command(ctx->orig, cmdCode, cmdSize, pCmdData, rSz, rData);
        if (rc == -ENOSYS || (rc == 0 && *(int32_t *)rData == -ENOSYS)) {
            LOGW("CMD_ENABLE sess=%d orig returned -ENOSYS (already active), forcing 0", ctx->sessionId);
            *(int32_t *)rData = 0;
            rc = 0;
        }
        LOGI("CMD_ENABLE sess=%d rc=%d reply=%d", ctx->sessionId, rc, *(int32_t *)rData);
        return rc;
    }

    if (cmdCode == EFFECT_CMD_DISABLE) {
        ctx->enabled = false;
        int32_t rc = (*ctx->orig)->command(ctx->orig, cmdCode, cmdSize, pCmdData, rSz, rData);
        if (rc == -ENOSYS || (rc == 0 && *(int32_t *)rData == -ENOSYS)) {
            *(int32_t *)rData = 0;
            rc = 0;
        }
        LOGI("CMD_DISABLE sess=%d framesProcessedCalls=%u rc=%d", ctx->sessionId, ctx->processCount, rc);
        return rc;
    }

    return (*ctx->orig)->command(ctx->orig, cmdCode, cmdSize, pCmdData, replySize, pReplyData);
}

static int32_t wrap_get_descriptor(effect_handle_t self, effect_descriptor_t *pDescriptor) {
    WrapContext *ctx = (WrapContext *)self;
    if (!ctx || !ctx->orig || !(*ctx->orig)->get_descriptor || !pDescriptor) {
        return -EINVAL;
    }
    int32_t rc = (*ctx->orig)->get_descriptor(ctx->orig, pDescriptor);
    if (rc == 0) {
        patch_descriptor(pDescriptor);
    }
    return rc;
}

static const struct effect_interface_s gWrapInterface = {
    wrap_process,
    wrap_command,
    wrap_get_descriptor,
    NULL,
};

#ifdef __cplusplus
extern "C" {
#endif

__attribute__((visibility("default")))
int32_t SBLib_Create(const effect_uuid_t *uuid,
                     int32_t sessionId,
                     int32_t ioId,
                     effect_handle_t *pHandle) {
    if (!uuid || !pHandle) return -EINVAL;
    if (!ensure_orig_loaded()) return -ENOSYS;

    effect_handle_t origHandle = NULL;
    int32_t rc = gOrigLib->create_effect(uuid, sessionId, ioId, &origHandle);
    if (rc != 0 || !origHandle) {
        LOGE("orig create_effect failed sess=%d io=%d rc=%d", sessionId, ioId, rc);
        return rc != 0 ? rc : -EINVAL;
    }

    WrapContext *ctx = (WrapContext *)calloc(1, sizeof(WrapContext));
    if (!ctx) {
        gOrigLib->release_effect(origHandle);
        return -ENOMEM;
    }
    ctx->itf = &gWrapInterface;
    ctx->orig = origHandle;
    ctx->uuid = *uuid;
    ctx->sessionId = sessionId;
    ctx->ioId = ioId;
    ctx->samplingRate = 48000;
    ctx->channels = 0x3;
    ctx->channelCount = 2;
    ctx->format = AUDIO_FORMAT_PCM_16_BIT;

    *pHandle = (effect_handle_t)ctx;
    LOGI("create_effect OK sess=%d io=%d orig=%p wrap=%p", sessionId, ioId, origHandle, ctx);
    return 0;
}

__attribute__((visibility("default")))
int32_t SBLib_Release(effect_handle_t handle) {
    WrapContext *ctx = (WrapContext *)handle;
    if (!ctx) return -EINVAL;
    LOGI("release_effect sess=%d io=%d processCalls=%u", ctx->sessionId, ctx->ioId, ctx->processCount);
    int32_t rc = 0;
    if (gOrigLib && ctx->orig) {
        rc = gOrigLib->release_effect(ctx->orig);
    }
    free(ctx->scratch);
    free(ctx);
    return rc;
}

__attribute__((visibility("default")))
int32_t SBLib_GetDescriptor(const effect_uuid_t *uuid,
                            effect_descriptor_t *pDescriptor) {
    if (!uuid || !pDescriptor) return -EINVAL;
    if (!ensure_orig_loaded()) return -ENOSYS;
    int32_t rc = gOrigLib->get_descriptor(uuid, pDescriptor);
    if (rc == 0) {
        patch_descriptor(pDescriptor);
    }
    return rc;
}

__attribute__((visibility("default")))
audio_effect_library_t AUDIO_EFFECT_LIBRARY_INFO_SYM = {
    .tag = AUDIO_EFFECT_LIBRARY_TAG,
    .version = EFFECT_LIBRARY_API_VERSION_3_0,
    .name = "SoundBooster Library",
    .implementor = "GA Audio Team",
    .create_effect = SBLib_Create,
    .release_effect = SBLib_Release,
    .get_descriptor = SBLib_GetDescriptor,
};

#ifdef __cplusplus
} // extern "C"
#endif
