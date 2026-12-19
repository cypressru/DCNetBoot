# rooms - test game for the asset store.

TARGET  = rooms.elf
BIN     = rooms.bin
VPATH   = ../../common
OBJS    = main.o

CFLAGS  += -std=gnu23 -I../../common -I../../toolkit -I.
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

$(OBJS): ../../common/pop_asset.h ../../common/pop_rooms.h
