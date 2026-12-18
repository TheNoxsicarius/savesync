# Builds the SaveSync background module (an Atmosphere sysmodule).
#   make            -> savesync-sys.nsp
#   make stage      -> dist/atmosphere/contents/4200000000005353/{exefs.nsp,toolbox.json,flags/boot2.flag}
#                      (copy the dist/atmosphere folder onto the SD card root)
# Needs devkitPro with switch-dev (provides elf2nso, npdmtool, build_pfs0).
# Docker: docker run --rm -v "$PWD/../..":/work -w /work/platform_switch1/sysmodule devkitpro/devkita64 make stage
#
# Shares ../shared/app.c (the sync logic) and ../../core/src with the interactive app.
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := savesync-sys
BUILD       := build
SOURCES     := source ../shared ../../core/src
INCLUDES    := source ../shared ../../core/include
TID         := 4200000000005353

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
# SS_NO_NS: no installed-title name lookup here (needs ~150 KB the module doesn't have)
CFLAGS   := -g -Wall -Wextra -O2 -ffunction-sections $(ARCH) $(DEFINES) -D__SWITCH__ -DSS_NO_NS
# $(INCLUDE) is built below from INCLUDES/LIBDIRS and exported to the sub-make
CFLAGS   += $(INCLUDE)
ASFLAGS  := -g $(ARCH)
LDFLAGS   = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS     := -lnx
LIBDIRS  := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
export LD      := $(CC)
export OFILES  := $(CFILES:.c=.o)
export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean all stage

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

stage: all
	@rm -rf dist
	@mkdir -p dist/atmosphere/contents/$(TID)/flags
	@cp $(TARGET).nsp dist/atmosphere/contents/$(TID)/exefs.nsp
	@cp toolbox.json dist/atmosphere/contents/$(TID)/toolbox.json
	@touch dist/atmosphere/contents/$(TID)/flags/boot2.flag
	@echo "staged: copy dist/atmosphere onto the SD card root"

clean:
	@echo clean ...
	@rm -fr $(BUILD) dist exefs $(TARGET).nsp $(TARGET).nso $(TARGET).npdm $(TARGET).elf

else

.PHONY: all
DEPENDS := $(OFILES:.o=.d)

all: $(OUTPUT).nsp

# nso + npdm (permissions from main.json) packed as an exefs PFS0
$(OUTPUT).nsp: $(OUTPUT).nso $(OUTPUT).npdm
	@echo packing $(notdir $@)
	@rm -rf $(TOPDIR)/exefs && mkdir -p $(TOPDIR)/exefs
	@cp $(OUTPUT).nso  $(TOPDIR)/exefs/main
	@cp $(OUTPUT).npdm $(TOPDIR)/exefs/main.npdm
	@build_pfs0 $(TOPDIR)/exefs $@

$(OUTPUT).nso: $(OUTPUT).elf
	@elf2nso $< $@

$(OUTPUT).npdm: $(TOPDIR)/main.json
	@npdmtool $< $@

$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
