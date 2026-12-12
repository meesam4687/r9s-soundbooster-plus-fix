#include "audio_effect_abi.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct WrapHead {
    const struct effect_interface_s *itf;
    effect_handle_t orig;
} WrapHead;

typedef struct MockTail {
    const struct effect_interface_s *itf;
    uint32_t sawInitSize;
    uint32_t sawMode;
    uint32_t sawDev;
    uint32_t sawVol[2];
    int sawInPlace;
    int enabled;
} MockTail;

int main(void) {
    void *dl = dlopen("./libsamsungSoundbooster_plus.so", RTLD_NOW);
    if (!dl) { fprintf(stderr, "dlopen fail: %s\n", dlerror()); return 1; }
    audio_effect_library_t *lib = (audio_effect_library_t *)dlsym(dl, "AELI");
    if (!lib || lib->tag != AUDIO_EFFECT_LIBRARY_TAG) { fprintf(stderr, "AELI bad\n"); return 2; }

    effect_descriptor_t desc;
    memset(&desc, 0, sizeof(desc));
    if (lib->get_descriptor(&desc.uuid, &desc) != 0) { fprintf(stderr, "get_descriptor fail\n"); return 3; }
    if (desc.flags != 0x00000290u) { fprintf(stderr, "bad flags: 0x%x\n", desc.flags); return 4; }

    effect_handle_t h = NULL;
    if (lib->create_effect(&desc.uuid, 0, 1, &h) != 0 || !h) { fprintf(stderr, "create fail\n"); return 5; }
    MockTail *m = (MockTail *)(((WrapHead *)h)->orig);

    int32_t reply = -1;
    uint32_t rsz = 4;
    if ((*h)->command(h, EFFECT_CMD_INIT, 0, NULL, &rsz, &reply) != 0 || reply != 0) return 6;
    if (m->sawInitSize != 28 || m->sawMode != 2 || m->sawDev != 2 || m->sawVol[0] != 0x01000000u) {
        fprintf(stderr, "init check fail: sz=%u mode=%u dev=%u vol=0x%x\n",
                m->sawInitSize, m->sawMode, m->sawDev, m->sawVol[0]);
        return 7;
    }

    // Multi-device bitmask including speaker (2 | 0x400) must normalize to 2
    uint32_t devMask = 0x402u;
    if ((*h)->command(h, EFFECT_CMD_SET_DEVICE, 4, &devMask, NULL, NULL) != 0 || m->sawDev != 2) {
        fprintf(stderr, "setDevice fail: %u\n", m->sawDev);
        return 8;
    }

    // Zero volume must clamp to unity when default prop is unset
    uint32_t zvol[2] = {0, 0};
    if ((*h)->command(h, EFFECT_CMD_SET_VOLUME, 8, zvol, NULL, NULL) != 0 || m->sawVol[0] != 0x01000000u) {
        fprintf(stderr, "setVol zero fail: 0x%x\n", m->sawVol[0]);
        return 9;
    }

    // Test PCM_16_BIT out-of-place ACCUMULATE
    effect_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.inputCfg.samplingRate = cfg.outputCfg.samplingRate = 48000;
    cfg.inputCfg.channels = cfg.outputCfg.channels = 0x3;
    cfg.inputCfg.format = cfg.outputCfg.format = AUDIO_FORMAT_PCM_16_BIT;
    cfg.outputCfg.accessMode = EFFECT_BUFFER_ACCESS_ACCUMULATE;
    if ((*h)->command(h, EFFECT_CMD_SET_CONFIG, sizeof(cfg), &cfg, &rsz, &reply) != 0) return 10;
    if ((*h)->command(h, EFFECT_CMD_ENABLE, 0, NULL, &rsz, &reply) != 0) return 11;

    int16_t in16[8] = {10, 20, -50, 32700, 1, 2, 3, 4};
    int16_t out16[8] = {5, 10, 0, 100, 10, 20, 30, 40};
    audio_buffer_t bin = {4, {.s16 = in16}}, bout = {4, {.s16 = out16}};
    m->sawInPlace = 0;
    if ((*h)->process(h, &bin, &bout) != 0 || !m->sawInPlace) return 12;
    // out[0] = 5 + (10+100) = 115; out[3] = sat(100 + 32800) = 32767
    if (out16[0] != 115 || out16[3] != 32767) {
        fprintf(stderr, "pcm16 accumulate fail: %d %d\n", out16[0], out16[3]);
        return 13;
    }

    // Test PCM_FLOAT out-of-place ACCUMULATE
    cfg.inputCfg.format = cfg.outputCfg.format = AUDIO_FORMAT_PCM_FLOAT;
    if ((*h)->command(h, EFFECT_CMD_SET_CONFIG, sizeof(cfg), &cfg, &rsz, &reply) != 0) return 14;
    float inF[4] = {0.25f, 0.5f, 0.125f, 1.0f};
    float outF[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    bin.frameCount = 2; bin.f32 = inF;
    bout.frameCount = 2; bout.f32 = outF;
    m->sawInPlace = 0;
    if ((*h)->process(h, &bin, &bout) != 0 || !m->sawInPlace) return 15;
    if (outF[0] < 0.59f || outF[0] > 0.61f) { fprintf(stderr, "float acc fail: %f\n", outF[0]); return 16; }

    // Test PCM_8_24_BIT out-of-place ACCUMULATE
    cfg.inputCfg.format = cfg.outputCfg.format = AUDIO_FORMAT_PCM_8_24_BIT;
    if ((*h)->command(h, EFFECT_CMD_SET_CONFIG, sizeof(cfg), &cfg, &rsz, &reply) != 0) return 17;
    int32_t in32[4] = {5000, -2000, 100, 200};
    int32_t out32[4] = {10, 20, 30, 40};
    bin.frameCount = 2; bin.s32 = in32;
    bout.frameCount = 2; bout.s32 = out32;
    if ((*h)->process(h, &bin, &bout) != 0) return 18;
    if (out32[0] != 6010 || out32[1] != -980) { fprintf(stderr, "8_24 acc fail: %d %d\n", out32[0], out32[1]); return 19; }

    lib->release_effect(h);
    dlclose(dl);
    printf("ALL SB_WRAPPER_TESTS PASSED\n");
    return 0;
}
