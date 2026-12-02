#include <iopcontrol.h>
#include <iopheap.h>
#include <kernel.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <stdio.h>
#include <tamtypes.h>

#include "mc_ops.h"
#include "pad.h"
#include "ui.h"

extern unsigned char sio2man_irx[];
extern unsigned int size_sio2man_irx;

extern unsigned char opengateraw_irx[];
extern unsigned int size_opengateraw_irx;

extern unsigned char padman_irx[];
extern unsigned int size_padman_irx;

static int load_irx(void *data, unsigned int size)
{
    int ret = 0;
    int id = SifExecModuleBuffer(data, size, 0, NULL, &ret);
    if (id < 0 || ret != 0)
        return -1;
    return 0;
}

int main(void)
{
    SifInitRpc(0);
    while (!SifIopReset("", 0)) {}
    while (!SifIopSync()) {}

    SifInitRpc(0);
    SifInitIopHeap();
    SifLoadFileInit();
    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();

    if (load_irx(sio2man_irx, size_sio2man_irx) < 0)
        goto halt;
    if (load_irx(opengateraw_irx, size_opengateraw_irx) < 0)
        goto halt;
    if (load_irx(padman_irx, size_padman_irx) < 0)
        goto halt;

    if (og_rpc_init() < 0)
        goto halt;

    PadInitPads();

    if (ui_init() == 0) {
        ui_run();
        ui_shutdown();
    }

    PadDeinitPads();
    SifLoadFileExit();
    SifExitIopHeap();
    SifExitRpc();

    /* Exit cleanly to OSDSYS when user presses Circle on main menu */
    LoadExecPS2("rom0:OSDSYS", 0, NULL);

halt:
    for (;;)
        SleepThread();
    return 0;
}
