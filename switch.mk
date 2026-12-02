.DEFAULT_GOAL := all
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set. Use make docker, or install devkitPro switch-dev)
endif

include $(DEVKITPRO)/libnx/switch_rules

BUILD := build/switch
OUTPUT := dist/switch/switch-weread/switch-weread
APP_TITLE := 微信读书 / Switch WeRead
APP_AUTHOR := jikkai
APP_VERSION := 0.6.2
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
PKG := $(PORTLIBS)/bin/aarch64-none-elf-pkg-config
PACKAGES := SDL2_image SDL2_ttf sdl2 libcurl jansson libxml-2.0 libarchive
CFLAGS := $(ARCH) -O2 -g -Wall -Wextra -Werror -MMD -MP -D__SWITCH__ -Ivendor -I$(LIBNX)/include $(shell $(PKG) --cflags $(PACKAGES))
CXXFLAGS := $(CFLAGS) -std=c++17
LDFLAGS := $(ARCH) -specs=$(LIBNX)/switch.specs -Wl,-Map,$(BUILD)/switch-weread.map
LD := $(CXX)
OFILES := $(addprefix $(BUILD)/,main.o voice.o highlights.o settings.o document.o shelf.o view.o downloads.o pagination.o sync.o reading.o login.o client.o protocol.o reader.o qrcodegen.o sonic.o)
LIBPATHS := -L$(LIBNX)/lib -L$(PORTLIBS)/lib
LIBS := -Wl,--start-group $(shell $(PKG) --static --libs $(PACKAGES)) -lmbedcrypto -lnx -Wl,--end-group
NROFLAGS := --icon=assets/icon.jpg --nacp=$(OUTPUT).nacp --romfsdir=romfs

.PHONY: all licenses
all: $(OUTPUT).nro licenses

licenses:
	mkdir -p dist/licenses/devkitpro
	cp -R $(PORTLIBS)/licenses/. dist/licenses/devkitpro/
	dkp-pacman -Q > dist/licenses/devkitpro/packages.txt

$(BUILD) dist/switch/switch-weread:
	mkdir -p $@

$(BUILD)/%.o: src/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/sonic.o: vendor/sonic.c vendor/sonic.h | $(BUILD)
	$(CC) $(ARCH) -O2 -Ivendor -c $< -o $@

$(BUILD)/qrcodegen.o: vendor/qrcodegen.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUTPUT).elf: $(OFILES) | dist/switch/switch-weread
	$(LD) $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@
	$(NM) -CSn $@ > $(BUILD)/switch-weread.lst
$(OUTPUT).nacp: switch.mk | dist/switch/switch-weread
$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp assets/icon.jpg $(wildcard romfs/*.otf romfs/*.ttf)

-include $(OFILES:.o=.d)
