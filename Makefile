EE_BIN = OPENGATE_INSTALLER.ELF

EE_OBJS = \
	main.o \
	ui.o \
	mc_ops.o \
	ecc.o \
	pad.o \
	og_assets_data.o \
	sio2man_irx.o \
	opengateraw_irx.o \
	padman_irx.o

EE_INCS = -I$(PS2SDK)/ports/include -I$(PS2SDK)/ports/include/freetype2 -I$(GSKIT)/include
EE_CFLAGS = -O2 -Wall -Wextra -Werror
EE_LDFLAGS = -L$(PS2SDK)/ports/lib -L$(GSKIT)/lib
EE_LIBS = -lpad -lpatches -lfreetype -lpng -lz -lgskit -ldmakit -lm

all: $(EE_BIN)

mc_ops.o ui.o og_assets_data.o: og_assets.h
mc_ops.o ui.o: mc_ops.h

iop/opengateraw.irx:
	$(MAKE) -C iop all

sio2man_irx.c: $(PS2SDK)/iop/irx/sio2man.irx
	$(PS2SDK)/bin/bin2c $< $@ sio2man_irx

opengateraw_irx.c: iop/opengateraw.irx
	$(PS2SDK)/bin/bin2c $< $@ opengateraw_irx

padman_irx.c: $(PS2SDK)/iop/irx/padman.irx
	$(PS2SDK)/bin/bin2c $< $@ padman_irx

clean:
	rm -f $(EE_BIN) $(EE_OBJS) sio2man_irx.c opengateraw_irx.c padman_irx.c
	$(MAKE) -C iop clean

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
