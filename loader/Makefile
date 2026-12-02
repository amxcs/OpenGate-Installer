EE_BIN = mc0_loader.elf
EE_OBJS = mc0_loader.o copy_stub.o
EE_LIBS = -lpatches -lmc
EE_CFLAGS = -DNEWLIB_PORT_AWARE
EE_OPTFLAGS = -Os
EE_WARNFLAGS = -Wall -Wextra -Werror
EE_LDFLAGS = -Wl,-Ttext,0x00100000 -Wl,--defsym,_heap_size=0x100000
EE_LDFLAGS += -Wl,--defsym,_stack=0x01ef0000 -Wl,--defsym,_stack_size=0x10000
all: $(EE_BIN)
mc0_loader.o: elf_plan.h boot_handoff.h mcman_signature.h resident_hook_bin.h
resident_hook_bin.h: resident_hook.bin embed_resident_hook.py
	python3 embed_resident_hook.py
resident_hook.bin: resident_hook.elf
	mips64r5900el-ps2-elf-objcopy -O binary resident_hook.elf resident_hook.bin
resident_hook.elf: resident_hook.o hook.ld
	mips64r5900el-ps2-elf-gcc -nostdlib -Wl,-T,hook.ld -o resident_hook.elf resident_hook.o
resident_hook.o: resident_hook.c
	mips64r5900el-ps2-elf-gcc -G0 -Os -Wall -Wextra -Werror -c resident_hook.c -o resident_hook.o
include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
