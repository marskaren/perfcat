#ifndef PERFCAT_PFCS_WIRE_H
#define PERFCAT_PFCS_WIRE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PFCS_MAGIC_0 'P'
#define PFCS_MAGIC_1 'F'
#define PFCS_MAGIC_2 'C'
#define PFCS_MAGIC_3 'S'
#define PFCS_VERSION 2u
#define PFCS_HEADER_SIZE 24u
#define PFCS_MAX_PAYLOAD (4u * 1024u * 1024u)
#define PFCS_LEASE_MS 10000u
#define PFCS_DEFAULT_DEADLINE_MS 1200u
#define PFCS_MIN_DEADLINE_MS 50u
#define PFCS_MAX_DEADLINE_MS 3000u
#define PFCS_MAX_LATENCY_LAYER 4096u
#define PFCS_MAX_WINDOW_FILTER 256u
#define PFCS_MAX_SESSION_LEN 80u

enum pfcs_kind {
    PFCS_KIND_HELLO = 1,
    PFCS_KIND_BATCH_REQ = 2,
    PFCS_KIND_BATCH_RESP = 3,
    PFCS_KIND_LEASE = 4,
    PFCS_KIND_STOP = 5,
    PFCS_KIND_EXIT = 6
};

enum pfcs_section_id {
    PFCS_SEC_PROCESS = 1,
    PFCS_SEC_ACTIVITY = 2,
    PFCS_SEC_POWER_PROTO = 3,
    PFCS_SEC_POWER_TEXT = 4,
    PFCS_SEC_LAYERS = 5,
    PFCS_SEC_SF_PROTO = 6,
    PFCS_SEC_WM_PROTO = 7,
    PFCS_SEC_WINDOWS = 8,
    PFCS_SEC_METADATA = 9,
    PFCS_SEC_LATENCY = 10,
    PFCS_SEC_MAX = 10
};

#define PFCS_SEC_BIT(sec_id) (1u << ((unsigned)((sec_id) - 1u)))
#define PFCS_SEC_ALL_MASK ((1u << PFCS_SEC_MAX) - 1u)
#define PFCS_SEC_REMOTE_MASK (PFCS_SEC_ALL_MASK & ~PFCS_SEC_BIT(PFCS_SEC_PROCESS))

enum pfcs_status {
    PFCS_STATUS_OK = 0,
    PFCS_STATUS_MISSING = 1,
    PFCS_STATUS_PERMISSION_DENIED = 2,
    PFCS_STATUS_TIMEOUT = 3,
    PFCS_STATUS_OVERFLOW = 4,
    PFCS_STATUS_BINDER_ERROR = 5,
    PFCS_STATUS_FALLBACK_UNAVAILABLE = 6,
    PFCS_STATUS_IO_ERROR = 7,
    PFCS_STATUS_MAX = 7
};

enum pfcs_backend_id {
    PFCS_BACKEND_NONE = 0,
    PFCS_BACKEND_BINDER_DUAL = 1,
    PFCS_BACKEND_DUMPSYS_DUAL = 2,
    PFCS_BACKEND_MIXED_DUAL = 3
};

enum pfcs_resp_flags {
    PFCS_FLAG_WORKER_RECYCLED = 1u << 0,
    PFCS_FLAG_PARTIAL_TIMEOUT = 1u << 1,
    PFCS_FLAG_UNREAPED_DESCENDANT = 1u << 2
};

enum pfcs_exit_reason {
    PFCS_EXIT_USER_STOP = 0,
    PFCS_EXIT_LEASE_EXPIRED = 1,
    PFCS_EXIT_INPUT_EOF = 2,
    PFCS_EXIT_BAD_CONTROL = 3,
    PFCS_EXIT_OUTPUT_STALLED = 4,
    PFCS_EXIT_SIGNAL = 5,
    PFCS_EXIT_WORKER_FAILED = 6
};

typedef struct pfcs_header {
    uint16_t version;
    uint16_t kind;
    uint32_t request_id;
    uint32_t worker_gen;
    uint32_t flags;
    uint32_t payload_len;
} pfcs_header_t;

