# SaveSync background plugin for Switch 2 (kaiHEN).
#   make          -> savesync.nso
#   make stage    -> dist/ (copy its contents to the SD card root)
# Needs ounce-devkit, plus libkaihen 1.0.0 or newer (see ../README.md: the package can be older).
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment")
endif

TARGET := savesync
BUILD  := build
PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
include $(DEVKITPRO)/libounce/switch2_cpu.mk

SOURCES := source/main.c \
    ../../platform_switch1/sysmodule/source/sched.c ../../platform_switch1/sysmodule/source/log.c \
    $(wildcard ../../platform_switch1/shared/*.c) $(wildcard ../../core/src/*.c)
OBJECTS := $(addprefix $(BUILD)/,$(notdir $(SOURCES:.c=.o)))
vpath %.c $(sort $(dir $(SOURCES)))

ARCH   := $(SWITCH2_CPU) -mtp=soft -fPIE
# SS_NO_NS: no installed-title name lookup (it needs memory the plugin does not spend)
CFLAGS := $(ARCH) -std=gnu11 -O2 -Wall -Wextra -ffunction-sections -fdata-sections \
    -D__SWITCH__ -D__SWITCH2__ -DSS_NO_NS \
    -I../../platform_switch1/sysmodule/source -I../../platform_switch1/shared -I../../core/include \
    -I$(DEVKITPRO)/portlibs/switch2/include -I$(DEVKITPRO)/libounce/include
LDFLAGS := $(ARCH) -specs=$(DEVKITPRO)/libounce/switch.specs -Wl,--gc-sections
LIBS := -L$(DEVKITPRO)/portlibs/switch2/lib -L$(DEVKITPRO)/libounce/lib -lkaihen_plugin -lounce_core

all: $(TARGET).nso

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: %.c | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -MMD -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJECTS)
	$(PREFIX)gcc $(LDFLAGS) $^ $(LIBS) -o $@

$(TARGET).nso: $(BUILD)/$(TARGET).elf
	$(DEVKITPRO)/tools/bin/elf2nso $< $@

stage: all
	rm -rf dist
	mkdir -p dist/kaihen/plugins/savesync dist/switch/.packages/SaveSync dist/config/savesync
	cp $(TARGET).nso toolbox.json dist/kaihen/plugins/savesync/
	cp ultrahand/package.ini dist/switch/.packages/SaveSync/

clean:
	rm -rf $(BUILD) dist $(TARGET).nso

-include $(OBJECTS:.o=.d)

.PHONY: all stage clean
