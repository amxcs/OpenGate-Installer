#ifndef OPENGATE_RAW_PROTOCOL_H
#define OPENGATE_RAW_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>

#define OG_RPC      0x4f473803u
#define OG_MAGIC    0x4f473858u
#define OG_ARM_KEY  0x4f473841u
#define OG_PAGES    8u
#define OG_PAGE     528u

enum {
    OG_OP_PROBE   = 1,
    OG_OP_READ    = 2,
    OG_OP_ARM     = 3,
    OG_OP_ERASE   = 4,
    OG_OP_PROGRAM = 5,
    OG_OP_FORMAT  = 6,
};

#define OG_PROBE_ALLOW_NO_AUTH 0x01u

typedef struct {
    uint32_t magic;
    uint32_t port;
    uint32_t first;
    uint32_t count;
    uint32_t flags;
    uint8_t  data[OG_PAGE];
} og_request;

typedef struct {
    int32_t  status;
    uint32_t page_size;
    uint32_t block_size;
    uint32_t total_pages;
    uint32_t flags;
    uint32_t first;
    uint32_t count;
    uint32_t reserved[9]; /* [0]=armed, [1]=active_block, [2]=auth_ok */
    uint8_t  data[OG_PAGES * OG_PAGE];
} og_reply;

typedef char og_header_check[(offsetof(og_reply, data) == 64) ? 1 : -1];
typedef char og_reply_check[(sizeof(og_reply) == 4288) ? 1 : -1];

#endif
