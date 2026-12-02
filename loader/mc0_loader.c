#include <kernel.h>
#include <iopcontrol.h>
#include <libmc.h>
#include <io_common.h>
#include <loadfile.h>
#include <sifcmd.h>
#include <sifrpc.h>
#include <sifdma.h>
#include <sbv_patches.h>
#include <smod.h>
#include <stdint.h>
#include <string.h>

#include "elf_plan.h"
#include "boot_handoff.h"
#include "mcman_signature.h"
#include "resident_hook_bin.h"
#define BOOT_PATH_MC0 "mc0:/BOOT/BOOT.ELF"
#define BOOT_PATH_MC1 "mc1:/BOOT/BOOT.ELF"
#define MC_PATH "/BOOT/BOOT.ELF"
#define CHUNK (16u * 1024u)
#define RESIDENT_BASE 0x80025000u
#define RESIDENT_CODE (RESIDENT_BASE + 0x40u)
#define RESIDENT_SETDMA (RESIDENT_BASE + 0x80u)
extern unsigned char gb_copy_start[], gb_copy_end[];
static unsigned char header[64] __attribute__((aligned(64)));
static unsigned char phdr[GB_MAX_PH*32] __attribute__((aligned(64)));
static gb_plan plan;
static uint32_t copy_entry, copy_plan;
static void __attribute__((noreturn, noinline)) handoff_exec(void) {
    FlushCache(0); FlushCache(2);
    ((void (*)(void *))copy_entry)((void *)copy_plan);
    for (;;) __asm__ volatile("nop");
}

#define GB_BG (*(volatile uint64_t *)0x120000e0)
static void __attribute__((noinline, cold)) gb_hold(unsigned units)
{
    for (volatile unsigned d = 0; d < units * 10000000u; d++) { }
}
/* Red first, so a stop is never lost even if the blinker misbehaves. Then
 * blink the call site, pause, blink |code| (clamped), long pause, repeat.
 * Site numbers are assigned in textual order by the macro below. */
static void __attribute__((noreturn, cold)) stop_at(unsigned site, int code)
{
    unsigned c = (unsigned)(code < 0 ? -code : code);
    if (c > 15u) c = 15u;
    GB_BG = 0x0000ffu;
    gb_hold(4);
    for (;;) {
        for (unsigned i = 0; i < site; i++) {
            GB_BG = 0xffffffu; gb_hold(1);
            GB_BG = 0x000000u; gb_hold(1);
        }
        GB_BG = 0x0000ffu; gb_hold(3);
        for (unsigned i = 0; i < c; i++) {
            GB_BG = 0x00ff00u; gb_hold(1);
            GB_BG = 0x000000u; gb_hold(1);
        }
        GB_BG = 0x0000ffu; gb_hold(6);
    }
}
enum { GB_STOP_BASE = __COUNTER__ };
#define stop(stage, code) stop_at(__COUNTER__ - GB_STOP_BASE, (code))

static int sync_result(void) {
    int command, result;
    if(mcSync(MC_WAIT,&command,&result)!=1) stop("MC SYNC",-9999);
    return result;
}
static int queue_result(int result) {
    if(result<0) stop("MC QUEUE",result);
    return sync_result();
}
static int mc_read(int fd,void *buf,unsigned len) {
    return queue_result(mcRead(fd,buf,(int)len));
}
static int mc_seek(int fd,int pos,int whence) {
    return queue_result(mcSeek(fd,pos,whence));
}
static void load_rom(const char *name) {
    int result=SifLoadModule(name,0,0);
    if(result<0) stop(name,result);
}

static void read_exact(int fd, void *buf, unsigned len) {
    unsigned done=0;
    while (done<len) {
        unsigned want=len-done; if(want>CHUNK) want=CHUNK;
        int n=mc_read(fd,(unsigned char *)buf+done,want);
        if(n<=0 || (unsigned)n>want) stop("BOOT/BOOT.ELF READ",n);
        done+=(unsigned)n;
    }
}
static void seek_to(int fd, unsigned pos) {
    int r=mc_seek(fd,(int)pos,SEEK_SET);
    if(r!=(int)pos) stop("ELF SEEK",r);
}
#define SCAN_WORDS 1024
#define SCAN_BYTES (SCAN_WORDS * 4)
static uint32_t scan_chunk[SCAN_WORDS] __attribute__((aligned(64)));
static SifRpcReceiveData_t rd __attribute__((aligned(64)));
static SifDmaTransfer_t dmat __attribute__((aligned(64)));

