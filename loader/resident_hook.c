#include <stdint.h>

#define HOOK_BASE 0x80025000u
#define HOOK_MAGIC 0x534f4e59u /* "SONY" */
#define GUARD_MAGIC 0x47423231u /* "GB21" */

/* A dedicated packet avoids DMAing neighboring hook state.  It owns a whole
 * 64-byte cache line and is only written through KSEG1, so no dirty cached
 * copy can be written back over it.  Before each transfer the current IOP
 * words 0x100/0x108/0x10c are copied in, so only 0x104 changes on the IOP. */
static uint32_t guard_packet[16] __attribute__((aligned(64))) = {
    0, GUARD_MAGIC, 0, 0
};

/* Upper bound for waiting on the guard DMA inside the syscall hook. */
#define GUARD_DMA_SPIN_LIMIT 0x100000u

typedef struct {
    void *src;
    void *dest;
    int size;
    int attr;
} dma_transfer_t;

typedef struct {
    uint32_t magic;
    uint32_t dma_patches;
    uint32_t rom_patches;
    uint32_t dma_calls;
    uint32_t in_hook;
    void *orig_SetDma;
    uint32_t last_iop_alive;
    uint32_t iop_resets;
    uint32_t need_scan;
    uint32_t scan_count;
    void *orig_DmaStat;
    uint32_t guard_magic;
    dma_transfer_t guard_dma;
} hook_data_t;

_Static_assert(sizeof(hook_data_t) == 64, "resident data must fit its reserved header");

/* SIF SMFLAG (SREG4): bit 18 is 1 when IOP has booted and is alive (KSEG1 peripheral address) */
static inline int get_iop_alive(void) {
    uint32_t val = *(volatile uint32_t *)0xb000f230;
    return (int)((val >> 18) & 1);
}

static inline void sync_dcache(void *start, void *end) {
    uint32_t s = (uint32_t)start & ~0x3f;
    uint32_t e = ((uint32_t)end + 0x3f) & ~0x3f;
    for (uint32_t p = s; p < e; p += 64) {
        asm volatile("cache 0x14, 0(%0)" : : "r"(p));
    }
    asm volatile("sync.p; sync.l");
}

/* Check a single range of IOP RAM over SBUS for MCMAN / XMCMAN / VMCMAN McCorrectData */
static int scan_range(hook_data_t *data, uint32_t start_addr, uint32_t end_addr) {
    volatile uint32_t *p = (volatile uint32_t *)start_addr;
    volatile uint32_t *end = (volatile uint32_t *)end_addr;
    int found = 0;

    while (p + 16 <= end) {
        if (p[0] == 0x27bdffd8) {
            /* 1. rom0:MCMAN (uLE / older homebrew): sw s0, 32(sp); move s0, a1; sw ra, 36(sp) */
            if (p[1] == 0xafb00020 && p[2] == 0x00a08021 && p[3] == 0xafbf0024) {
                p[0] = 0x03e00008; /* jr $ra */
                p[1] = 0x24020000; /* li $v0, 0 */
                data->rom_patches++;
                found = 1;
            }
            /* 2. rom0:XMCMAN (BIOS OSDSYS / newer homebrew): sw s1, 28(sp); ... addu t2, a1, v1 */
            else if (p[1] == 0xafb1001c && p[12] == 0x00a33826 && p[13] == 0x00822026 &&
                     p[14] == 0x92030000 && p[15] == 0x93a20010) {
                p[0] = 0x03e00008; /* jr $ra */
                p[1] = 0x24020000; /* li $v0, 0 */
                data->rom_patches++;
                found = 1;
            }
            /* 3. Embedded VMCMAN / MCMAN: move t3, a1; sw ra, 36(sp) */
            else if (p[1] == 0x00a05825 && p[2] == 0xafbf0024) {
                p[0] = 0x03e00008; /* jr $ra */
                p[1] = 0x24020000; /* li $v0, 0 */
                data->rom_patches++;
                found = 1;
            }
        }
        else if (p[0] == 0x03e00008 && p[1] == 0x24020000) {
            /* Already patched here */
            if ((p[1] == 0xafb00020 && p[2] == 0x00a08021 && p[3] == 0xafbf0024) ||
                (p[12] == 0x00a33826 && p[13] == 0x00822026) ||
                (p[1] == 0x00a05825 && p[2] == 0xafbf0024)) {
                found = 1;
            }
        }
        p++;
    }
    asm volatile("sync.p; sync.l");
    return found;
}

