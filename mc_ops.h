#ifndef MC_OPS_H
#define MC_OPS_H

#include <stdint.h>

typedef enum {
    OG_MODE_STANDARD = 0,
    OG_MODE_3RD_PARTY = 1
} og_card_mode_t;

typedef struct {
    int present;
    int auth_ok;
    int status;
    uint32_t port;
    uint32_t page_size;
    uint32_t block_size;
    uint32_t total_pages;
    uint32_t total_blocks;
    uint32_t size_mb;
    uint32_t flags;
    int fs_valid;
    char fs_version[16];
    uint32_t alloc_offset;
    uint32_t alloc_end;
    int bad_blocks;
    int opengate_present;
} og_card_info_t;

typedef struct {
    og_card_info_t info;
    int sb_ecc_ok;
    int fat_found;
    int root_found;
    int boot_dir_found;
    int boot_elf_found;
    uint32_t boot_elf_size;
    int boot_elf_crc_ok;
    int desc_ok;
    int iop_ok;
    int loader_ok;
    int trigger_delta_ok;
    int trigger_ecc_clean;
    int overall_ok;
    char summary[96];
} og_verify_report_t;

typedef struct {
    int ok;
    int rpc_err;
    uint8_t written_delta[3];
    uint8_t readback_delta[3];
    char message[96];
} og_ecc_probe_result_t;

typedef void (*og_progress_cb)(int pct, const char *step, void *ctx);

int og_rpc_init(void);
int og_probe_card(int port, og_card_mode_t mode, og_card_info_t *out);
int og_ecc_write_probe(int port, og_card_mode_t mode, og_ecc_probe_result_t *out,
                       og_progress_cb cb, void *ctx);
int og_format_factory(int port, og_card_mode_t mode, char *err_msg, int err_len,
                      og_progress_cb cb, void *ctx);
int og_install_opengate(int port, og_card_mode_t mode, char *err_msg, int err_len,
                        og_progress_cb cb, void *ctx);
int og_verify_card(int port, og_card_mode_t mode, og_verify_report_t *rep,
                   og_progress_cb cb, void *ctx);

#endif
