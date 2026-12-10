#include "mc_ops.h"

#include <kernel.h>
#include <malloc.h>
#include <sifrpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tamtypes.h>
#include <unistd.h>
#include <zlib.h>

#include "ecc.h"
#include "og_assets.h"
#include "raw_protocol.h"

#define SB_MAGIC "Sony PS2 Memory Card Format "
#define SB_VER   "1.2.0.0"

#define DF_EXISTS 0x8000u
#define DF_DIR    0x0020u
#define DF_FILE   0x0010u

static SifRpcClientData_t g_client __attribute__((aligned(64)));
static int g_rpc_bound = 0;
static og_request g_req __attribute__((aligned(64)));
static og_reply g_rep __attribute__((aligned(64)));

static const uint8_t DELTA_EXPECTED[3] = { 0x70, 0xba, 0xc5 };

static const uint32_t OG_FAT_PLACES[31] = {
    17, 27, 32, 35, 41, 46, 54, 62, 66, 70, 81, 82, 87, 91, 93, 95,
    100, 109, 127, 129, 130, 136, 142, 145, 171, 173, 178, 18, 19, 20, 21
};

static const uint32_t OG_ROOT_PREFIX[28] = {
    0, 2, 277, 680, 857, 1211, 1286, 1622, 1865, 2171,
    2479, 2699, 3004, 3158, 3394, 3744, 3948, 4153, 4555, 4835,
    4882, 5236, 5377, 5756, 5976, 6239, 6503, 6716
};

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void fill_mc_time(uint8_t *dst8)
{
    dst8[0] = 0x00; /* reserved */
    dst8[1] = 0x00; /* sec */
    dst8[2] = 0x00; /* min */
    dst8[3] = 0x0c; /* hour */
    dst8[4] = 0x02; /* day */
    dst8[5] = 0x0c; /* month */
    wr16(dst8 + 6, 2026u);
}

static void fill_mc_entry(uint8_t *e512, uint16_t mode, uint32_t length,
                          uint32_t cluster, uint32_t dir_entry, const char *name)
{
    memset(e512, 0, 512);
    wr16(e512 + 0, mode);
    wr32(e512 + 4, length);
    fill_mc_time(e512 + 8);
    wr32(e512 + 16, cluster);
    wr32(e512 + 20, dir_entry);
    fill_mc_time(e512 + 24);
    if (name && name[0]) {
        size_t n = strlen(name);
        if (n > 31) n = 31;
        memcpy(e512 + 64, name, n);
    }
}

static int rpc_call(int op)
{
    if (!g_rpc_bound) return -1;
    int r = SifCallRpc(&g_client, op, 0, &g_req, sizeof(g_req), &g_rep, sizeof(g_rep), 0, 0);
    if (r < 0) return -3000 + r;
    return g_rep.status;
}

int og_rpc_init(void)
{
    int tries = 0;
    if (g_rpc_bound) return 0;
    while (tries++ < 200) {
        if (SifBindRpc(&g_client, OG_RPC, 0) < 0)
            return -1;
        if (g_client.server != 0) {
            g_rpc_bound = 1;
            return 0;
        }
        nopdelay();
    }
    return -2;
}

static int raw_probe(int port, og_card_mode_t mode)
{
    memset(&g_req, 0, sizeof(g_req));
    g_req.magic = OG_MAGIC;
    g_req.port = (uint32_t)port;
    g_req.flags = (mode == OG_MODE_3RD_PARTY) ? OG_PROBE_ALLOW_NO_AUTH : 0u;
    return rpc_call(OG_OP_PROBE);
}

static int raw_read(int port, uint32_t first_page, uint32_t count, uint8_t *dst528)
{
    while (count > 0) {
        uint32_t n = (count > OG_PAGES) ? OG_PAGES : count;
        memset(&g_req, 0, sizeof(g_req));
        g_req.magic = OG_MAGIC;
        g_req.port = (uint32_t)port;
        g_req.first = first_page;
        g_req.count = n;
        int r = rpc_call(OG_OP_READ);
        if (r < 0) return r;
        if (g_rep.count != n) return -1004;
        memcpy(dst528, g_rep.data, n * OG_PAGE);
        first_page += n;
        count -= n;
        dst528 += n * OG_PAGE;
    }
    return 0;
}

static int raw_arm(int port)
{
    memset(&g_req, 0, sizeof(g_req));
    g_req.magic = OG_MAGIC;
    g_req.port = (uint32_t)port;
    g_req.first = OG_ARM_KEY;
    return rpc_call(OG_OP_ARM);
}

static int raw_erase_block(int port, uint32_t block, uint32_t block_size)
{
    memset(&g_req, 0, sizeof(g_req));
    g_req.magic = OG_MAGIC;
    g_req.port = (uint32_t)port;
    g_req.first = block;
    g_req.count = block_size;
    return rpc_call(OG_OP_ERASE);
}

static int raw_program_page(int port, uint32_t page, const uint8_t *src528)
{
    memset(&g_req, 0, sizeof(g_req));
    g_req.magic = OG_MAGIC;
    g_req.port = (uint32_t)port;
    g_req.first = page;
    g_req.count = 1u;
    memcpy(g_req.data, src528, OG_PAGE);
    return rpc_call(OG_OP_PROGRAM);
}

static int read_superblock_meta(int port, uint8_t *sb528, og_card_info_t *info, int32_t bad_blocks[32])
{
    for (int i = 0; i < 32; i++) bad_blocks[i] = -1;
    int r = raw_read(port, 0u, 1u, sb528);
    if (r < 0) return r;

    info->fs_valid = (memcmp(sb528, SB_MAGIC, 28) == 0);
    if (!info->fs_valid) {
        strcpy(info->fs_version, "Unformatted");
        return 0;
    }

    memcpy(info->fs_version, sb528 + 28, 12);
    info->fs_version[12] = '\0';
    info->alloc_offset = rd32(sb528 + 52);
    info->alloc_end = rd32(sb528 + 56);
    int bcount = 0;
    for (int i = 0; i < 32; i++) {
        int32_t bb = (int32_t)rd32(sb528 + 208 + (size_t)i * 4u);
        bad_blocks[i] = bb;
        if (bb >= 0 && (uint32_t)bb < info->total_blocks)
            bcount++;
    }
    info->bad_blocks = bcount;
    return 0;
}

int og_probe_card(int port, og_card_mode_t mode, og_card_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->port = (uint32_t)port;
    if (og_rpc_init() < 0) {
        out->status = -1000;
        return out->status;
    }

    int r = raw_probe(port, mode);
    out->status = r;
    out->auth_ok = (int)g_rep.reserved[2];
    if (r < 0) return r;

    out->present = 1;
    out->page_size = g_rep.page_size;
    out->block_size = g_rep.block_size;
    out->total_pages = g_rep.total_pages;
    out->total_blocks = (out->block_size > 0) ? (out->total_pages / out->block_size) : 0;
    out->size_mb = (out->total_pages * out->page_size) / (1024u * 1024u);
    out->flags = g_rep.flags;

    uint8_t sb[OG_PAGE];
    int32_t bbl[32];
    if (read_superblock_meta(port, sb, out, bbl) == 0 && out->fs_valid) {
        if (out->total_pages == 16384u && out->alloc_offset == 273u) {
            uint8_t p254[OG_PAGE];
            if (raw_read(port, 254u, 1u, p254) == 0) {
                uint32_t c = crc32(0u, p254, 512u);
                if (c == OG_DESC_CRC32)
                    out->opengate_present = 1;
            }
        }
    }
    return 0;
}

static void emit_progress(og_progress_cb cb, void *ctx, int pct, const char *msg)
{
    if (cb) cb(pct, msg, ctx);
}

static int is_bad_block(const int32_t bad_blocks[32], uint32_t block)
{
    for (int i = 0; i < 32; i++) {
        if (bad_blocks[i] >= 0 && (uint32_t)bad_blocks[i] == block)
            return 1;
    }
    return 0;
}

