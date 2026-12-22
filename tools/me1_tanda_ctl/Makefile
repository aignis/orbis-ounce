# SPDX-License-Identifier: GPL-2.0-or-later
# Build me1_tanda_ctl.nso (kaiHEN resident plugin for autonomous Switch 2 testing)

export DEVKITPRO ?= /opt/devkitpro
OUNCE_DEVKIT ?= /home/icasula/opt/ounce-devkit

include $(OUNCE_DEVKIT)/libounce/switch2_cpu.mk

CC      := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-gcc
ELF2NSO := $(DEVKITPRO)/tools/bin/elf2nso

TARGET   := me1_tanda_ctl
BUILD    := build
SRCS     := source/main.c
OBJS     := $(BUILD)/main.o

ARCH     := $(SWITCH2_CPU) -mtp=soft -fPIE
CPPFLAGS := -D__SWITCH__ -D__SWITCH2__ \
            -I$(OUNCE_DEVKIT)/portlibs/switch2/include \
            -isystem $(OUNCE_DEVKIT)/libounce/include
CFLAGS   := -g -Wall -Wextra -O2 -ffunction-sections -fdata-sections $(ARCH)
LDFLAGS  := -specs=$(OUNCE_DEVKIT)/libounce/switch.specs -g $(ARCH) \
            -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBPATHS := -L$(OUNCE_DEVKIT)/portlibs/switch2/lib -L$(OUNCE_DEVKIT)/libounce/lib
LIBS     := -lkaihen_plugin -lounce_core

.PHONY: all clean

all: $(TARGET).nso

$(BUILD)/%.o: source/%.c
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBPATHS) $(LIBS) -o $@

$(TARGET).nso: $(BUILD)/$(TARGET).elf
	$(ELF2NSO) $< $@

clean:
	@rm -rf $(BUILD) $(TARGET).nso
