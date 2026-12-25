# VSCP resident bootloader for AT90CAN32/64/128
#
#   make                         AT90CAN128, avr-gcc from PATH or XC8's avr-gcc
#   make MCU=at90can64
#   make MCU=at90can32
#   make AVR_GCC=/opt/microchip/xc8/v3.10/avr/bin/avr-gcc \
#        DFP=/opt/microchip/mplabx/v6.30/packs/Microchip/ATmega_DFP/3.5.296
#
# Fuses: BOOTSZ = 4096 words (8 KiB boot section), BOOTRST programmed.
# The application is linked as usual, at address 0.

MCU     ?= at90can128
F_CPU   ?= 16000000UL
AVR_GCC ?= $(or $(shell command -v avr-gcc 2>/dev/null),$(lastword $(sort $(wildcard /opt/microchip/xc8/v*/avr/bin/avr-gcc))))
OBJCOPY ?= $(dir $(AVR_GCC))avr-objcopy
CORE    := ../..
BUILD   ?= build

BOOT_at90can128 := 0x1E000
BOOT_at90can64  := 0xE000
BOOT_at90can32  := 0x6000
BOOT := $(BOOT_$(MCU))

# XC8's avr-gcc needs the device pack; its linker takes -Ttext, not --section-start
ifneq ($(DFP),)
  DEVICE := -B $(DFP)/gcc/dev/$(MCU) -I $(DFP)/include
endif
ifneq ($(findstring microchip,$(AVR_GCC)),)
  OPT := -O2
  PLACE := -Wl,-Ttext=$(BOOT)
  ifeq ($(DFP),)
    DFP := $(lastword $(sort $(wildcard /opt/microchip/mplabx/*/packs/Microchip/ATmega_DFP/*)))
    DEVICE := -B $(DFP)/gcc/dev/$(MCU) -I $(DFP)/include
  endif
else
  OPT := -Os
  PLACE := -Wl,--section-start=.text=$(BOOT)
endif

all: $(BUILD)/vscp-boot-$(MCU).hex

$(BUILD)/vscp-boot-$(MCU).hex: boot_at90can.c $(CORE)/vscp_boot_resident.c $(CORE)/vscp_boot_resident.h
	mkdir -p $(BUILD)
	$(AVR_GCC) -mmcu=$(MCU) $(DEVICE) -std=c99 $(OPT) -Wall -Wextra -DF_CPU=$(F_CPU) \
	  -DFLASH_BOOT=$(BOOT)ul $(PLACE) -I$(CORE) boot_at90can.c $(CORE)/vscp_boot_resident.c \
	  -o $(BUILD)/vscp-boot-$(MCU).elf
	$(OBJCOPY) -O ihex $(BUILD)/vscp-boot-$(MCU).elf $@
	@echo "Built $@"

clean:
	rm -rf $(BUILD)

.PHONY: all clean
