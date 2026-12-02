#include <mcman.h>
#include "mcman-internal.h"
#include <sifrpc.h>
#include "../../raw_protocol.h"

extern int opengate_raw_prepare(int port, int allow_no_auth, int *auth_ok);
extern int opengate_install_erase(int port, unsigned block);
extern int opengate_install_program(int port, unsigned page, void *data, void *ecc);

static int ready_port = -1;
static int armed = 0;
static int armed_port = -1;
static int active_block = -1;
static int active_port = -1;
static int last_auth_ok = 0;

static SifRpcDataQueue_t queue;
static SifRpcServerData_t server;
static og_reply reply __attribute__((aligned(64)));
static og_request incoming __attribute__((aligned(64)));
static unsigned char scratch[528];

static void *handle(int op, void *arg, int size)
{
    og_request req;
    int r;

    memset(&reply, 0, sizeof(reply));
    reply.status = -1001;
    if (size != (int)sizeof(req))
        return &reply;
    memcpy(&req, arg, sizeof(req));
    if (req.magic != OG_MAGIC || req.port > 1u || op < 1 || op > 5)
        return &reply;

    int port = (int)req.port;
    MCDevInfo *mcdi = &mcman_devinfos[port][0];

    if (op == OG_OP_PROBE) {
        ready_port = -1;
        armed = 0;
        armed_port = -1;
        active_block = -1;
        active_port = -1;
        last_auth_ok = 0;

        int allow_no_auth = (req.flags & OG_PROBE_ALLOW_NO_AUTH) ? 1 : 0;
        r = opengate_raw_prepare(port, allow_no_auth, &last_auth_ok);
        if (r < 0) {
            reply.status = r;
            return &reply;
        }
        r = mcman_setdevspec(port, 0);
        if (r != sceMcResSucceed) {
            reply.status = r;
            return &reply;
        }
        ready_port = port;
    }

    if (ready_port != port)
        return &reply;

    s16 page_size = 0;
    u16 block_size = 0;
    int total_pages = 0;
    u8 flags = 0;
    r = McGetCardSpec(port, 0, &page_size, &block_size, &total_pages, &flags);
    if (r < 0) {
        reply.status = r;
        return &reply;
    }

    reply.page_size   = (uint32_t)(uint16_t)page_size;
    reply.block_size  = (uint32_t)block_size;
    reply.total_pages = (uint32_t)total_pages;
    reply.flags       = (uint32_t)flags;
    reply.reserved[2] = (uint32_t)last_auth_ok;

    if (page_size != 512 || block_size < 16 || total_pages < 16384) {
        reply.status = -1002;
        return &reply;
    }

    mcdi->pagesize = page_size;
    mcdi->blocksize = block_size;
    mcdi->cardflags = flags;
    mcdi->clusters_per_block = (int)block_size / 2;
    mcdi->clusters_per_card = (total_pages / (int)block_size) * ((int)block_size / 2);

    uint32_t u_total_pages = (uint32_t)total_pages;
    uint32_t total_blocks = u_total_pages / (uint32_t)block_size;

    reply.status = 0;

    if (op == OG_OP_READ) {
        if (req.count == 0 || req.count > OG_PAGES ||
            req.first >= u_total_pages || req.count > u_total_pages - req.first) {
            reply.status = -1003;
            return &reply;
        }
        reply.first = req.first;
        for (unsigned i = 0; i < req.count; i++) {
            unsigned char *p = reply.data + i * 528u;
            r = mcman_readpage(port, 0, (int)(req.first + i), p, p + 512);
            if (r < 0) {
                reply.status = r;
                break;
            }
            reply.count++;
        }
    } else if (op == OG_OP_ARM) {
        if (req.first != OG_ARM_KEY) {
            reply.status = -2001;
        } else {
            armed = 1;
            armed_port = port;
            active_block = -1;
            active_port = -1;
        }
    } else if (op == OG_OP_ERASE) {
        uint32_t block = req.first;
        if (!armed || armed_port != port || total_blocks < 4u ||
            block >= total_blocks - 2u || req.count != (uint32_t)block_size) {
            reply.status = -2002;
        } else {
            r = opengate_install_erase(port, block);
            if (r < 0) {
                reply.status = r;
            } else {
                active_block = (int)block;
                active_port = port;
            }
        }
    } else if (op == OG_OP_PROGRAM) {
        uint32_t page = req.first;
        if (!armed || armed_port != port || active_port != port ||
            active_block < 0 || page / (uint32_t)block_size != (uint32_t)active_block ||
            req.count != 1u) {
            reply.status = -2003;
        } else {
            memcpy(scratch, req.data, 528);
            r = opengate_install_program(port, page, scratch, scratch + 512);
            if (r < 0)
                reply.status = r;
        }
    }

    reply.reserved[0] = (uint32_t)armed;
    reply.reserved[1] = (uint32_t)active_block;
    return &reply;
}

static void thread(void *arg)
{
    (void)arg;
    SifInitRpc(0);
    SifSetRpcQueue(&queue, GetThreadId());
    SifRegisterRpc(&server, OG_RPC, handle, &incoming, 0, 0, &queue);
    SifRpcLoop(&queue);
}

int opengate_raw_start(void)
{
    iop_thread_t t;
    memset(&t, 0, sizeof(t));
    t.attr = TH_C;
    t.thread = thread;
    t.priority = 45;
    t.stacksize = 0x1000;
    int id = CreateThread(&t);
    if (id < 0)
        return id;
    return StartThread(id, 0);
}
