IOP_BIN = opengateraw.irx
IOP_OBJS = exports.o main.o mcdev.o mciomanx_backing.o mcsio2.o ps2mc_fio.o ps1mc_fio.o opengate_raw.o imports.o
IOP_SRC_DIR = src/
IOP_INCS = -Isrc -I../../ps2sdk_source/iop/memorycard/mcman/include
IOP_CFLAGS = -DBUILDING_XMCMAN
IOP_WARNFLAGS = -Wall -Wextra

all: $(IOP_BIN)

clean:
	rm -f $(IOP_BIN) obj/*.o

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
