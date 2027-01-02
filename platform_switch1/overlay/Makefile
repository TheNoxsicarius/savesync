# SaveSync overlay for Ultrahand (Switch 1).
#   make            -> savesync.ovl, laid out in out/ as it goes on the SD card
# Needs: dkp-pacman -S switch-curl switch-zlib switch-minizip switch-mbedtls
#        git clone --depth 1 --branch v2.7.2 https://github.com/ppkantorski/libultrahand lib/libultrahand
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment")
endif

TOPDIR ?= $(CURDIR)
ifeq ($(wildcard $(TOPDIR)/lib/libultrahand/ultrahand.mk),)
$(error libultrahand is missing: see the comment at the top of this Makefile)
endif
include $(TOPDIR)/lib/libultrahand/ultrahand_rules.mk

APP_TITLE   := SaveSync
APP_AUTHOR  := TheNoxsicarius
APP_VERSION := 0.1.0
TARGET      := savesync
BUILD       := build
SOURCES     := source
INCLUDES    := source
NO_ICON     := 1

include $(TOPDIR)/lib/libultrahand/ultrahand.mk

ARCH := -march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS := -Wall -O2 -ffunction-sections -fdata-sections $(ARCH) $(INCLUDE) -D__SWITCH__ \
          -DAPP_VERSION="\"$(APP_VERSION)\"" -DUI_OVERRIDE_PATH="\"/config/savesync/\""
CXXFLAGS := $(CFLAGS) -std=c++23 -fno-exceptions -fno-rtti -Wno-dangling-else
ASFLAGS := $(ARCH)
LDFLAGS := -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -Wl,--gc-sections -Wl,--as-needed
LIBS := -lcurl -lz -lminizip -lmbedtls -lmbedx509 -lmbedcrypto -lnx
LIBDIRS := $(PORTLIBS) $(LIBNX)

include $(TOPDIR)/lib/libultrahand/ultrahand_overlay.mk
