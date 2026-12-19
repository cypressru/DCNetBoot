# DCNetBoot top-level build.
#
# The toolkit links into the payload, and the payload image is staged into the
# loader's romdisk (used only by ALLOW_UNVERIFIED_FALLBACK builds) before the
# loader links.

POP_SERVER ?= 192.168.1.100:9080
DCNETBOOT_SEMVER ?= $(shell tr -d '\r\n' < VERSION)
EXPECTED_KOS_BASE := $(abspath $(CURDIR)/vendor/kos)

POP_SERVER_HOST := $(word 1,$(subst :, ,$(POP_SERVER)))
POP_SERVER_PORT := $(word 2,$(subst :, ,$(POP_SERVER)))
POP_SERVER_IP   := $(shell printf '0x%02X%02X%02X%02Xu' $(subst ., ,$(POP_SERVER_HOST)))

ifneq ($(abspath $(KOS_BASE)),$(EXPECTED_KOS_BASE))
$(error DCNetBoot needs the patched KOS at $(EXPECTED_KOS_BASE); run tools/setup-kos.sh, then '. tools/kos-env.sh')
endif

.PHONY: all toolkit payload rooms launcher nettest luabench catalogue loader \
        stub cdi content clean run

all: loader

toolkit:
	$(MAKE) -C toolkit

payload: toolkit
	$(MAKE) -C payloads/hello

launcher: toolkit
	$(MAKE) -C payloads/launcher

nettest: toolkit
	$(MAKE) -C payloads/nettest

luabench: toolkit
	$(MAKE) -C payloads/luabench

# The asset-store demo. Its room list is generated from content/assets.json
# and served at runtime, so rooms change without rebuilding the payload.
rooms: toolkit content
	./tools/gen-rooms.py
	$(MAKE) -C payloads/rooms

# Optional disc pack built from converted assets (tools/pop-assets).
content:
	@test -f content/assets.json || { \
		echo "no content/assets.json -- run tools/pop-assets first"; exit 1; }
	./tools/pop-pack --assets content/assets --out content/content.pack \
		--exclude content/net_only.txt

loader: payload
	mkdir -p loader/romdisk
	cp payloads/hello/payload.bin loader/romdisk/payload.bin
	$(MAKE) -C loader DCNETBOOT_SEMVER=$(DCNETBOOT_SEMVER) \
		POP_SERVER_IP=$(POP_SERVER_IP) POP_SERVER_PORT=$(POP_SERVER_PORT)

stub: loader
	$(MAKE) -C boot

# Publish built payloads into content/assets and write content/catalogue.txt.
catalogue: rooms launcher nettest luabench
	./tools/pop-catalogue

# Bootable disc image. The disc carries the stub, the loader and SERVER.TXT;
# every title arrives over the network. PACK=1 also bakes in the asset pack.
cdi: stub
	rm -rf build/cd
	mkdir -p build/cd
	kos-objcopy -O binary loader/loader.elf build/cd/LOADER.BIN
	echo "$(POP_SERVER)" > build/cd/SERVER.TXT
ifeq ($(PACK),1)
	cp content/content.pack build/cd/CONTENT.PAK
endif
	# -D puts the directory's contents at the disc root; -d would nest them.
	mkdcdisc -N -D build/cd -e boot/stub.elf -n "DCNetBoot" -o build/dcnetboot.cdi
	@ls -la build/dcnetboot.cdi

run: all
	./dcload.sh --no-build

clean:
	$(MAKE) -C toolkit clean
	$(MAKE) -C payloads/hello clean
	-$(MAKE) -C payloads/rooms clean
	-$(MAKE) -C payloads/launcher clean
	-$(MAKE) -C payloads/nettest clean
	-$(MAKE) -C payloads/luabench clean
	$(MAKE) -C loader clean
	$(MAKE) -C boot clean
	-rm -rf loader/romdisk build