static int erase_and_program_block_ex(int port, uint32_t block, uint32_t block_size,
                                      const uint8_t *blk_pages528, int verify_readback,
                                      char *err, int err_len)
{
    uint8_t *rb = NULL;
    if (verify_readback) {
        rb = (uint8_t *)malloc((size_t)block_size * OG_PAGE);
        if (!rb) {
            snprintf(err, (size_t)err_len, "Out of memory verifying block %lu", (unsigned long)block);
            return -12;
        }
    }

    int last_err = -20;
    for (int attempt = 0; attempt < 3; attempt++) {
        int r = raw_erase_block(port, block, block_size);
        if (r < 0) {
            snprintf(err, (size_t)err_len, "Erase failed at block %lu (%d)", (unsigned long)block, r);
            last_err = r;
            continue;
        }

        uint32_t base_page = block * block_size;
        int prog_err = 0;
        for (uint32_t i = 0; i < block_size; i++) {
            const uint8_t *pg = blk_pages528 + (size_t)i * OG_PAGE;
            if (og_page_is_erased(pg)) continue;
            r = raw_program_page(port, base_page + i, pg);
            if (r < 0) {
                snprintf(err, (size_t)err_len, "Program failed at page %lu (%d)",
                         (unsigned long)(base_page + i), r);
                last_err = r;
                prog_err = 1;
                break;
            }
        }
        if (prog_err) continue;

        if (!verify_readback)
            return 0;

        r = raw_read(port, base_page, block_size, rb);
        if (r < 0) {
            snprintf(err, (size_t)err_len, "Readback failed at block %lu (%d)", (unsigned long)block, r);
            last_err = r;
            continue;
        }

        int mismatch_found = 0;
        for (uint32_t i = 0; i < block_size; i++) {
            const uint8_t *exp_pg = blk_pages528 + (size_t)i * OG_PAGE;
            const uint8_t *got_pg = rb + (size_t)i * OG_PAGE;
            if (memcmp(exp_pg, got_pg, OG_PAGE) != 0) {
                uint32_t diff_cnt = 0;
                uint32_t first_off = 0;
                for (uint32_t k = 0; k < OG_PAGE; k++) {
                    if (exp_pg[k] != got_pg[k]) {
                        if (diff_cnt == 0) first_off = k;
                        diff_cnt++;
                    }
                }
                snprintf(err, (size_t)err_len,
                         "Verify p%lu +0x%03lx (%02X!=%02X, %luB)",
                         (unsigned long)(base_page + i), (unsigned long)first_off,
                         exp_pg[first_off], got_pg[first_off], (unsigned long)diff_cnt);
                last_err = -20;
                mismatch_found = 1;
                break;
            }
        }
        if (!mismatch_found) {
            free(rb);
            return 0;
        }
    }

    free(rb);
    return last_err;
}

static int erase_and_program_block(int port, uint32_t block, uint32_t block_size,
                                   const uint8_t *blk_pages528, char *err, int err_len)
{
    return erase_and_program_block_ex(port, block, block_size, blk_pages528, 1, err, err_len);
}

static int og_probe_card_wait(int port, og_card_mode_t mode, og_card_info_t *out,
                              int max_wait_sec, og_progress_cb cb, void *ctx)
{
    int r = og_probe_card(port, mode, out);
    if (r == 0)
        return 0;
    int max_tries = max_wait_sec * 2; /* 500 ms per retry */
    for (int t = 1; t <= max_tries; t++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Waiting for card ready (%d/%ds, code %d)...",
                 (t + 1) / 2, max_wait_sec, r);
        emit_progress(cb, ctx, 2, msg);
        usleep(500000);
        r = og_probe_card(port, mode, out);
        if (r == 0)
            return 0;
    }
    return r;
}

int og_ecc_write_probe(int port, og_card_mode_t mode, og_ecc_probe_result_t *out,
                       og_progress_cb cb, void *ctx)
{
    memset(out, 0, sizeof(*out));
    memcpy(out->written_delta, DELTA_EXPECTED, 3);

    og_card_info_t info;
    int r = og_probe_card_wait(port, mode, &info, 10, cb, ctx);
    if (r < 0) {
        out->rpc_err = r;
        snprintf(out->message, sizeof(out->message), "Card probe failed (%d)", r);
        return r;
    }
    if (info.total_blocks < 16u || info.block_size < 16u || info.block_size > 64u) {
        out->rpc_err = -1002;
        snprintf(out->message, sizeof(out->message), "Unsupported block geometry (%lu pages/blk)",
                 (unsigned long)info.block_size);
        return -1002;
    }

    size_t blk_bytes = (size_t)info.block_size * OG_PAGE;
    uint8_t *saved = (uint8_t *)malloc(blk_bytes);
    uint8_t *test_blk = (uint8_t *)malloc(blk_bytes);
    if (!saved || !test_blk) {
        free(saved);
        free(test_blk);
        snprintf(out->message, sizeof(out->message), "Out of memory during ECC check");
        return -12;
    }

    /* Pick an erased block near the end (below backup blocks) if available; else backup block total_blocks - 3 */
    uint32_t probe_blk = info.total_blocks - 3u;
    int all_erased = 0;
    for (uint32_t b = info.total_blocks - 3u; b >= info.total_blocks - 12u && b > 16u; b--) {
        if (raw_read(port, b * info.block_size, info.block_size, saved) == 0) {
            int clean = 1;
            for (uint32_t i = 0; i < info.block_size; i++) {
                if (!og_page_is_erased(saved + (size_t)i * OG_PAGE)) {
                    clean = 0;
                    break;
                }
            }
            if (clean) {
                probe_blk = b;
                all_erased = 1;
                break;
            }
        }
    }
    if (!all_erased) {
        probe_blk = info.total_blocks - 3u;
        r = raw_read(port, probe_blk * info.block_size, info.block_size, saved);
        if (r < 0) {
            free(saved);
            free(test_blk);
            out->rpc_err = r;
            snprintf(out->message, sizeof(out->message), "Failed reading test block %lu (%d)",
                     (unsigned long)probe_blk, r);
            return r;
        }
    }

    emit_progress(cb, ctx, 25, "Testing spare ECC preservation...");

    r = raw_arm(port);
    if (r < 0) {
        free(saved);
        free(test_blk);
        out->rpc_err = r;
        snprintf(out->message, sizeof(out->message), "Failed arming write mode (%d)", r);
        return r;
    }

    uint32_t test_page = probe_blk * info.block_size;
    memset(test_blk, 0xff, blk_bytes);
    memset(test_blk, 0x5a, 512);
    uint8_t base_ecc[16];
    og_ecc_page(test_blk, base_ecc);
    memcpy(test_blk + 512, base_ecc, 16);
    test_blk[512 + 9] ^= DELTA_EXPECTED[0];
    test_blk[512 + 10] ^= DELTA_EXPECTED[1];
    test_blk[512 + 11] ^= DELTA_EXPECTED[2];

    r = raw_erase_block(port, probe_blk, info.block_size);
    if (r >= 0) r = raw_program_page(port, test_page, test_blk);

    uint8_t rb[OG_PAGE];
    int rr = (r >= 0) ? raw_read(port, test_page, 1u, rb) : r;
    int data_ok = (rr >= 0 && memcmp(rb, test_blk, 512) == 0);

    /* Always restore original contents of probe_blk */
    char restore_err[96] = {0};
    if (all_erased) {
        raw_erase_block(port, probe_blk, info.block_size);
    } else {
        erase_and_program_block(port, probe_blk, info.block_size, saved, restore_err, sizeof(restore_err));
    }

    free(saved);
    free(test_blk);

    if (rr < 0) {
        out->rpc_err = rr;
        snprintf(out->message, sizeof(out->message), "ECC write test failed (%d)", rr);
        return rr;
    }

    for (int k = 0; k < 3; k++)
        out->readback_delta[k] = rb[512 + 9 + k] ^ base_ecc[9 + k];

    if (data_ok && memcmp(out->readback_delta, DELTA_EXPECTED, 3) == 0) {
        out->ok = 1;
        snprintf(out->message, sizeof(out->message), "Controller preserves custom spare ECC bytes.");
    } else {
        out->ok = 0;
        snprintf(out->message, sizeof(out->message),
                 "ECC overwritten by controller (%02X %02X %02X != %02X %02X %02X).",
                 out->readback_delta[0], out->readback_delta[1], out->readback_delta[2],
                 DELTA_EXPECTED[0], DELTA_EXPECTED[1], DELTA_EXPECTED[2]);
    }
    return 0;
}

