#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Tag: (('A' << 24) | ('E' << 16) | ('L' << 8) | 'T') stored as 54 4c 45 41 LE
#define AUDIO_EFFECT_LIBRARY_TAG 0x41454C54u
#define EFFECT_LIBRARY_API_VERSION_3_0 0x00030000u

// Audio formats (system/audio.h)
enum {
    AUDIO_FORMAT_PCM_16_BIT = 0x1u,
    AUDIO_FORMAT_PCM_8_24_BIT = 0x4u,
    AUDIO_FORMAT_PCM_FLOAT = 0x5u,
};

// Audio output device bits (system/audio.h)
enum {
    AUDIO_DEVICE_OUT_EARPIECE = 0x1u,
    AUDIO_DEVICE_OUT_SPEAKER  = 0x2u,
};

// Effect buffer access modes (system/audio_effect.h)
enum {
    EFFECT_BUFFER_ACCESS_WRITE = 0,
    EFFECT_BUFFER_ACCESS_READ = 1,
    EFFECT_BUFFER_ACCESS_ACCUMULATE = 2,
};

// Effect descriptor flag masks
#define EFFECT_FLAG_TYPE_MASK       0x00000007u
#define EFFECT_FLAG_TYPE_INSERT     0x00000000u
#define EFFECT_FLAG_INSERT_LAST     0x00000010u
#define EFFECT_FLAG_VOLUME_IND      0x00000080u
#define EFFECT_FLAG_DEVICE_IND      0x00000200u
#define EFFECT_FLAG_OFFLOAD_SUP     0x02000000u

// Effect command codes
enum {
    EFFECT_CMD_INIT = 0,
    EFFECT_CMD_SET_CONFIG = 1,
    EFFECT_CMD_RESET = 2,
    EFFECT_CMD_ENABLE = 3,
    EFFECT_CMD_DISABLE = 4,
    EFFECT_CMD_SET_PARAM = 5,
    EFFECT_CMD_SET_PARAM_DEFERRED = 6,
    EFFECT_CMD_SET_PARAM_COMMIT = 7,
    EFFECT_CMD_GET_PARAM = 8,
    EFFECT_CMD_SET_DEVICE = 9,
    EFFECT_CMD_SET_VOLUME = 10,
    EFFECT_CMD_SET_AUDIO_MODE = 11,
    EFFECT_CMD_SET_CONFIG_REVERSE = 12,
    EFFECT_CMD_SET_INPUT_DEVICE = 13,
    EFFECT_CMD_GET_CONFIG = 14,
    EFFECT_CMD_GET_CONFIG_REVERSE = 15,
};

typedef struct audio_uuid_s {
    uint32_t timeLow;
    uint16_t timeMid;
    uint16_t timeHiAndVersion;
    uint16_t clockSeq;
    uint8_t node[6];
} effect_uuid_t;

typedef struct audio_buffer_s {
    size_t frameCount;
    union {
        void *raw;
        int32_t *s32;
        int16_t *s16;
        uint8_t *u8;
        float *f32;
    };
} audio_buffer_t;

typedef struct buffer_provider_s {
    int32_t (*getBuffer)(void *cookie, audio_buffer_t *buffer);
    int32_t (*releaseBuffer)(void *cookie, audio_buffer_t *buffer);
    void *cookie;
} buffer_provider_t;

typedef struct buffer_config_s {
    audio_buffer_t buffer;
    uint32_t samplingRate;
    uint32_t channels;
    buffer_provider_t bufferProvider;
    uint8_t format;
    uint8_t accessMode;
    uint16_t mask;
} buffer_config_t;

typedef struct effect_config_s {
    buffer_config_t inputCfg;
    buffer_config_t outputCfg;
} effect_config_t;

#define EFFECT_STRING_LEN_MAX 64

typedef struct effect_descriptor_s {
    effect_uuid_t type;
    effect_uuid_t uuid;
    uint32_t apiVersion;
    uint32_t flags;
    uint16_t cpuLoad;
    uint16_t memoryUsage;
    char name[EFFECT_STRING_LEN_MAX];
    char implementor[EFFECT_STRING_LEN_MAX];
} effect_descriptor_t;

struct effect_interface_s;
typedef struct effect_interface_s **effect_handle_t;

struct effect_interface_s {
    int32_t (*process)(effect_handle_t self,
                       audio_buffer_t *inBuffer,
                       audio_buffer_t *outBuffer);
    int32_t (*command)(effect_handle_t self,
                       uint32_t cmdCode,
                       uint32_t cmdSize,
                       void *pCmdData,
                       uint32_t *replySize,
                       void *pReplyData);
    int32_t (*get_descriptor)(effect_handle_t self,
                              effect_descriptor_t *pDescriptor);
    int32_t (*process_reverse)(effect_handle_t self,
                               audio_buffer_t *inBuffer,
                               audio_buffer_t *outBuffer);
};

typedef struct audio_effect_library_s {
    uint32_t tag;
    uint32_t version;
    const char *name;
    const char *implementor;
    int32_t (*create_effect)(const effect_uuid_t *uuid,
                             int32_t sessionId,
                             int32_t ioId,
                             effect_handle_t *pHandle);
    int32_t (*release_effect)(effect_handle_t handle);
    int32_t (*get_descriptor)(const effect_uuid_t *uuid,
                              effect_descriptor_t *pDescriptor);
} audio_effect_library_t;

#define AUDIO_EFFECT_LIBRARY_INFO_SYM AELI

#ifdef __cplusplus
#define SB_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define SB_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#if !defined(__LP64__)
SB_STATIC_ASSERT(sizeof(audio_buffer_t) == 8, "audio_buffer_t 32-bit size mismatch");
SB_STATIC_ASSERT(sizeof(buffer_config_t) == 0x20, "buffer_config_t 32-bit size mismatch");
SB_STATIC_ASSERT(offsetof(buffer_config_t, format) == 0x1c, "buffer_config_t.format offset mismatch");
SB_STATIC_ASSERT(sizeof(effect_config_t) == 0x40, "effect_config_t 32-bit size mismatch");
SB_STATIC_ASSERT(sizeof(effect_descriptor_t) == 0xac, "effect_descriptor_t size mismatch");
#else
SB_STATIC_ASSERT(sizeof(audio_buffer_t) == 16, "audio_buffer_t 64-bit size mismatch");
SB_STATIC_ASSERT(sizeof(buffer_config_t) == 56, "buffer_config_t 64-bit size mismatch");
SB_STATIC_ASSERT(sizeof(effect_config_t) == 0x70, "effect_config_t 64-bit size mismatch");
SB_STATIC_ASSERT(sizeof(effect_descriptor_t) == 0xac, "effect_descriptor_t size mismatch");
#endif

#ifdef __cplusplus
}
#endif
