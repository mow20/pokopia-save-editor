ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO to a devkitPro installation containing ounce-devkit")
endif

# Recipes run through the msys sh shipped with the toolchain, which eats the
# backslashes of the Windows DEVKITPRO path. Normalise once here.
DKP     := $(subst \,/,$(DEVKITPRO))

TARGET  := PokoEdit
BUILD   := build
ICON    := $(DKP)/libnx/default_icon.jpg
PREFIX  := $(DKP)/devkitA64/bin/aarch64-none-elf-
TOOLS   := $(DKP)/tools/bin

include $(DKP)/libounce/switch2_cpu.mk

ARCH     := $(SWITCH2_CPU) -mtp=soft -fPIE
CXXFLAGS := $(ARCH) -std=gnu++17 -O2 -g -Wall -Wextra \
            -Wno-missing-field-initializers \
            -ffunction-sections -fdata-sections \
            -D__SWITCH__ -D__SWITCH2__ \
            -Isrc \
            -I$(DKP)/libounce/include \
            -I$(DKP)/portlibs/switch/include/SDL2 \
            -I$(DKP)/portlibs/switch/include \
            -I$(DKP)/portlibs/switch2/include
LDFLAGS  := $(ARCH) -specs=$(DKP)/libounce/switch.specs \
            -Wl,--gc-sections,-Map,$(BUILD)/$(TARGET).map \
            -Wl,--wrap=hidInitializeTouchScreen
LIBS     := -L$(DKP)/portlibs/switch2/lib -L$(DKP)/libounce/lib \
            -L$(DKP)/portlibs/switch/lib \
            -Wl,--start-group -lSDL2_ttf -lSDL2 -lEGL -lglapi \
            -ldrm_nouveau -lharfbuzz -lfreetype -lbz2 -lpng16 -ljpeg \
            -lounce_core -lz -lstdc++ -lpthread -lm \
            -Wl,--end-group

SOURCES := src/main.cpp src/save.cpp src/zip.cpp src/backup.cpp src/manifest.cpp src/log.cpp src/fsio.cpp src/ui_state.cpp \
           src/features.cpp src/game_data.cpp src/photo.cpp src/feature_diff.cpp src/i18n.cpp
OBJECTS := $(SOURCES:%.cpp=$(BUILD)/%.o)

PYTHON ?= python

APP_TITLE   := PokoEdit
APP_AUTHOR  := Ander
APP_VERSION := 0.9.0

all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: %.cpp | $(BUILD)
	@mkdir -p $(dir $@)
	$(PREFIX)g++ $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJECTS)
	$(PREFIX)g++ $(LDFLAGS) $^ $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: Makefile | $(BUILD)
	$(TOOLS)/nacptool --create \
		"$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

# Item names are committed (romfs/items/{es,en}.txt, 6000 ids). They come from
# the game's own language archive and need the multi-GB dump, so the normal
# build never regenerates them:
#   python tools/build_item_names.py --romfs-bin <dump>/romfs.bin
# (or --game-dir <folder with LI_C0_R.IDX and LD_C0_R.BIN>).

# Game tables for the PokoHex feature tabs (committed; regenerate with
# `make gamedata` after updating reference/PokoHex). Text tables are written
# per language under romfs/data/es and romfs/data/en; the binaries stay in
# romfs/data.
gamedata:
	$(PYTHON) tools/build_game_data.py

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp \
                $(wildcard romfs/items/*) \
                $(wildcard romfs/data/*) $(wildcard romfs/data/*/*) \
                $(wildcard romfs/lang/en/*) $(ICON)
	$(TOOLS)/elf2nro $< $@ \
		--icon=$(ICON) --nacp=$(BUILD)/$(TARGET).nacp --romfsdir=romfs

clean:
	rm -rf $(BUILD) $(TARGET).nro

test:
	$(PYTHON) tools/roundtrip_test.py

-include $(OBJECTS:.o=.d)

.PHONY: all clean test gamedata