/* SifIopReset submits SIF_CMD_RESET_CMD (0x80000003) through syscall 0x77.
 * Restore the loader's GB21 one-shot guard once the IOP is back.  The guard
 * transfer must complete before the caller's next SIF transfer can reach the
 * IOP, because that transfer may be the card operation that invokes Gate B. */
static int contains_iop_reset_command(dma_transfer_t *sft, int count) {
    for (int i = 0; i < count; i++) {
        uint32_t src = (uint32_t)sft[i].src & 0x1fffffffu;
        uint32_t dest = (uint32_t)sft[i].dest & 0x1fffffffu;
        uint32_t size = (uint32_t)sft[i].size;
        /* OSDSYS SifIopReset targets SIF_REG_SUBADDR (e.g. 0x00019800 in IOP RAM). */
        if (src >= 0x02000000u || dest >= 0x00200000u || size < 16u || size > 128u) continue;
        volatile const uint32_t *packet = (volatile const uint32_t *)(0xa0000000u | src);
        uint32_t packet_size = packet[0] & 0xffu;
        if (packet[2] == 0x80000003u && packet_size >= 16u && packet_size <= 128u)
            return 1;
    }
    return 0;
}

/* Scan IOP RAM: heap range where rom0:MCMAN/XMCMAN loads + high ROM range */
static void scan_iop_mcman(hook_data_t *data) {
    data->scan_count++;
    /* 1. IOP heap (0x00050000..0x00088000: 224 KB) */
    scan_range(data, 0xbc050000, 0xbc088000);
    /* 2. IOP high ROM range (0x001e0000..0x001f8000: 96 KB) */
    scan_range(data, 0xbc1e0000, 0xbc1f8000);
}

/* Sniff EE DMA transfer buffers */
static void inspect_dma(hook_data_t *data, dma_transfer_t *sft, int count) {
    for (int i = 0; i < count; i++) {
        uint32_t size = (uint32_t)sft[i].size;
        uint32_t phys_src = ((uint32_t)sft[i].src) & 0x1fffffff;

        if (phys_src < 0x00080000 || phys_src >= 0x02000000) continue;

        /* A. Sniff for embedded IRX modules (vmcman.irx) and patch in EE RAM directly */
        if (size >= 512) {
            volatile uint32_t *w = (volatile uint32_t *)(0xa0000000u | phys_src);
            uint32_t words = size / 4;
            for (uint32_t k = 0; k + 4 <= words; k++) {
                if (w[k] == 0x27bdffd8 && w[k+1] == 0x00a05825 && w[k+2] == 0xafbf0024) {
                    w[k] = 0x03e00008;   /* jr $ra */
                    w[k+1] = 0x24020000; /* li $v0, 0 */
                    sync_dcache((void *)(0x80000000u | (phys_src + k * 4)),
                                (void *)(0x80000000u | (phys_src + (k + 3) * 4)));
                    data->dma_patches++;
                }
            }
        }

        /* B. Sniff for module load requests or mc commands: "mcman", "MCMAN", "mc0:", "mc1:" */
        if (size >= 8 && data->need_scan < 3) {
            volatile const uint8_t *b = (volatile const uint8_t *)(0xa0000000u | phys_src);
            uint32_t check_len = (size > 512) ? 512 : size;
            for (uint32_t j = 0; j + 4 <= check_len; j++) {
                if ((b[j] == 'm' || b[j] == 'M') &&
                    (b[j+1] == 'c' || b[j+1] == 'C') &&
                    (((b[j+2] == 'm' || b[j+2] == 'M') && (b[j+3] == 'a' || b[j+3] == 'A')) ||
                     (b[j+2] == '0' || b[j+2] == '1'))) {
                    data->need_scan = 3; /* Trigger 3 subsequent scan attempts to ensure patch */
                    break;
                }
            }
        }
    }
}

