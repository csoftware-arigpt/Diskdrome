# Diskdrome - Makefile
#
# Builds Diskdrome, a Navidrome (Subsonic) offline downloader for the
# FiiO Snowsky Disc (stock firmware 2.73, Ingenic X2000 MIPS32r2 LE,
# hard float, glibc 2.29, non-PIE).
#
# Toolchain:
#   Auto-detects the Snowsky Disc third-party SDK:
#     git clone --depth 1 https://github.com/GoldMinerFangFish/snowsky_disc_third_party_application sdk
#   On Linux the bundled cross gcc is used; on other hosts (macOS) the build
#   falls back to clang + ld.lld with the SDK sysroot. Override SDK, TC_ROOT,
#   TC_INC, TC_LIB, TC_GCCLIB, CLANG, LLD or CROSS_COMPILE as needed.
#
# Targets: all (default), package, installer, clean

APP           := Diskdrome
BIN           := diskdrome
VERSION       ?= 1.0.0
SDK           ?= sdk
BUILD         ?= build
DIST          ?= dist
CROSS_COMPILE ?=

HOST_OS := $(shell uname -s)
SDK_GCC := $(if $(filter Linux,$(HOST_OS)),$(wildcard $(SDK)/toolchain/bin/mips-linux-gnu-gcc),)
ifeq ($(CROSS_COMPILE),)
ifneq ($(SDK_GCC),)
CROSS_COMPILE := $(SDK)/toolchain/bin/mips-linux-gnu-
endif
endif

DISC_HW_LIB  := $(SDK)/lib/libdisc_hw.so.1
TINYALSA_LIB := $(SDK)/third_party/tinyalsa/lib/libtinyalsa.so.1.1.1

# clang + ld.lld fallback settings (ignored when CROSS_COMPILE is set)
CLANG     ?= clang
LLD       ?= ld.lld
TC_ROOT   ?= $(SDK)/toolchain
TC_INC    ?= $(TC_ROOT)/usr/mipsel-linux-gnu/include
TC_LIB    ?= $(TC_ROOT)/usr/mipsel-linux-gnu/lib
TC_GCCLIB ?= $(TC_ROOT)/usr/lib/gcc-cross/mipsel-linux-gnu/8

WARNFLAGS := -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers
CPPFLAGS  := -D_GNU_SOURCE -Isrc -Ithird_party -I$(SDK)/include
CFLAGS    := -O2 -g $(WARNFLAGS) -fno-pic -fno-pie

STUB_DIR := $(BUILD)/lib
STUBS    := $(STUB_DIR)/libcurl.so.4 $(STUB_DIR)/libcrypto.so.1.1

ifeq ($(CROSS_COMPILE),)
CC      := $(CLANG) --target=mipsel-linux-gnu -march=mips32r2 -mhard-float -mfp64 -isystem $(TC_INC)
STUB_CC := $(CLANG) --target=mipsel-linux-gnu -march=mips32r2 -mhard-float -mfp64 \
           -fuse-ld=lld -shared -fPIC -nostdlib -O2
define LINK
$(LLD) -m elf32ltsmip -no-pie --sysroot=$(TC_ROOT) --dynamic-linker /lib/ld-linux-mipsn8.so.1 \
  -rpath '$$ORIGIN' -o $@ \
  $(TC_LIB)/crt1.o $(TC_LIB)/crti.o $(1) \
  -L$(STUB_DIR) -L$(TC_GCCLIB) -L$(TC_LIB) \
  -lcurl -lcrypto $(DISC_HW_LIB) $(TINYALSA_LIB) \
  $(TC_LIB)/libc_nonshared.a -lc -lgcc $(TC_LIB)/librt.so.1 -lm $(TC_LIB)/libpthread.so.0 $(TC_LIB)/libdl.so.2 \
  $(TC_LIB)/crtn.o
endef
else
CC      := $(CROSS_COMPILE)gcc
STUB_CC := $(CROSS_COMPILE)gcc -shared -fPIC -nostdlib -O2
define LINK
$(CC) -no-pie -Wl,--dynamic-linker=/lib/ld-linux-mipsn8.so.1 -Wl,-rpath,'$$ORIGIN' -o $@ \
  $(1) -L$(STUB_DIR) -lcurl -lcrypto $(DISC_HW_LIB) $(TINYALSA_LIB) \
  -lm -lpthread -lrt -ldl
endef
endif

CORE_SRC := src/util.c src/gfx.c src/input.c src/theme.c src/config.c src/ui.c
APP_SRC  := src/http.c src/jstream.c src/subsonic.c src/diskdrome.c src/diskdrome_main.c

CORE_OBJ := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(CORE_SRC))
APP_OBJ  := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(APP_SRC))

DIST_APP := $(DIST)/apps/$(BIN)
FONTS    := third_party/fonts/DejaVuSans.ttf third_party/fonts/DejaVuSans-Bold.ttf

.PHONY: all package installer clean

all: $(BUILD)/$(BIN)

$(BUILD)/$(BIN): $(APP_OBJ) $(CORE_OBJ) $(STUBS) $(DISC_HW_LIB) $(TINYALSA_LIB) | $(BUILD)
	$(call LINK,$(APP_OBJ) $(CORE_OBJ))

$(BUILD)/obj/%.o: src/%.c | $(BUILD)/obj
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(STUB_DIR)/libcurl.so.4: scripts/stubs/curl_stub.c | $(STUB_DIR)
	$(STUB_CC) -Wl,-soname,libcurl.so.4 -o $@ $<
	ln -sf libcurl.so.4 $(STUB_DIR)/libcurl.so

$(STUB_DIR)/libcrypto.so.1.1: scripts/stubs/crypto_stub.c | $(STUB_DIR)
	$(STUB_CC) -Wl,-soname,libcrypto.so.1.1 -o $@ $<
	ln -sf libcrypto.so.1.1 $(STUB_DIR)/libcrypto.so

$(BUILD) $(BUILD)/obj $(STUB_DIR):
	mkdir -p $@

package: $(BUILD)/$(BIN)
	rm -rf $(DIST_APP)
	mkdir -p $(DIST_APP)
	install -m 0755 $(BUILD)/$(BIN) $(DIST_APP)/$(BIN)
	install -m 0644 assets/diskdrome/app.json $(DIST_APP)/app.json
	install -m 0644 assets/diskdrome/icon.png $(DIST_APP)/icon.png
	install -m 0755 $(DISC_HW_LIB) $(DIST_APP)/libdisc_hw.so.1
	install -m 0755 $(TINYALSA_LIB) $(DIST_APP)/libtinyalsa.so.1
	install -m 0644 $(FONTS) $(DIST_APP)/
	install -m 0644 LICENSE $(DIST_APP)/LICENSE
	install -m 0644 third_party/licenses/DejaVu.txt $(DIST_APP)/DejaVu.LICENSE.txt

installer: package
	cd $(DIST) && rm -f $(APP)-$(VERSION)-installer.zip && zip -qr $(APP)-$(VERSION)-installer.zip apps

clean:
	rm -rf $(BUILD) $(DIST)
