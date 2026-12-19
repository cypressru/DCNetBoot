# nettest - network/transport test payload.

TARGET  = nettest.elf
BIN     = nettest.bin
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
