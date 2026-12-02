#include <kernel.h>
#include <libpad.h>
#include <string.h>
#include "pad.h"

static unsigned char padArea[2][256] __attribute__((aligned(64)));
static unsigned int old_pad[2] = {0, 0};

void PadInitPads(void)
{
    padInit(0);
    padPortOpen(0, 0, padArea[0]);
    padPortOpen(1, 0, padArea[1]);
    old_pad[0] = 0;
    old_pad[1] = 0;
}

void PadDeinitPads(void)
{
    padPortClose(0, 0);
    padPortClose(1, 0);
    padEnd();
}

int ReadPadStatus_raw(int port, int slot)
{
    struct padButtonStatus buttons;
    if (padRead(port, slot, &buttons) != 0)
        return (int)(0xffffu ^ (unsigned int)buttons.btns);
    return 0;
}

int ReadCombinedPadStatus_raw(void)
{
    return ReadPadStatus_raw(0, 0) | ReadPadStatus_raw(1, 0);
}

int ReadPadStatus(int port, int slot)
{
    struct padButtonStatus buttons;
    u32 new_pad = 0;
    if (padRead(port, slot, &buttons) != 0) {
        u32 paddata = 0xffffu ^ (u32)buttons.btns;
        new_pad = paddata & ~old_pad[port];
        old_pad[port] = paddata;
    }
    return (int)new_pad;
}

int ReadCombinedPadStatus(void)
{
    return ReadPadStatus(0, 0) | ReadPadStatus(1, 0);
}