int og_format_factory(int port, og_card_mode_t mode, char *err_msg, int err_len,
                      og_progress_cb cb, void *ctx)
{
    err_msg[0] = '\0';
    emit_progress(cb, ctx, 2, "Probing Memory Card...");

    og_card_info_t info;
    int r = og_probe_card_wait(port, mode, &info, 10, cb, ctx);
    if (r < 0) {
        snprintf(err_msg, (size_t)err_len, "Card not detected or auth rejected (%d).", r);
        return r;
    }
    if (info.page_size != 512u || info.block_size < 16u || info.block_size > 64u || info.total_blocks < 32u) {
        snprintf(err_msg, (size_t)err_len, "Unsupported card geometry.");
        return -1002;
    }

    uint8_t old_sb[OG_PAGE];
    int32_t bad_blocks[32];
    read_superblock_meta(port, old_sb, &info, bad_blocks);

    uint32_t cpb = info.block_size / 2u;
    uint32_t cpc = info.total_pages / 2u;
    uint32_t num_fat = (cpc + 255u) / 256u;
    uint32_t num_ifc = (num_fat + 255u) / 256u;
    if (num_ifc > 32u) {
        snprintf(err_msg, (size_t)err_len, "Card size exceeds PS2 IFC limit.");
        return -1003;
    }

    uint32_t ifc_start = cpb;
    uint32_t fat_start = ifc_start + num_ifc;
    uint32_t alloc_offset = fat_start + num_fat;
    uint32_t alloc_end = cpc - 2u * cpb - alloc_offset;

    uint32_t backup1 = info.total_blocks - 1u;
    uint32_t backup2 = info.total_blocks - 2u;
    uint32_t meta_end_cluster = alloc_offset + 1u; /* includes root cluster 0 */
    uint32_t meta_blocks = (meta_end_cluster * 2u + info.block_size - 1u) / info.block_size;

    size_t blk_bytes = (size_t)info.block_size * OG_PAGE;
    uint8_t *blk_buf = (uint8_t *)malloc(blk_bytes);
    if (!blk_buf) {
        snprintf(err_msg, (size_t)err_len, "Out of memory.");
        return -12;
    }

    r = raw_arm(port);
    if (r < 0) {
        free(blk_buf);
        snprintf(err_msg, (size_t)err_len, "Failed arming write mode (%d).", r);
        return r;
    }

    /* Erase all non-bad user blocks >= meta_blocks up to total_blocks - 3 */
    uint32_t usable_blocks = info.total_blocks - 2u;
    for (uint32_t b = meta_blocks; b < usable_blocks; b++) {
        if ((b % 32u) == 0u || b + 1u == usable_blocks) {
            int pct = 5 + (int)(((b - meta_blocks) * 75u) / (usable_blocks - meta_blocks + 1u));
            char step[64];
            snprintf(step, sizeof(step), "Erasing block %lu / %lu...",
                     (unsigned long)b, (unsigned long)(usable_blocks - 1u));
            emit_progress(cb, ctx, pct, step);
        }
        if (is_bad_block(bad_blocks, b)) continue;
        r = raw_erase_block(port, b, info.block_size);
        if (r < 0) {
            free(blk_buf);
            snprintf(err_msg, (size_t)err_len, "Erase failed at block %lu (%d).",
                     (unsigned long)b, r);
            return r;
        }
    }

    /* Build and write metadata blocks 0 .. meta_blocks - 1 (write block 0 LAST for safety) */
    for (int pass = 0; pass < 2; pass++) {
        uint32_t b_start = (pass == 0) ? 1u : 0u;
        uint32_t b_end = (pass == 0) ? meta_blocks : 1u;

        for (uint32_t b = b_start; b < b_end; b++) {
            emit_progress(cb, ctx, pass == 0 ? 85 : 95,
                          pass == 0 ? "Writing PS2 FAT & root directory..." : "Writing PS2 Superblock...");
            memset(blk_buf, 0xff, blk_bytes);

            for (uint32_t p_in_blk = 0; p_in_blk < info.block_size; p_in_blk++) {
                uint32_t pg = b * info.block_size + p_in_blk;
                uint32_t clus = pg / 2u;
                uint32_t half = pg & 1u;
                uint8_t *d = blk_buf + (size_t)p_in_blk * OG_PAGE;
                int touched = 0;

                if (pg == 0u) {
                    /* Superblock */
                    memset(d, 0, 512);
                    memcpy(d + 0, SB_MAGIC, 28);
                    memcpy(d + 28, SB_VER, 7);
                    wr16(d + 40, 512u);
                    wr16(d + 42, 2u);
                    wr16(d + 44, (uint16_t)info.block_size);
                    wr16(d + 46, 0xff00u);
                    wr32(d + 48, cpc);
                    wr32(d + 52, alloc_offset);
                    wr32(d + 56, alloc_end);
                    wr32(d + 60, 0u);
                    wr32(d + 64, backup1);
                    wr32(d + 68, backup2);
                    for (uint32_t i = 0; i < 32u; i++)
                        wr32(d + 80u + i * 4u, (i < num_ifc) ? (ifc_start + i) : 0xffffffffu);
                    for (uint32_t i = 0; i < 32u; i++)
                        wr32(d + 208u + i * 4u, (uint32_t)bad_blocks[i]);
                    d[336] = 2u;
                    d[337] = (uint8_t)info.flags;
                    touched = 1;
                } else if (clus >= ifc_start && clus < fat_start) {
                    uint32_t ifc_i = clus - ifc_start;
                    for (uint32_t e = 0; e < 128u; e++) {
                        uint32_t fat_i = ifc_i * 256u + half * 128u + e;
                        wr32(d + e * 4u, (fat_i < num_fat) ? (fat_start + fat_i) : 0xffffffffu);
                    }
                    touched = 1;
                } else if (clus >= fat_start && clus < alloc_offset) {
                    uint32_t fat_i = clus - fat_start;
                    for (uint32_t e = 0; e < 128u; e++) {
                        uint32_t rel_c = fat_i * 256u + half * 128u + e;
                        uint32_t val = 0xffffffffu;
                        if (rel_c == 0u) {
                            val = 0xffffffffu; /* root directory cluster 0 */
                        } else if (rel_c < alloc_end) {
                            uint32_t abs_blk = (alloc_offset + rel_c) / cpb;
                            val = is_bad_block(bad_blocks, abs_blk) ? 0xffffffffu : 0x7fffffffu;
                        }
                        wr32(d + e * 4u, val);
                    }
                    touched = 1;
                } else if (clus == alloc_offset) {
                    /* Root cluster */
                    if (half == 0u)
                        fill_mc_entry(d, (uint16_t)(DF_EXISTS | DF_DIR | 0x0427u), 2u, 0u, 0u, ".");
                    else
                        fill_mc_entry(d, (uint16_t)(DF_EXISTS | DF_DIR | 0x2426u), 0u, 0u, 0u, "..");
                    touched = 1;
                }

                if (touched)
                    og_ecc_page(d, d + 512);
            }

            r = erase_and_program_block(port, b, info.block_size, blk_buf, err_msg, err_len);
            if (r < 0) {
                free(blk_buf);
                return r;
            }
        }
    }

    free(blk_buf);
    emit_progress(cb, ctx, 100, "Clean Factory PS2 Format complete.");
    return 0;
}

static uint32_t g_fat_places[512];

static uint32_t og_fat_offset_page(uint32_t rel_c)
{
    uint32_t fc = g_fat_places[rel_c / 256u];
    return fc * 2u + (rel_c % 256u) / 128u;
}

static uint32_t og_get_fat(const uint8_t *img, uint32_t rel_c)
{
    uint32_t pg = og_fat_offset_page(rel_c);
    uint32_t off = (rel_c % 128u) * 4u;
    return rd32(img + (size_t)pg * OG_PAGE + off);
}

static void og_set_fat(uint8_t *img, uint32_t rel_c, uint32_t val)
{
    uint32_t pg = og_fat_offset_page(rel_c);
    uint32_t off = (rel_c % 128u) * 4u;
    wr32(img + (size_t)pg * OG_PAGE + off, val);
}

