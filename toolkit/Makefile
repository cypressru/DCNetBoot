# libpop - toolkit linked into every payload.

VPATH = ../common:../third_party/monocypher
TARGET  = libpop.a
OBJS    = pop_init.o pop_layout.o pop_vfs.o pop_dbgio.o pop_quiesce.o \
          pop_wire.o pop_trap.o pop_asset.o pop_pack.o pop_blake2s.o \
          pop_http.o pop_rooms.o pop_script_lua.o pop_transport.o \
          pop_catalogue.o pop_signed.o monocypher.o monocypher-ed25519.o

CFLAGS += -std=gnu23 -I../common -I. -I../third_party/monocypher

# KOS's Makefile.rules generates no header deps; list them explicitly.
HEADERS = ../common/pop_abi.h ../common/pop_quiesce.h ../common/pop_wire.h \
          ../common/pop_asset.h ../common/pop_pack.h ../common/pop_blake2s.h ../common/pop_signed.h \
          ../common/pop_http.h ../common/pop_transport.h ../common/pop_vfs.h \
          ../common/pop_trap.h ../common/pop_catalogue.h ../common/pop_rooms.h \
          ../common/pop_script.h pop.h

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

# Recreate rather than update: `ar rcs` keeps members dropped from OBJS.
$(TARGET): $(OBJS) FORCE
	-rm -f $(TARGET)
	kos-ar rcs $(TARGET) $(OBJS)

clean:
	-rm -f $(OBJS) $(TARGET)

.PHONY: all clean FORCE

FORCE:

$(OBJS): $(HEADERS)
