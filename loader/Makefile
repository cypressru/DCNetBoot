# DCNetBoot bootloader.
#
# Links at POP_LOADER_BASE. The stock KOS ldscript declares
#   LOAD_OFFSET = DEFINED(LOAD_OFFSET) ? LOAD_OFFSET : 0x8c010000
# so --defsym relocates the image cleanly; -Ttext would fight the script.
VPATH = ../common:../third_party/monocypher

TARGET  = loader.elf
DCNETBOOT_SEMVER ?= 0.0.0-dev
OBJS    = main.o pop_http.o manifest.o pop_signed.o pop_pack.o pop_quiesce.o \
          pop_handoff.o pop_wire.o pop_trap.o pop_blake2s.o \
          monocypher.o monocypher-ed25519.o
KOS_ROMDISK_DIR = romdisk

CFLAGS  += -std=gnu23 -I../common -I. -I../third_party/monocypher \
           -DDCNETBOOT_SEMVER='"$(DCNETBOOT_SEMVER)"'
LDFLAGS += -Wl,--defsym=LOAD_OFFSET=0x8cec0000

# Compiled-in server address, used when the disc has no SERVER.TXT
# (always the case under dcload). Set from the top-level POP_SERVER.
ifdef POP_SERVER_IP
CFLAGS  += -DPOP_SERVER_IP=$(POP_SERVER_IP)
endif
ifdef POP_SERVER_PORT
CFLAGS  += -DPOP_SERVER_PORT=$(POP_SERVER_PORT)
endif

# KOS's Makefile.rules generates no header dependencies, so a changed
# header silently leaves stale objects linked in. Listed explicitly.
HEADERS = ../common/pop_abi.h ../common/pop_quiesce.h \
          ../common/pop_blake2s.h ../common/pop_rootkey.h \
          ../common/pop_wire.h ../common/pop_trap.h \
          ../common/pop_http.h ../common/pop_signed.h \
          ../common/pop_pack.h manifest.h

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

rm-elf:
	-rm -f $(TARGET) romdisk.*

# Regenerate the romdisk whenever the staged payload changes.
romdisk.img: $(KOS_ROMDISK_DIR)/payload.bin

$(TARGET): $(OBJS) romdisk.o
	kos-cc -o $(TARGET) $(OBJS) romdisk.o $(LDFLAGS)

clean: rm-elf
	-rm -f $(OBJS)

.PHONY: all clean rm-elf

$(OBJS): $(HEADERS)