int og_install_opengate(int port, og_card_mode_t mode, char *err_msg, int err_len,
                        og_progress_cb cb, void *ctx)
{
    err_msg[0] = '\0';
    emit_progress(cb, ctx, 2, "Checking card compatibility...");

    og_card_info_t info;
    int r = og_probe_card_wait(port, mode, &info, 10, cb, ctx);
    if (r < 0) {
        snprintf(err_msg, (size_t)err_len, "Card probe failed (%d).", r);
        return r;
    }
    if (info.page_size != 512u ||
        (info.block_size != 16u && info.block_size != 32u) ||
        (info.total_pages != 16384u && info.total_pages != 32768u &&
         info.total_pages != 65536u && info.total_pages != 131072u &&
         info.total_pages != 262144u)) {
        snprintf(err_msg, (size_t)err_len,
                 "Unsupported OpenGate geometry (%lu MB, %lu pg/blk).",
                 (unsigned long)info.size_mb, (unsigned long)info.block_size);
        return -1002;
    }

    const uint32_t pages_per_blk = info.block_size;
    const uint32_t clusters_per_blk = pages_per_blk / 2u;
    const uint32_t total_pages = info.total_pages;
    const uint32_t total_blocks = total_pages / pages_per_blk;
    const uint32_t clusters_per_card = total_pages / 2u;
    const uint32_t alloc_off = (total_pages > 131072u) ? 530u : 273u;
    const uint32_t num_ifc = (total_pages > 131072u) ? 2u : 1u;
    const uint32_t img_blocks = 16384u / pages_per_blk;
    const uint32_t max_img_blk = (img_blocks < total_blocks - 2u) ? img_blocks : (total_blocks - 2u);
    const uint32_t ifc_blk = 32u / pages_per_blk;
    const uint32_t ifc_blk2 = (273u * 2u) / pages_per_blk;
    const uint32_t trig_blk = 201u / pages_per_blk;
    const uint32_t desc_blk = 254u / pages_per_blk;
    const uint32_t root0_blk = (alloc_off * 2u) / pages_per_blk;
    const uint32_t iop_blk = 10310u / pages_per_blk;
    const uint32_t ldr_blk_lo = 15000u / pages_per_blk;
    const uint32_t ldr_blk_hi = 15290u / pages_per_blk;
    const uint32_t boot_start_blk = (alloc_off / clusters_per_blk) + 2u;

    /* Non-destructive ECC write probe BEFORE touching card layout */
    og_ecc_probe_result_t ecc_res;
    r = og_ecc_write_probe(port, mode, &ecc_res, cb, ctx);
    if (r < 0) {
        snprintf(err_msg, (size_t)err_len, "%s", ecc_res.message);
        return r;
    }
    if (!ecc_res.ok) {
        snprintf(err_msg, (size_t)err_len, "%s", ecc_res.message);
        return -30;
    }

    emit_progress(cb, ctx, 12, "Decompressing embedded OpenGate assets...");

    const size_t img_size = 16384u * OG_PAGE;
    uint8_t *img = (uint8_t *)malloc(img_size);
    uint8_t *wle = (uint8_t *)malloc(OG_WLE_RAW_LEN);
    uint8_t *loader = (uint8_t *)malloc(OG_LOADER_RAW_LEN);
    if (!img || !wle || !loader) {
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Out of memory allocating install buffers.");
        return -12;
    }

    uLongf l_len = OG_LOADER_RAW_LEN;
    uLongf w_len = OG_WLE_RAW_LEN;
    if (uncompress(loader, &l_len, og_loader_z, og_loader_z_len) != Z_OK ||
        l_len != OG_LOADER_RAW_LEN || crc32(0u, loader, OG_LOADER_RAW_LEN) != OG_LOADER_CRC32) {
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Embedded loader CRC mismatch.");
        return -40;
    }
    if (uncompress(wle, &w_len, og_wle_z, og_wle_z_len) != Z_OK ||
        w_len != OG_WLE_RAW_LEN || crc32(0u, wle, OG_WLE_RAW_LEN) != OG_WLE_CRC32) {
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Embedded wLE R3Z CRC mismatch.");
        return -41;
    }

    /* Preserve any factory bad blocks from existing superblock */
    uint8_t old_sb[OG_PAGE];
    int32_t bad_blocks[32];
    read_superblock_meta(port, old_sb, &info, bad_blocks);

    /* Ensure no fixed OpenGate block is in bad_blocks */
    if (is_bad_block(bad_blocks, 0) || is_bad_block(bad_blocks, ifc_blk) ||
        (num_ifc > 1u && is_bad_block(bad_blocks, ifc_blk2)) ||
        is_bad_block(bad_blocks, trig_blk) || is_bad_block(bad_blocks, desc_blk) ||
        is_bad_block(bad_blocks, root0_blk) || is_bad_block(bad_blocks, iop_blk)) {
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Critical fixed block is marked bad on this card.");
        return -42;
    }
    for (uint32_t b = ldr_blk_lo; b <= ldr_blk_hi; b++) {
        if (is_bad_block(bad_blocks, b)) {
            free(img);
            free(wle);
            free(loader);
            snprintf(err_msg, (size_t)err_len, "Loader block %lu is marked bad on this card.",
                     (unsigned long)b);
            return -42;
        }
    }

    memset(img, 0xff, img_size);

    /* 1. Superblock (page 0) */
    const uint32_t alloc_end = clusters_per_card - 2u * clusters_per_blk - alloc_off;
    const uint32_t num_fat = (alloc_end + 255u) / 256u;

    /* Build dynamic FAT cluster table: first 31 entries fixed at OG_FAT_PLACES[0..30],
     * extra entries for 16/32/64 MB packed cleanly into unused clusters in 17..272,
     * and for 128 MB into 274..529 (with second IFC at cluster 273).
     */
    uint8_t fc_used[530];
    memset(fc_used, 0, sizeof(fc_used));
    for (uint32_t i = 0; i < 31u; i++) {
        g_fat_places[i] = OG_FAT_PLACES[i];
        fc_used[OG_FAT_PLACES[i]] = 1u;
    }
    uint32_t fi_next = 31u;
    static const uint32_t fc_ranges[5][2] = {
        { 180u, 272u }, { 17u, 95u }, { 128u, 179u }, { 96u, 127u }, { 274u, 529u }
    };
    for (int ri = 0; ri < 5 && fi_next < num_fat; ri++) {
        for (uint32_t c = fc_ranges[ri][0]; c <= fc_ranges[ri][1] && fi_next < num_fat; c++) {
            if (c >= alloc_off) break;
            if (!fc_used[c]) {
                fc_used[c] = 1u;
                g_fat_places[fi_next++] = c;
            }
        }
    }
    if (fi_next < num_fat) {
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Too many FAT clusters for OpenGate layout.");
        return -42;
    }

    uint8_t *sb = img;
    memset(sb, 0, 512);
    memcpy(sb + 0, SB_MAGIC, 28);
    memcpy(sb + 28, SB_VER, 7);
    wr16(sb + 40, 512u);
    wr16(sb + 42, 2u);
    wr16(sb + 44, (uint16_t)pages_per_blk);
    wr16(sb + 46, 0xff00u);
    wr32(sb + 48, clusters_per_card);
    wr32(sb + 52, alloc_off);
    wr32(sb + 56, alloc_end);
    wr32(sb + 60, 0u);
    wr32(sb + 64, total_blocks - 1u);
    wr32(sb + 68, total_blocks - 2u);
    for (int i = 0; i < 32; i++) {
        uint32_t ifc_c = 0xffffffffu;
        if (i == 0) ifc_c = 16u;
        else if (i == 1 && num_ifc > 1u) ifc_c = 273u;
        wr32(sb + 80 + i * 4, ifc_c);
    }
    for (int i = 0; i < 32; i++)
        wr32(sb + 208 + i * 4, (uint32_t)bad_blocks[i]);
    sb[336] = 2u;
    sb[337] = (uint8_t)info.flags;

    /* 2. IFC (cluster 16 -> pages 32..33, plus cluster 273 -> pages 546..547 for 128 MB) */
    for (uint32_t ifc_i = 0; ifc_i < num_ifc; ifc_i++) {
        uint32_t ifc_clus = (ifc_i == 0u) ? 16u : 273u;
        uint32_t pg0 = ifc_clus * 2u;
        memset(img + (size_t)pg0 * OG_PAGE, 0, 512);
        memset(img + (size_t)(pg0 + 1u) * OG_PAGE, 0, 512);
        for (uint32_t i = 0; i < 256u; i++) {
            uint32_t pg = pg0 + (i >= 128u ? 1u : 0u);
            uint32_t fi = ifc_i * 256u + i;
            uint32_t val = (fi < num_fat) ? g_fat_places[fi] : 0xffffffffu;
            wr32(img + (size_t)pg * OG_PAGE + (i % 128u) * 4u, val);
        }
    }

    /* 3. FAT pages initialized free/eof */
    for (uint32_t i = 0; i < num_fat; i++) {
        uint32_t fc = g_fat_places[i];
        memset(img + (size_t)(fc * 2u) * OG_PAGE, 0, 512);
        memset(img + (size_t)(fc * 2u + 1u) * OG_PAGE, 0, 512);
    }
    for (uint32_t c = 0; c < num_fat * 256u; c++) {
        uint32_t val = (c < alloc_end) ? 0x7fffffffu : 0xffffffffu;
        if (c < alloc_end) {
            uint32_t blk = (alloc_off + c) / clusters_per_blk;
            if (is_bad_block(bad_blocks, blk))
                val = 0xffffffffu;
        }
        og_set_fat(img, c, val);
    }

    /* 4. Root directory chain: OG_ROOT_PREFIX[28] + 2000..2099 (128 clusters = 256 entries),
     * substituting any non-fixed cluster that falls inside bad_blocks[] with a healthy free cluster.
     */
    uint32_t root_chain[128];
    for (int i = 0; i < 28; i++) root_chain[i] = OG_ROOT_PREFIX[i];
    for (int i = 0; i < 100; i++) root_chain[28 + i] = 2000u + (uint32_t)i;
    for (int i = 0; i < 128; i++) {
        uint32_t c = root_chain[i];
        uint32_t blk = (alloc_off + c) / clusters_per_blk;
        if (i != 0 && i != 20 && is_bad_block(bad_blocks, blk)) {
            uint32_t rep = 0xffffffffu;
            /* Preserve exact McCache/FAT-page access sequence by replacing inside the same 128-cluster FAT page (or 256-cluster FAT bucket) */
            uint32_t half_base = (c / 128u) * 128u;
            uint32_t buck_base = (c / 256u) * 256u;
            for (int pass_b = 0; pass_b < 2 && rep == 0xffffffffu; pass_b++) {
                uint32_t lo = (pass_b == 0) ? half_base : buck_base;
                uint32_t hi = (pass_b == 0) ? (half_base + 128u) : (buck_base + 256u);
                if (hi > alloc_end) hi = alloc_end;
                for (uint32_t cand = lo; cand < hi; cand++) {
                    if (cand == 0u) continue;
                    uint32_t cblk = (alloc_off + cand) / clusters_per_blk;
                    if (cblk >= max_img_blk || cblk == iop_blk ||
                        (cblk >= ldr_blk_lo && cblk <= ldr_blk_hi) || is_bad_block(bad_blocks, cblk))
                        continue;
                    int used = 0;
                    for (int k = 0; k < 128; k++) {
                        if (root_chain[k] == cand) { used = 1; break; }
                    }
                    if (!used && og_get_fat(img, cand) == 0x7fffffffu) {
                        rep = cand;
                        break;
                    }
                }
            }
            if (rep == 0xffffffffu) {
                free(img);
                free(wle);
                free(loader);
                snprintf(err_msg, (size_t)err_len, "Too many bad blocks in root chain.");
                return -42;
            }
            root_chain[i] = rep;
        }
    }
    for (int i = 0; i < 128; i++) {
        uint32_t c = root_chain[i];
        uint32_t next = (i + 1 < 128) ? (0x80000000u | root_chain[i + 1]) : 0xffffffffu;
        og_set_fat(img, c, next);
        memset(img + (size_t)((alloc_off + c) * 2u) * OG_PAGE, 0, 512);
        memset(img + (size_t)((alloc_off + c) * 2u + 1u) * OG_PAGE, 0, 512);
    }
    fill_mc_entry(img + (size_t)(alloc_off * 2u) * OG_PAGE,
                  (uint16_t)(DF_EXISTS | DF_DIR | 0x0427u), 256u, 0u, 0u, ".");
    fill_mc_entry(img + (size_t)(alloc_off * 2u + 1u) * OG_PAGE,
                  (uint16_t)(DF_EXISTS | DF_DIR | 0x2426u), 0u, 0u, 0u, "..");

    /* 5. Reserve loader + bootstrap + XMCMAN restore pages 15000..15290 (rel clusters 7227..7372) */
    for (uint32_t c = 7227u; c <= 7372u; c++) {
        uint32_t next = (c < 7372u) ? (0x80000000u | (c + 1u)) : 0xffffffffu;
        og_set_fat(img, c, next);
    }
    for (uint32_t p = 0; p < 291u; p++)
        memcpy(img + (size_t)(15000u + p) * OG_PAGE, loader + (size_t)p * 512u, 512);

    /* 5b. Shield trigger FAT block (page 201) and descriptor FAT block (page 254)
     * from game-save allocation across all supported geometries (8/16/32/64 MB).
     * Preserve existing root_chain links (e.g. 4153, 4835) and non-erased page 201[0] (4224).
     */
    for (uint32_t fi = 0; fi < num_fat; fi++) {
        uint32_t fblk = (g_fat_places[fi] * 2u) / pages_per_blk;
        if (fblk == trig_blk || fblk == desc_blk) {
            uint32_t c_lo = fi * 256u;
            uint32_t c_hi = c_lo + 256u;
            if (c_hi > alloc_end) c_hi = alloc_end;
            for (uint32_t c = c_lo; c < c_hi; c++) {
                if (og_get_fat(img, c) == 0x7fffffffu)
                    og_set_fat(img, c, (c == 4224u) ? 0xfffffffeu : 0xffffffffu);
            }
        }
    }

    /* 6. Allocate BOOT dir (2 clusters) + BOOT/BOOT.ELF clusters from pure unused blocks */
    uint32_t boot_need = 2u + (OG_WLE_RAW_LEN + 1023u) / 1024u;
    uint32_t *boot_clus = (uint32_t *)malloc((size_t)boot_need * sizeof(uint32_t));
    if (!boot_clus) {
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Out of memory allocating FAT clusters.");
        return -12;
    }

    uint8_t used_boot_blk[1024];
    memset(used_boot_blk, 0, sizeof(used_boot_blk));

    /* Reserve a dedicated pure free block for BOOT directory (2 clusters) */
    uint32_t dir_blk = 0;
    for (uint32_t blk = boot_start_blk; blk < max_img_blk; blk++) {
        if (blk == iop_blk || (blk >= ldr_blk_lo && blk <= ldr_blk_hi) || is_bad_block(bad_blocks, blk))
            continue;
        uint32_t base_c = blk * clusters_per_blk - alloc_off;
        int pure_free = 1;
        for (uint32_t j = 0; j < clusters_per_blk; j++) {
            uint32_t rc = base_c + j;
            if (rc >= alloc_end || og_get_fat(img, rc) != 0x7fffffffu) {
                pure_free = 0;
                break;
            }
        }
        if (pure_free) {
            dir_blk = blk;
            used_boot_blk[blk] = 1u;
            boot_clus[0] = base_c;
            boot_clus[1] = base_c + 1u;
            break;
        }
    }

    uint32_t found = (dir_blk != 0u) ? 2u : 0u;
    for (uint32_t blk = boot_start_blk; blk < max_img_blk && found < boot_need; blk++) {
        if (blk == iop_blk || (blk >= ldr_blk_lo && blk <= ldr_blk_hi) ||
            is_bad_block(bad_blocks, blk) || used_boot_blk[blk])
            continue;
        uint32_t base_c = blk * clusters_per_blk - alloc_off;
        int pure_free = 1;
        for (uint32_t j = 0; j < clusters_per_blk; j++) {
            uint32_t rc = base_c + j;
            if (rc >= alloc_end || og_get_fat(img, rc) != 0x7fffffffu) {
                pure_free = 0;
                break;
            }
        }
        if (!pure_free) continue;
        used_boot_blk[blk] = 1u;
        for (uint32_t j = 0; j < clusters_per_blk && found < boot_need; j++)
            boot_clus[found++] = base_c + j;
    }
    if (found != boot_need) {
        free(boot_clus);
        free(img);
        free(wle);
        free(loader);
        snprintf(err_msg, (size_t)err_len, "Insufficient free blocks for BOOT.ELF.");
        return -43;
    }

    /* Populate BOOT.ELF data pages first (ECC computed before flashing) */
    uint32_t wle_rem = OG_WLE_RAW_LEN;
    uint32_t wle_off = 0;
    for (uint32_t i = 2u; i < boot_need; i++) {
        uint32_t pg0 = (alloc_off + boot_clus[i]) * 2u;
        for (uint32_t half = 0; half < 2u; half++) {
            uint8_t *dst = img + (size_t)(pg0 + half) * OG_PAGE;
            memset(dst, 0, 512);
            if (wle_rem > 0) {
                uint32_t take = (wle_rem > 512u) ? 512u : wle_rem;
                memcpy(dst, wle + wle_off, take);
                wle_off += take;
                wle_rem -= take;
            }
            og_ecc_page(dst, dst + 512);
        }
    }

    free(wle);
    free(loader);

    /* 7. OPENGATE1 / OPENGATE2 pages 10310..10311 */
    memcpy(img + 10310u * OG_PAGE, og_iop_1024, 512);
    memcpy(img + 10311u * OG_PAGE, og_iop_1024 + 512u, 512);

    emit_progress(cb, ctx, 20, "Arming raw Memory Card writer...");
    r = raw_arm(port);
    if (r < 0) {
        free(boot_clus);
        free(img);
        snprintf(err_msg, (size_t)err_len, "Failed arming write mode (%d).", r);
        return r;
    }

    /* Phase 0: Write & verify BOOT.ELF blocks first, relocating any marginal/bad block */
    uint8_t written_blk[1024];
    memset(written_blk, 0, sizeof(written_blk));
    uint32_t elf_blks_total = (boot_need - 2u + clusters_per_blk - 1u) / clusters_per_blk + 40u;
    uint32_t done_blocks = 0;
    uint32_t remaps = 0;

    for (uint32_t i = 2u; i < boot_need; i++) {
        uint32_t blk = (alloc_off + boot_clus[i]) / clusters_per_blk;
        if (written_blk[blk]) continue;

        char step[64];
        snprintf(step, sizeof(step), "Writing BOOT.ELF block %lu...", (unsigned long)blk);
        emit_progress(cb, ctx, 22 + (int)((done_blocks * 55u) / (elf_blks_total + 1u)), step);

        r = erase_and_program_block_ex(port, blk, pages_per_blk,
                                       img + (size_t)blk * pages_per_blk * OG_PAGE, 0, err_msg, err_len);
        while (r < 0) {
            if (remaps >= 16u) {
                free(boot_clus);
                free(img);
                return r;
            }
            /* Record failing block in bad_blocks[] and relocate its clusters */
            int added = 0;
            for (int bi = 0; bi < 32; bi++) {
                if (bad_blocks[bi] == (int32_t)blk) { added = 1; break; }
                if (bad_blocks[bi] < 0) { bad_blocks[bi] = (int32_t)blk; added = 1; break; }
            }
            if (!added) {
                free(boot_clus);
                free(img);
                return r;
            }
            uint32_t old_base_c = blk * clusters_per_blk - alloc_off;
            for (uint32_t j = 0; j < clusters_per_blk; j++) {
                if (old_base_c + j < alloc_end)
                    og_set_fat(img, old_base_c + j, 0xffffffffu);
            }

            uint32_t rep_blk = 0;
            for (uint32_t cand = blk + 1u; cand < max_img_blk; cand++) {
                if (cand == iop_blk || (cand >= ldr_blk_lo && cand <= ldr_blk_hi) ||
                    is_bad_block(bad_blocks, cand) || used_boot_blk[cand] || written_blk[cand])
                    continue;
                uint32_t c_base = cand * clusters_per_blk - alloc_off;
                int pure = 1;
                for (uint32_t j = 0; j < clusters_per_blk; j++) {
                    uint32_t rc = c_base + j;
                    if (rc >= alloc_end || og_get_fat(img, rc) != 0x7fffffffu) {
                        pure = 0;
                        break;
                    }
                }
                if (pure) { rep_blk = cand; break; }
            }
            if (rep_blk == 0u) {
                free(boot_clus);
                free(img);
                return r;
            }

            used_boot_blk[rep_blk] = 1u;
            uint32_t rep_base_c = rep_blk * clusters_per_blk - alloc_off;
            memcpy(img + (size_t)rep_blk * pages_per_blk * OG_PAGE,
                   img + (size_t)blk * pages_per_blk * OG_PAGE, (size_t)pages_per_blk * OG_PAGE);
            memset(img + (size_t)blk * pages_per_blk * OG_PAGE, 0xff, (size_t)pages_per_blk * OG_PAGE);
            for (uint32_t k = 2u; k < boot_need; k++) {
                if ((alloc_off + boot_clus[k]) / clusters_per_blk == blk) {
                    uint32_t slot_j = boot_clus[k] - old_base_c;
                    boot_clus[k] = rep_base_c + slot_j;
                }
            }
            remaps++;
            blk = rep_blk;
            snprintf(step, sizeof(step), "Remapped bad blk; verifying blk %lu...", (unsigned long)blk);
            emit_progress(cb, ctx, 22 + (int)((done_blocks * 55u) / (elf_blks_total + 1u)), step);
            r = erase_and_program_block(port, blk, pages_per_blk,
                                        img + (size_t)blk * pages_per_blk * OG_PAGE, err_msg, err_len);
        }
        written_blk[blk] = 1u;
        done_blocks++;
    }

    /* Populate BOOT directory in dir_blk, verify/remap dir_blk before locking FAT & root[2] */
    while (1) {
        memset(img + (size_t)dir_blk * pages_per_blk * OG_PAGE, 0xff, (size_t)pages_per_blk * OG_PAGE);
        fill_mc_entry(img + (size_t)((alloc_off + boot_clus[0]) * 2u) * OG_PAGE,
                      (uint16_t)(DF_EXISTS | DF_DIR | 0x0427u), 0u, 0u, 2u, ".");
        fill_mc_entry(img + (size_t)((alloc_off + boot_clus[0]) * 2u + 1u) * OG_PAGE,
                      (uint16_t)(DF_EXISTS | DF_DIR | 0x2426u), 0u, 0u, 0u, "..");
        fill_mc_entry(img + (size_t)((alloc_off + boot_clus[1]) * 2u) * OG_PAGE,
                      (uint16_t)(DF_EXISTS | DF_FILE | 0x0497u), OG_WLE_RAW_LEN, boot_clus[2], 0u, "BOOT.ELF");
        memset(img + (size_t)((alloc_off + boot_clus[1]) * 2u + 1u) * OG_PAGE, 0, 512);
        for (uint32_t i = 0; i < 4u; i++) {
            uint8_t *pg = img + (size_t)((alloc_off + boot_clus[0]) * 2u + i) * OG_PAGE;
            og_ecc_page(pg, pg + 512);
        }
        r = erase_and_program_block(port, dir_blk, pages_per_blk,
                                    img + (size_t)dir_blk * pages_per_blk * OG_PAGE, err_msg, err_len);
        if (r == 0) {
            written_blk[dir_blk] = 1u;
            break;
        }
        if (remaps >= 16u) {
            free(boot_clus);
            free(img);
            return r;
        }
        int added = 0;
        for (int bi = 0; bi < 32; bi++) {
            if (bad_blocks[bi] == (int32_t)dir_blk) { added = 1; break; }
            if (bad_blocks[bi] < 0) { bad_blocks[bi] = (int32_t)dir_blk; added = 1; break; }
        }
        if (!added) {
            free(boot_clus);
            free(img);
            return r;
        }
        uint32_t old_base_c = dir_blk * clusters_per_blk - alloc_off;
        for (uint32_t j = 0; j < clusters_per_blk; j++) {
            if (old_base_c + j < alloc_end)
                og_set_fat(img, old_base_c + j, 0xffffffffu);
        }
        memset(img + (size_t)dir_blk * pages_per_blk * OG_PAGE, 0xff, (size_t)pages_per_blk * OG_PAGE);
        uint32_t new_dir = 0;
        for (uint32_t cand = dir_blk + 1u; cand < max_img_blk; cand++) {
            if (cand == iop_blk || (cand >= ldr_blk_lo && cand <= ldr_blk_hi) ||
                is_bad_block(bad_blocks, cand) || used_boot_blk[cand] || written_blk[cand])
                continue;
            uint32_t c_base = cand * clusters_per_blk - alloc_off;
            int pure = 1;
            for (uint32_t j = 0; j < clusters_per_blk; j++) {
                uint32_t rc = c_base + j;
                if (rc >= alloc_end || og_get_fat(img, rc) != 0x7fffffffu) {
                    pure = 0;
                    break;
                }
            }
            if (pure) { new_dir = cand; break; }
        }
        if (new_dir == 0u) {
            free(boot_clus);
            free(img);
            return r;
        }
        used_boot_blk[new_dir] = 1u;
        dir_blk = new_dir;
        boot_clus[0] = dir_blk * clusters_per_blk - alloc_off;
        boot_clus[1] = boot_clus[0] + 1u;
        remaps++;
    }

    /* Finalize bad_block_list in Superblock, FAT chains, root[2], ECC, desc, and trigger */
    for (int bi = 0; bi < 32; bi++)
        wr32(sb + 208 + bi * 4, (uint32_t)bad_blocks[bi]);

    og_set_fat(img, boot_clus[0], 0x80000000u | boot_clus[1]);
    og_set_fat(img, boot_clus[1], 0xffffffffu);
    for (uint32_t i = 2u; i < boot_need; i++) {
        uint32_t val = (i + 1u < boot_need) ? (0x80000000u | boot_clus[i + 1u]) : 0xffffffffu;
        og_set_fat(img, boot_clus[i], val);
    }

    fill_mc_entry(img + (size_t)((alloc_off + root_chain[1]) * 2u) * OG_PAGE,
                  (uint16_t)(DF_EXISTS | DF_DIR | 0x0427u), 3u, boot_clus[0], 0u, "BOOT");

    /* Occupy root[3..39] with hidden ".." entries (mode 0xa426, identical to root[1]) so MCMAN
     * places BADATA-SYSTEM/BEDATA-SYSTEM/BIDATA-SYSTEM and game saves at root[42+] (after
     * OPENGATE1/OPENGATE2), while wLaunchELF (which filters "." and "..") and PS2 Browser
     * (which filters DF_HIDDEN) show zero extra rows.
     */
    for (uint32_t idx = 3u; idx < 40u; idx++) {
        uint32_t rc = root_chain[idx / 2u];
        uint32_t pg_idx = (alloc_off + rc) * 2u + (idx % 2u);
        fill_mc_entry(img + (size_t)pg_idx * OG_PAGE,
                      (uint16_t)(DF_EXISTS | DF_DIR | 0x2426u),
                      0u, 0u, 0u, "..");
    }

    free(boot_clus);

    /* Compute normal ECC across all non-BOOT.ELF touched pages */
    for (uint32_t p = 0; p < 16384u; p++) {
        uint32_t blk = p / pages_per_blk;
        if (written_blk[blk]) continue;
        uint8_t *pg = img + (size_t)p * OG_PAGE;
        int erased = 1;
        for (int k = 0; k < 512; k++) {
            if (pg[k] != 0xff) { erased = 0; break; }
        }
        if (!erased)
            og_ecc_page(pg, pg + 512);
    }

    /* Descriptor page 254 + Trigger page 201 ECC delta */
    memcpy(img + 254u * OG_PAGE, og_desc_512, 512);
    og_ecc_page(img + 254u * OG_PAGE, img + 254u * OG_PAGE + 512);
    img[201u * OG_PAGE + 512u + 9u]  ^= DELTA_EXPECTED[0];
    img[201u * OG_PAGE + 512u + 10u] ^= DELTA_EXPECTED[1];
    img[201u * OG_PAGE + 512u + 11u] ^= DELTA_EXPECTED[2];

    /* Phase 1..3: remaining metadata/loader blocks, then block 0, then trigger block LAST */
    uint32_t rem_touched = 0;
    for (uint32_t b = 0; b < max_img_blk; b++) {
        if (written_blk[b] || is_bad_block(bad_blocks, b)) continue;
        for (uint32_t i = 0; i < pages_per_blk; i++) {
            if (!og_page_is_erased(img + (size_t)(b * pages_per_blk + i) * OG_PAGE)) {
                rem_touched++;
                break;
            }
        }
    }
    uint32_t rem_done = 0;

    for (int pass = 0; pass < 3; pass++) {
        for (uint32_t b = 0; b < max_img_blk; b++) {
            if (pass == 0 && (b == 0u || b == trig_blk)) continue;
            if (pass == 1 && b != 0u) continue;
            if (pass == 2 && b != trig_blk) continue;
            if (written_blk[b] || is_bad_block(bad_blocks, b)) continue;

            const uint8_t *blk = img + (size_t)b * pages_per_blk * OG_PAGE;
            int dirty = 0;
            for (uint32_t i = 0; i < pages_per_blk; i++) {
                if (!og_page_is_erased(blk + (size_t)i * OG_PAGE)) {
                    dirty = 1;
                    break;
                }
            }
            if (!dirty) {
                /* Skip erasing unused blocks during fast install; Clean Factory Format wipes all blocks. */
                continue;
            }

            char step[64];
            if (pass == 0)
                snprintf(step, sizeof(step), "Writing metadata blk %lu...", (unsigned long)b);
            else if (pass == 1)
                snprintf(step, sizeof(step), "Writing Superblock (block 0)...");
            else
                snprintf(step, sizeof(step), "Activating trigger page 201 (block %lu)...", (unsigned long)trig_blk);

            int pct = 78 + (int)((rem_done * 20u) / (rem_touched + 1u));
            emit_progress(cb, ctx, pct, step);

            int verify_crit = (b == 0u || b == ifc_blk || (num_ifc > 1u && b == ifc_blk2) ||
                               b == trig_blk || b == desc_blk ||
                               b == iop_blk || (b >= ldr_blk_lo && b <= ldr_blk_hi));
            r = erase_and_program_block_ex(port, b, pages_per_blk, blk, verify_crit, err_msg, err_len);
            if (r < 0) {
                free(img);
                return r;
            }
            rem_done++;
        }
    }

    free(img);
    emit_progress(cb, ctx, 100, "OpenGate installation complete!");
    return 0;
}