void resident_entry(void *orig_dma) __attribute__((section(".text.entry")));
int resident_SetDma(dma_transfer_t *sft, int size) __attribute__((section(".text.setdma")));

void resident_entry(void *orig_dma) {
    hook_data_t *data = (hook_data_t *)HOOK_BASE;
    data->magic = HOOK_MAGIC;
    data->dma_patches = 0;
    data->rom_patches = 0;
    data->dma_calls = 0;
    data->in_hook = 0;
    data->orig_SetDma = orig_dma;
    data->last_iop_alive = 1;
    data->iop_resets = 0;
    data->need_scan = 0;
    data->scan_count = 0;
}

int resident_SetDma(dma_transfer_t *sft, int size) {
    hook_data_t *data = (hook_data_t *)HOOK_BASE;

    if (data->in_hook) {
        return ((int (*)(dma_transfer_t *, int))data->orig_SetDma)(sft, size);
    }
    data->in_hook = 1;
    data->dma_calls++;
    int reset_command = 0;

    /* 1. Inspect outgoing DMA buffer from EE RAM */
    if (sft && size > 0) {
        reset_command = contains_iop_reset_command(sft, size);
        inspect_dma(data, sft, size);
        if (reset_command) data->last_iop_alive = 2; /* reset pending */
    }

    /* 2. Check for IOP reboot */
    int alive = get_iop_alive();
    if (!alive) {
        if (data->last_iop_alive != 2) data->last_iop_alive = 0;
    } else if (!reset_command && (data->last_iop_alive == 0 || data->last_iop_alive == 2)) {
        /* IOP reboot complete! */
        data->last_iop_alive = 1;
        data->iop_resets++;
        data->need_scan = 2; /* Schedule scan on upcoming DMA calls */

        volatile uint32_t *pkt = (volatile uint32_t *)(0xa0000000u |
            ((uint32_t)guard_packet & 0x1fffffffu));
        volatile const uint32_t *iop_guard = (volatile const uint32_t *)0xbc000100u;
        pkt[0] = iop_guard[0];
        pkt[1] = data->guard_magic;
        pkt[2] = iop_guard[2];
        pkt[3] = iop_guard[3];
        asm volatile("sync.l");

        data->guard_dma.src = (void *)pkt;
        data->guard_dma.dest = (void *)0x00000100u;
        data->guard_dma.size = 16;
        data->guard_dma.attr = 0;

        int id = ((int (*)(dma_transfer_t *, int))data->orig_SetDma)(&data->guard_dma, 1);
        if (id > 0 && data->orig_DmaStat) {
            int (*dma_stat)(int) = (int (*)(int))data->orig_DmaStat;
            for (uint32_t spin = 0; spin < GUARD_DMA_SPIN_LIMIT && dma_stat(id) >= 0; spin++) { }
            asm volatile("sync.p; sync.l");
            if (*(volatile uint32_t *)0xbc000104u != data->guard_magic) {
                /* Fallback: direct write over SBUS to guarantee marker is present */
                *(volatile uint32_t *)0xbc000104u = data->guard_magic;
                asm volatile("sync.p; sync.l");
            }
            if (*(volatile uint32_t *)0xbc000104u != data->guard_magic)
                data->last_iop_alive = 0;
        } else {
            /* Try direct write over SBUS */
            *(volatile uint32_t *)0xbc000104u = data->guard_magic;
            asm volatile("sync.p; sync.l");
            if (*(volatile uint32_t *)0xbc000104u != data->guard_magic)
                data->last_iop_alive = 0;
        }
    }

    /* 3. Execute targeted scan when needed */
    if (data->need_scan > 0) {
        data->need_scan--;
        scan_iop_mcman(data);
    }

    int ret = ((int (*)(dma_transfer_t *, int))data->orig_SetDma)(sft, size);
    data->in_hook = 0;
    return ret;
}
