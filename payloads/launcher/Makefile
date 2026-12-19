# launcher - game-selection frontend. An ordinary payload, so it updates from
# the server the same way games do.

TARGET  = launcher.elf
BIN     = launcher.bin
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