static uint32_t g_v_ifc_pg_num = 0xffffffffu;
static uint8_t  g_v_ifc_pg[OG_PAGE];
static uint32_t g_v_fat_pg_num = 0xffffffffu;
static uint8_t  g_v_fat_pg[OG_PAGE];

static void reset_fat_cache(void)
{
    g_v_ifc_pg_num = 0xffffffffu;
    g_v_fat_pg_num = 0xffffffffu;
}

static uint32_t read_fat_from_card(int port, const uint32_t ifc_list[32], uint32_t rel_c, int *err)
{
    uint32_t fat_idx = rel_c / 256u;
    uint32_t ifc_idx = fat_idx / 256u;
    if (ifc_idx >= 32u || ifc_list[ifc_idx] == 0xffffffffu) {
        *err = -1;
        return 0xffffffffu;
    }
    uint32_t ifc_page = ifc_list[ifc_idx] * 2u + ((fat_idx % 256u) / 128u);
    if (g_v_ifc_pg_num != ifc_page) {
        if (raw_read(port, ifc_page, 1u, g_v_ifc_pg) < 0) {
            *err = -2;
            return 0xffffffffu;
        }
        g_v_ifc_pg_num = ifc_page;
    }
    uint32_t fc = rd32(g_v_ifc_pg + (fat_idx % 128u) * 4u);
    if (fc == 0xffffffffu) {
        *err = -3;
        return 0xffffffffu;
    }
    uint32_t fat_page = fc * 2u + ((rel_c % 256u) / 128u);
    if (g_v_fat_pg_num != fat_page) {
        if (raw_read(port, fat_page, 1u, g_v_fat_pg) < 0) {
            *err = -4;
            return 0xffffffffu;
        }
        g_v_fat_pg_num = fat_page;
    }
    *err = 0;
    return rd32(g_v_fat_pg + (rel_c % 128u) * 4u);
}

