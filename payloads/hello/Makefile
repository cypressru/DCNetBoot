# hello payload - links at the standard KOS base, emitted as a raw binary.
# The loader writes the .bin to 0x8C010000. The KOS ldscript puts _start first
# in .text, so the image base is the entry point.

TARGET  = hello.elf
BIN     = payload.bin
OBJS    = main.o

CFLAGS  += -std=gnu23 -I../../common -I../../toolkit
LDFLAGS += -L../../toolkit -lpop

HEADERS = ../../common/pop_abi.h ../../common/pop_quiesce.h ../../toolkit/pop.h

all: $(BIN)

include $(KOS_BASE)/Makefile.rules

rm-elf:
	-rm -f $(TARGET) $(BIN)

$(TARGET): $(OBJS) ../../toolkit/libpop.a
	kos-cc -o $(TARGET) $(OBJS) $(LDFLAGS)

$(BIN): $(TARGET)
	kos-objcopy -O binary $(TARGET) $(BIN)

clean: rm-elf
	-rm -f $(OBJS)

.PHONY: all clean rm-elf

$(OBJS): $(HEADERS)