static inline void pfcs_put_u16(uint8_t* dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xffu);
    dst[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void pfcs_put_u32(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xffu);
    dst[1] = (uint8_t)((v >> 8) & 0xffu);
    dst[2] = (uint8_t)((v >> 16) & 0xffu);
    dst[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline void pfcs_put_u64(uint8_t* dst, uint64_t v) {
    pfcs_put_u32(dst, (uint32_t)(v & 0xffffffffu));
    pfcs_put_u32(dst + 4, (uint32_t)((v >> 32) & 0xffffffffu));
}

static inline uint16_t pfcs_get_u16(const uint8_t* src) {
    return (uint16_t)src[0] | (uint16_t)((uint16_t)src[1] << 8);
}

static inline uint32_t pfcs_get_u32(const uint8_t* src) {
    return (uint32_t)pfcs_get_u16(src) | ((uint32_t)pfcs_get_u16(src + 2) << 16);
}

static inline uint64_t pfcs_get_u64(const uint8_t* src) {
    return (uint64_t)pfcs_get_u32(src) | ((uint64_t)pfcs_get_u32(src + 4) << 32);
}

static inline void pfcs_encode_header(uint8_t out[PFCS_HEADER_SIZE], const pfcs_header_t* h) {
    out[0] = PFCS_MAGIC_0;
    out[1] = PFCS_MAGIC_1;
    out[2] = PFCS_MAGIC_2;
    out[3] = PFCS_MAGIC_3;
    pfcs_put_u16(out + 4, h->version);
    pfcs_put_u16(out + 6, h->kind);
    pfcs_put_u32(out + 8, h->request_id);
    pfcs_put_u32(out + 12, h->worker_gen);
    pfcs_put_u32(out + 16, h->flags);
    pfcs_put_u32(out + 20, h->payload_len);
}

static inline int pfcs_decode_header(const uint8_t* data, size_t len, pfcs_header_t* out) {
    if (len < PFCS_HEADER_SIZE) return 0;
    if (data[0] != PFCS_MAGIC_0 || data[1] != PFCS_MAGIC_1 ||
        data[2] != PFCS_MAGIC_2 || data[3] != PFCS_MAGIC_3) {
        return -1;
    }
    out->version = pfcs_get_u16(data + 4);
    out->kind = pfcs_get_u16(data + 6);
    out->request_id = pfcs_get_u32(data + 8);
    out->worker_gen = pfcs_get_u32(data + 12);
    out->flags = pfcs_get_u32(data + 16);
    out->payload_len = pfcs_get_u32(data + 20);
    if (out->version != PFCS_VERSION || out->payload_len > PFCS_MAX_PAYLOAD) {
        return -1;
    }
    return 1;
}

static inline uint32_t pfcs_section_cap(uint16_t section_id) {
    switch (section_id) {
    case PFCS_SEC_PROCESS:
        return 16u * 1024u;
    case PFCS_SEC_LAYERS:
    case PFCS_SEC_LATENCY:
    case PFCS_SEC_POWER_PROTO:
        return 256u * 1024u;
    case PFCS_SEC_SF_PROTO:
    case PFCS_SEC_WM_PROTO:
    case PFCS_SEC_WINDOWS:
    case PFCS_SEC_ACTIVITY:
    case PFCS_SEC_POWER_TEXT:
    case PFCS_SEC_METADATA:
        return 1024u * 1024u;
    default:
        return 0u;
    }
}

static inline const char* pfcs_section_name(uint16_t section_id) {
    switch (section_id) {
    case PFCS_SEC_PROCESS: return "process";
    case PFCS_SEC_ACTIVITY: return "activity";
    case PFCS_SEC_POWER_PROTO: return "power_proto";
    case PFCS_SEC_POWER_TEXT: return "power";
    case PFCS_SEC_LAYERS: return "layers";
    case PFCS_SEC_SF_PROTO: return "sf_proto";
    case PFCS_SEC_WM_PROTO: return "wm_proto";
    case PFCS_SEC_WINDOWS: return "windows";
    case PFCS_SEC_METADATA: return "metadata";
    case PFCS_SEC_LATENCY: return "latency";
    default: return NULL;
    }
}

#ifdef __cplusplus
}
#endif

#endif
