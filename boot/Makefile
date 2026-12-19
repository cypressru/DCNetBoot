# boot stub - becomes 1ST_READ.BIN on the disc.
# Links at the usual 0x8C010000 (where a disc boot loads it); moves the loader
# to POP_LOADER_BASE and jumps.

TARGET  = stub.elf
VPATH = ../common
OBJS    = stub.o pop_trap.o pop_wire.o pop_handoff.o

CFLAGS += -std=gnu23 -I../common

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

rm-elf:
	-rm -f $(TARGET)

$(TARGET): $(OBJS)
	kos-cc -o $(TARGET) $(OBJS)

clean: rm-elf
	-rm -f $(OBJS)

.PHONY: all clean rm-elf

$(OBJS): ../common/pop_abi.h
