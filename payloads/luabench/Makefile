# luabench - Lua benchmarks on real hardware.
# Uses the kos-ports Lua, built with LUA_32BITS (32-bit ints, single floats):
# the SH-4 FPU is fast at single precision and slow at double.

TARGET  = luabench.elf
BIN     = luabench.bin
OBJS    = main.o

CFLAGS  += -std=gnu23 -I../../common -I../../toolkit
LDFLAGS += -L../../toolkit -lpop -llua -lm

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
