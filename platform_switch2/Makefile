# SaveSync for Switch 2 (runs under kaiHEN). Same source as the Switch 1 app:
# only the toolchain differs (libounce instead of libnx).
#
#   make
#
# Needs devkitPro with the Switch 2 devkit installed (ouncebrew/ounce-devkit: `sh install.sh`),
# or its Docker image:
#   docker run --rm -v "$PWD/..":/work -w /work/platform_switch2 ounce-devkit make
#
# main.c is the interactive app's UI (../platform_switch1/source), app.c is the shared sync logic.
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libounce/switch2_rules
# CPU flags for Switch 2, if libounce provides them separately
-include $(DEVKITPRO)/libounce/switch2_cpu.mk

TARGET      := savesync
BUILD       := build
SOURCES     := ../platform_switch1/source ../platform_switch1/shared ../platform_switch1/ui ../core/src
INCLUDES    := ../platform_switch1/source ../platform_switch1/shared ../platform_switch1/ui ../core/include

APP_TITLE   := SaveSync
APP_AUTHOR  := Noxsicarius
APP_VERSION := 0.1.0

# Fallback if switch2_cpu.mk did not set ARCH. Plain armv8-a code runs on Switch 2's cores.
ARCH     ?= -march=armv8-a+crc+crypto -mtp=soft -fPIE
CFLAGS   := -g -Wall -Wextra -O2 -ffunction-sections $(ARCH) $(DEFINES) -D__SWITCH__ -DSS_CONSOLE_NAME='"Switch 2"'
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

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf

else

.PHONY: all
DEPENDS := $(OFILES:.o=.d)

all: $(OUTPUT).nro
$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp
$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