/* KSEG0 access requires kernel mode. Preserve the prior COP0 status rather
 * than assuming ee_kmode_exit() is always the right mode to return to. */
static inline void restore_ee_mode(u32 status) {
    set_mips_cop_reg(0, COP0_REG_Status, status);
    EE_SYNCP();
}

static int resident_area_is_empty(void) {
    volatile const u32 *p = (volatile const u32 *)RESIDENT_BASE;
    for (unsigned i = 0; i < (0x40u + size_resident_hook + 3u) / 4u; i++) {
        if (p[i] != 0) return 0;
    }
    return 1;
}

/* BLINK3: scan all of IOP RAM, then keep only matches inside the text of a
 * module on the live IOP module list.
 * Hardware history (30.11.2026):
 *   BLINK  (0x1c0000..0x1f8000 only)  normal boot OK, via wLE->OSDMenu: 7/-1
 *   BLINK2 (all of IOP RAM)           normal boot: 7/-4 (two copies)
 * IOP reset does not clear RAM, so a stale XMCMAN image survives next to
 * the live one. The live one is the one MODLOAD lists.
 * Windows overlap by 128 bytes (32 words >= the 18-word pattern) and the
 * step keeps every read 16-byte aligned. A match seen twice in an overlap
 * has the same address and is counted once.
 *
 * Codes for site 7 (MCMAN PATCH), the stop() site numbers are unchanged:
 *   -1  no signature anywhere in IOP RAM, every read succeeded
 *   -3  no signature, and at least one IOP read failed
 *   -4  more than one signature inside listed modules
 *   -5  signature found, but none inside a listed module
 *   -6  the IOP module list could not be read (zero modules) */
#define IOP_SCAN_START 0x00000000u
#define IOP_SCAN_END   0x00200000u
#define IOP_SCAN_STEP  (SCAN_BYTES - 128u)
#define MAX_MATCHES 8u
#define MAX_MODULES 96u
static uint32_t patch_qword[4] __attribute__((aligned(64)));
static uint32_t match_at[MAX_MATCHES], match_tail[MAX_MATCHES][2];
static smod_mod_info_t mod_info __attribute__((aligned(64)));

static void patch_iop_mcman(void) {
    unsigned matches = 0, failed = 0;
    for (uint32_t iop_addr = IOP_SCAN_START;; iop_addr += IOP_SCAN_STEP) {
        if (iop_addr + SCAN_BYTES > IOP_SCAN_END) iop_addr = IOP_SCAN_END - SCAN_BYTES;
        SyncDCache((void *)scan_chunk, (void *)((uint8_t *)scan_chunk + SCAN_BYTES));
        if (sceSifGetOtherData(&rd, (void *)iop_addr, (void *)scan_chunk, SCAN_BYTES, 0) < 0) {
            failed++;
        } else {
            unsigned base = 0;
            while (base < SCAN_WORDS) {
                int e = mcman_patch_entry(scan_chunk + base, SCAN_WORDS - base);
                if (e < 0) break;
                unsigned w = base + (unsigned)e;
                uint32_t at = iop_addr + w * 4u;
                /* Addresses only grow, except for overlap repeats and the
                 * clamped last window, which never exceed the highest one. */
                if (matches == 0 || at > match_at[matches - 1]) {
                    if (matches < MAX_MATCHES) {
                        match_at[matches] = at;
                        match_tail[matches][0] = scan_chunk[w + 2];
                        match_tail[matches][1] = scan_chunk[w + 3];
                        matches++;
                    }
                }
                base = w + 1;
            }
        }
        if (iop_addr + SCAN_BYTES >= IOP_SCAN_END) break;
    }

    int code = failed ? -3 : -1;
    if (matches) {
        unsigned modules = 0, live = 0, pick = 0;
        int more = smod_get_next_mod(NULL, &mod_info);
        while (more && modules < MAX_MODULES) {
            modules++;
            uint32_t lo = mod_info.text_start, hi = lo + mod_info.text_size;
            for (unsigned i = 0; i < matches; i++) {
                /* the whole 18-word pattern must lie inside the text */
                if (match_at[i] >= lo && match_at[i] + 18u * 4u <= hi) { live++; pick = i; }
            }
            more = smod_get_next_mod(&mod_info, &mod_info);
        }
        code = modules == 0 ? -6 : (live > 1 ? -4 : -5);
        if (modules && live == 1) {
            patch_qword[0] = 0x03e00008; /* jr $ra */
            patch_qword[1] = 0x24020000; /* li $v0, 0 */
            patch_qword[2] = match_tail[pick][0]; /* SIF DMA moves whole qwords: */
            patch_qword[3] = match_tail[pick][1]; /* write the original words back */
            SyncDCache((void *)patch_qword, (void *)(patch_qword + 4));
            dmat.src = (void *)patch_qword;
            dmat.dest = (void *)match_at[pick];
            dmat.size = 16;
            dmat.attr = 0;
            int id = sceSifSetDma(&dmat, 1);
            if (id == 0) stop("MCMAN DMA", -1);
            while (sceSifDmaStat(id) >= 0) { }
            return;
        }
    }
    stop("MCMAN PATCH", code);
}