int og_verify_card(int port, og_card_mode_t mode, og_verify_report_t *rep,
                   og_progress_cb cb, void *ctx)
{
    memset(rep, 0, sizeof(*rep));
    reset_fat_cache();
    emit_progress(cb, ctx, 5, "Probing card geometry...");

    int r = og_probe_card_wait(port, mode, &rep->info, 10, cb, ctx);
    if (r < 0) {
        snprintf(rep->summary, sizeof(rep->summary), "No compatible card detected (%d).", r);
        return r;
    }

    uint8_t sb[OG_PAGE];
    int32_t bbl[32];
    if (read_superblock_meta(port, sb, &rep->info, bbl) < 0 || !rep->info.fs_valid) {
        snprintf(rep->summary, sizeof(rep->summary), "Card is unformatted or missing PS2 superblock.");
        return 0;
    }

    /* Check Superblock ECC */
    uint8_t calc_ecc[16];
    og_ecc_page(sb, calc_ecc);
    rep->sb_ecc_ok = (memcmp(calc_ecc, sb + 512, 12) == 0);

    uint32_t ifc_list[32];
    for (int i = 0; i < 32; i++)
        ifc_list[i] = rd32(sb + 80 + i * 4);
    rep->fat_found = (ifc_list[0] != 0xffffffffu);

    emit_progress(cb, ctx, 20, "Checking root directory & BOOT/BOOT.ELF...");

    /* Traverse root FAT chain to find BOOT and verify ECC/bad-block integrity along root_chain */
    uint32_t alloc_off = rep->info.alloc_offset;
    uint32_t c = rd32(sb + 60); /* rootdir_cluster */
    uint32_t boot_dir_clus = 0xffffffffu;
    uint32_t guard = 0;
    int root_ecc_ok = 1;
    while (c != 0xffffffffu && guard++ < 256u) {
        if (rep->info.block_size > 0 &&
            is_bad_block(bbl, ((alloc_off + c) * 2u) / rep->info.block_size)) {
            root_ecc_ok = 0;
            break;
        }
        uint8_t clus_pgs[2 * OG_PAGE];
        if (raw_read(port, (alloc_off + c) * 2u, 2u, clus_pgs) < 0) {
            root_ecc_ok = 0;
            break;
        }
        for (int sub = 0; sub < 2; sub++) {
            const uint8_t *e = clus_pgs + sub * OG_PAGE;
            uint8_t pe[16];
            og_ecc_page(e, pe);
            if (memcmp(pe, e + 512, 12) != 0)
                root_ecc_ok = 0;
            uint16_t m = rd16(e);
            if (m & DF_EXISTS) {
                if (strncmp((const char *)(e + 64), ".", 32) == 0)
                    rep->root_found = 1;
                if ((m & DF_DIR) && strncmp((const char *)(e + 64), "BOOT", 32) == 0) {
                    rep->boot_dir_found = 1;
                    boot_dir_clus = rd32(e + 16);
                }
            }
        }
        int ferr = 0;
        uint32_t nxt = read_fat_from_card(port, ifc_list, c, &ferr);
        if (ferr != 0 || nxt == 0xffffffffu || !(nxt & 0x80000000u)) break;
        c = nxt & 0x7fffffffu;
    }
    if (!root_ecc_ok)
        rep->root_found = 0;

    uint32_t elf_clus = 0xffffffffu;
    if (rep->boot_dir_found && boot_dir_clus != 0xffffffffu) {
        c = boot_dir_clus;
        guard = 0;
        while (c != 0xffffffffu && guard++ < 32u) {
            uint8_t clus_pgs[2 * OG_PAGE];
            if (raw_read(port, (alloc_off + c) * 2u, 2u, clus_pgs) < 0) break;
            for (int sub = 0; sub < 2; sub++) {
                const uint8_t *e = clus_pgs + sub * OG_PAGE;
                uint16_t m = rd16(e);
                if ((m & DF_EXISTS) && !(m & DF_DIR) &&
                    strncmp((const char *)(e + 64), "BOOT.ELF", 32) == 0) {
                    rep->boot_elf_found = 1;
                    rep->boot_elf_size = rd32(e + 4);
                    elf_clus = rd32(e + 16);
                    break;
                }
            }
            if (rep->boot_elf_found) break;
            int ferr = 0;
            uint32_t nxt = read_fat_from_card(port, ifc_list, c, &ferr);
            if (ferr != 0 || nxt == 0xffffffffu || !(nxt & 0x80000000u)) break;
            c = nxt & 0x7fffffffu;
        }
    }

    if (rep->boot_elf_found && elf_clus != 0xffffffffu && rep->boot_elf_size > 0 &&
        rep->boot_elf_size <= 4u * 1024u * 1024u) {
        emit_progress(cb, ctx, 45, "Verifying BOOT/BOOT.ELF CRC32...");
        uint32_t rem = rep->boot_elf_size;
        uint32_t crc = 0u;
        uint32_t cur = elf_clus;
        uint32_t need_clus = (rep->boot_elf_size + 1023u) / 1024u;
        guard = 0;
        while (rem > 0 && cur != 0xffffffffu && guard++ < need_clus + 4u) {
            uint8_t clus_pgs[2 * OG_PAGE];
            if (raw_read(port, (alloc_off + cur) * 2u, 2u, clus_pgs) < 0) break;
            for (int sub = 0; sub < 2 && rem > 0; sub++) {
                uint32_t take = (rem > 512u) ? 512u : rem;
                crc = (uint32_t)crc32(crc, clus_pgs + sub * OG_PAGE, take);
                rem -= take;
            }
            if (rem == 0) break;
            int ferr = 0;
            uint32_t nxt = read_fat_from_card(port, ifc_list, cur, &ferr);
            if (ferr != 0 || nxt == 0xffffffffu || !(nxt & 0x80000000u)) break;
            cur = nxt & 0x7fffffffu;
        }
        if (rem == 0 && rep->boot_elf_size == OG_WLE_RAW_LEN && crc == OG_WLE_CRC32)
            rep->boot_elf_crc_ok = 1;
    }

    /* Check OpenGate installation regions on all supported sizes (8 / 16 / 32 / 64 MB) */
    if (rep->info.total_pages >= 16384u) {
        emit_progress(cb, ctx, 70, "Verifying OPENGATE, triggers & loader...");
        uint8_t pg[OG_PAGE];
        if (raw_read(port, 254u, 1u, pg) == 0)
            rep->desc_ok = (crc32(0u, pg, 512u) == OG_DESC_CRC32);

        uint8_t iop[2 * OG_PAGE];
        if (raw_read(port, 10310u, 2u, iop) == 0) {
            uint32_t c0 = crc32(0u, iop, 512u);
            uint32_t c1 = crc32(c0, iop + OG_PAGE, 512u);
            rep->iop_ok = (c1 == OG_IOP_CRC32);
        }

        if (raw_read(port, 201u, 1u, pg) == 0) {
            uint8_t exp[16];
            og_ecc_page(pg, exp);
            uint8_t d0 = pg[512 + 9] ^ exp[9];
            uint8_t d1 = pg[512 + 10] ^ exp[10];
            uint8_t d2 = pg[512 + 11] ^ exp[11];
            rep->trigger_delta_ok = (d0 == DELTA_EXPECTED[0] &&
                                     d1 == DELTA_EXPECTED[1] &&
                                     d2 == DELTA_EXPECTED[2]);
            rep->trigger_ecc_clean = (d0 == 0 && d1 == 0 && d2 == 0);
        }

        uint32_t lcrc = 0u;
        int lfail = 0;
        for (uint32_t off = 0; off < 291u; off += OG_PAGES) {
            uint32_t batch = (291u - off > OG_PAGES) ? OG_PAGES : (291u - off);
            uint8_t buf[OG_PAGES * OG_PAGE];
            if (raw_read(port, 15000u + off, batch, buf) < 0) {
                lfail = 1;
                break;
            }
            for (uint32_t i = 0; i < batch; i++)
                lcrc = (uint32_t)crc32(lcrc, buf + i * OG_PAGE, 512u);
        }
        if (!lfail && lcrc == OG_LOADER_CRC32)
            rep->loader_ok = 1;
    }

    rep->overall_ok = rep->info.fs_valid && rep->sb_ecc_ok && rep->fat_found &&
                      rep->root_found && rep->boot_dir_found && rep->boot_elf_found &&
                      rep->desc_ok && rep->iop_ok && rep->loader_ok && rep->trigger_delta_ok;

    if (rep->overall_ok && rep->boot_elf_crc_ok)
        snprintf(rep->summary, sizeof(rep->summary), "All OpenGate checks passed (BOOT.ELF = wLE R3Z).");
    else if (rep->overall_ok)
        snprintf(rep->summary, sizeof(rep->summary), "OpenGate OK (custom BOOT.ELF present).");
    else if (!rep->desc_ok && !rep->iop_ok && !rep->loader_ok && !rep->trigger_delta_ok)
        snprintf(rep->summary, sizeof(rep->summary), "Clean PS2 Memory Card (OpenGate not installed).");
    else
        snprintf(rep->summary, sizeof(rep->summary), "OpenGate check incomplete or damaged.");

    emit_progress(cb, ctx, 100, "Verification complete.");
    return 0;
}
