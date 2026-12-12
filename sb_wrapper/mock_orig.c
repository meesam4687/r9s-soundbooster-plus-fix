#include "audio_effect_abi.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct MockCtx {
    const struct effect_interface_s *itf;
    uint32_t sawInitSize;
    uint32_t sawMode;
    uint32_t sawDev;
    uint32_t sawVol[2];
    int sawInPlace;
    int enabled;
} MockCtx;

static const effect_descriptor_t kMockDesc = {
    .type = {0xc0ea8aeeu, 0x5d4bu, 0xe511u, 0xa837u, {0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66}},
    .uuid = {0x50de45f0u, 0x5d4cu, 0x11e5u, 0x37a8u, {0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66}},
    .apiVersion = 0x00020000u,
    .flags = 0x01000290u,
    .cpuLoad = 0x4bu,
    .memoryUsage = 0x19u,
    .name = "SoundBoosterPlus",
    .implementor = "Samsung",
};

static int32_t mock_process(effect_handle_t self, audio_buffer_t *in, audio_buffer_t *out) {
    MockCtx *m = (MockCtx *)self;
    m->sawInPlace = (in->raw == out->raw) ? 1 : 0;
    // Scale PCM_16_BIT in-place by +200 just as deterministic DSP transform
    // Caller test can also check non-16-bit via raw sentinel.
    if (in->frameCount == 4) {
        for (size_t i = 0; i < 8; ++i) {
            int32_t v = (int32_t)in->s16[i] + 100;
            if (v > INT16_MAX) v = INT16_MAX;
            in->s16[i] = (int16_t)v;
        }
    } else if (in->frameCount == 2) {
        // FLOAT or 8_24 sentinel handled per test below via bit pattern check
        if (in->f32[0] > 0.01f && in->f32[0] < 2.0f) {
            for (size_t i = 0; i < 4; ++i) in->f32[i] *= 2.0f;
        } else {
            for (size_t i = 0; i < 4; ++i) in->s32[i] += 1000;
        }
    }
    return 0;
}

static int32_t mock_command(effect_handle_t self, uint32_t cmd, uint32_t cmdSize, void *pCmd, uint32_t *rSz, void *pReply) {
    MockCtx *m = (MockCtx *)self;
    if (pReply && rSz && *rSz >= 4) *(int32_t *)pReply = 0;
    if (cmd == EFFECT_CMD_INIT) {
        m->sawInitSize = cmdSize;
        if (pCmd && cmdSize >= 28) {
            memcpy(&m->sawMode, (const uint8_t *)pCmd + 24, 4);
        }
        m->enabled = 2; // Match Samsung SB_init setting mState = 2!
    } else if (cmd == EFFECT_CMD_SET_DEVICE && pCmd && cmdSize >= 4) {
        m->sawDev = *(const uint32_t *)pCmd;
    } else if (cmd == EFFECT_CMD_SET_VOLUME && pCmd && cmdSize >= 8) {
        m->sawVol[0] = ((const uint32_t *)pCmd)[0];
        m->sawVol[1] = ((const uint32_t *)pCmd)[1];
    } else if (cmd == EFFECT_CMD_ENABLE) {
        if (m->enabled != 1) return -38;
        m->enabled = 2;
    } else if (cmd == EFFECT_CMD_DISABLE) {
        if (m->enabled != 2) return -38;
        m->enabled = 1;
    }
    return 0;
}

static int32_t mock_get_desc(effect_handle_t self, effect_descriptor_t *d) {
    (void)self;
    *d = kMockDesc;
    return 0;
}

static const struct effect_interface_s kMockItf = { mock_process, mock_command, mock_get_desc, NULL };

static int32_t mock_create(const effect_uuid_t *u, int32_t s, int32_t io, effect_handle_t *h) {
    (void)u; (void)s; (void)io;
    MockCtx *m = (MockCtx *)calloc(1, sizeof(MockCtx));
    m->itf = &kMockItf;
    *h = (effect_handle_t)m;
    return 0;
}

static int32_t mock_release(effect_handle_t h) { free(h); return 0; }
static int32_t mock_lib_desc(const effect_uuid_t *u, effect_descriptor_t *d) { (void)u; *d = kMockDesc; return 0; }

__attribute__((visibility("default")))
audio_effect_library_t AELI = {
    AUDIO_EFFECT_LIBRARY_TAG, EFFECT_LIBRARY_API_VERSION_3_0,
    "MockOrig", "Test", mock_create, mock_release, mock_lib_desc
};