int main(void) {
    int fd,r; unsigned size,phnum,phoff,gp=0;
    SifInitRpc(0);
    while(!SifIopReset("",0)) { }
    while(!SifIopSync()) { }
    SifInitRpc(0); SifLoadFileInit();
    load_rom("rom0:XSIO2MAN"); load_rom("rom0:XMCMAN"); load_rom("rom0:XMCSERV");
    r=mcInit(MC_TYPE_XMC); if(r<0) stop("MC INIT",r);
    int type=-1,free=-1,format=-1,tries,port,boot_port=-1,last_err=-1;
    fd=-1;
    for(port=0;port<2 && fd<0;port++) {
        int found=0;
        for(tries=0;tries<4;tries++) {
            r=queue_result(mcGetInfo(port,0,&type,&free,&format));
            if(r==0 && type==MC_TYPE_PS2 && format==MC_FORMATTED) { found=1; break; }
            if(r!=-1 && r!=-2) break;
        }
        if(!found) { last_err=r; continue; }
        fd=queue_result(mcOpen(port,0,MC_PATH,0x0001));
        if(fd>=0) { boot_port=port; break; }
        last_err=fd;
    }
    if(fd<0) stop("BOOT/BOOT.ELF OPEN",last_err);
    r=mc_seek(fd,0,SEEK_END);
    if(r<52 || (unsigned)r>GB_MAX_FILE) stop("ELF SIZE",r);
    size=(unsigned)r; seek_to(fd,0); read_exact(fd,header,52);
    r=gb_header(header,size); if(r) stop("ELF HEADER",r);
    phnum=gb_u16(header+44); phoff=gb_u32(header+28);
    seek_to(fd,phoff); read_exact(fd,phdr,phnum*32);
    r=gb_make_plan(header,phdr,size,&plan); if(r) stop("ELF LAYOUT",r);
    seek_to(fd,0); read_exact(fd,(void *)plan.stage,size);
    r=queue_result(mcClose(fd)); if(r<0) stop("ELF CLOSE",r);
    unsigned char *data=(unsigned char *)plan.stage;
    if(memcmp(data,header,52) || memcmp(data+phoff,phdr,phnum*32)) stop("ELF CHANGED",-1);
    for(unsigned i=0;i<phnum;i++) {
        const unsigned char *p=phdr+i*32;
        if(gb_u32(p)==0x70000000u) {
            unsigned off=gb_u32(p+4);
            if(gb_u32(p+16)<24 || off>size || 24>size-off) stop("ELF REGINFO",-1);
            gp=gb_u32(data+off+20);
            if(gp && (gp<0x100000u || gp>=GB_RAM_END)) stop("ELF GP",-1);
        }
    }

    /* Patch embedded mcman / vmcman in BOOT.ELF stage memory:
     * Disable ECC check (mcman_correctdata returns 0) so wLE mc0:/ opens without hang */
    for (unsigned i = 0; i + 12 <= size; i += 4) {
        uint32_t *w = (uint32_t *)(data + i);
        if (w[0] == 0x27bdffd8 && w[1] == 0x00a05825 && w[2] == 0xafbf0024) {
            w[0] = 0x03e00008; /* jr $ra */
            w[1] = 0x24020000; /* li $v0, 0 */
        }
    }
    unsigned scratch=plan.scratch, argv=scratch+0xf80, path=scratch+0xf00;
    unsigned wrapper=scratch+0x600, blob_size=(unsigned)(gb_copy_end-gb_copy_start);
    if(blob_size>0x500) stop("COPY STUB SIZE",blob_size);
    copy_entry=scratch+0x100; copy_plan=scratch+0x800;
    memcpy((void *)copy_entry,gb_copy_start,blob_size);
    strcpy((char *)path, (boot_port == 1) ? BOOT_PATH_MC1 : BOOT_PATH_MC0);
    ((uint32_t *)argv)[0]=path; ((uint32_t *)argv)[1]=0;
    uint32_t *table=(uint32_t *)copy_plan;
    table[0]=plan.count; table[1]=wrapper; table[2]=gp; table[3]=argv;
    for(unsigned i=0;i<plan.count;i++) {
        table[4+i*4]=plan.stage+plan.seg[i].offset;
        table[5+i*4]=plan.seg[i].dest;
        table[6+i*4]=plan.seg[i].filesz;
        table[7+i*4]=plan.seg[i].memsz;
    }
    uint32_t *w=(uint32_t *)wrapper;
    gb_entry_stub(w,gp,argv,plan.entry);
    uint32_t *stub=(uint32_t *)scratch;
    gb_li32(stub,28,(uint32_t)&_gp); stub[2]=0x3c1d01ef;
    gb_li32(stub+3,8,(uint32_t)handoff_exec); stub[5]=0x01000008; stub[6]=0;
    patch_iop_mcman();

    /* FIX6 wrote and executed KSEG0 without entering kernel mode first.
     * That can fault before the SetDma hook is installed. Also avoid
     * overwriting an occupied BIOS area. */
    void *orig_dma = GetSyscallHandler(0x77);
    /* 0x76 = sceSifDmaStat.  (0x78 is sceSifSetDChain: returns no status,
     * so BLINK4 spun forever in the hook -> black screen.) */
    void *orig_stat = GetSyscallHandler(0x76);
    if (orig_dma) {
        u32 oldintr = DIntr();
        u32 oldstatus = ee_kmode_enter();
        int empty = resident_area_is_empty();
        if (empty) {
            memset((void *)RESIDENT_BASE, 0, 64);
            memcpy((void *)RESIDENT_CODE, resident_hook, size_resident_hook);
        }
        restore_ee_mode(oldstatus);
        if (oldintr) EIntr();

        if (empty) {
            FlushCache(0); FlushCache(2);
            oldintr = DIntr();
            oldstatus = ee_kmode_enter();
            ((void (*)(void *))RESIDENT_CODE)(orig_dma);
            /* Initialize the DMA status callback and marker.  The resident
             * hook owns a separate aligned 16-byte GB21 source packet. */
            volatile u32 *hook_data = (volatile u32 *)RESIDENT_BASE;
            hook_data[10] = (u32)orig_stat;
            hook_data[11] = 0x47423231u;
            restore_ee_mode(oldstatus);
            FlushCache(0);
            SetSyscall(0x77, (void *)RESIDENT_SETDMA);
            if (oldintr) EIntr();
        }
    }

    mcReset();
    SifLoadFileExit();
    SifExitRpc(); SifExitCmd(); FlushCache(0); FlushCache(2);
    r=ExecPS2((void *)scratch,0,0,0); stop("EXEC RETURN",r);
}
