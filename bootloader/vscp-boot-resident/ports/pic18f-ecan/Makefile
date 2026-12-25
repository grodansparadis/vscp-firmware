# VSCP resident bootloader for PIC18F K80 (ECAN), MPLAB XC8 v2 or later
#
#   make                       PIC18F26K80, XC8 v3.10 in /opt/microchip
#   make MCU=18F46K80
#   make MCU=18F25K80 FLASH_END=0x8000
#   make XC8=/path/to/xc8-cc DFP=/path/to/PIC18F-K_DFP/x.y.z/xc8
#
# The loader is linked into 0x0000-0x1FFF. Link applications with
# --codeoffset=0x2000 (MPLAB X: XC8 linker, Additional options, Codeoffset).

MCU       ?= 18F26K80
FLASH_END ?= 0x10000
XC8       ?= $(lastword $(sort $(wildcard /opt/microchip/xc8/v*/bin/xc8-cc)))
DFP       ?= $(lastword $(sort $(wildcard /opt/microchip/mplabx/*/packs/Microchip/PIC18F-K_DFP/*)))/xc8
CORE      := ../..
BUILD     ?= build

all: $(BUILD)/vscp-boot-pic$(MCU).hex

$(BUILD)/vscp-boot-pic$(MCU).hex: boot_pic18.c $(CORE)/vscp_boot_resident.c $(CORE)/vscp_boot_resident.h
	mkdir -p $(BUILD)
	cd $(BUILD) && $(XC8) -mcpu=$(MCU) -mdfp=$(DFP) -std=c99 -O2 -mrom=0-1FFF \
	  -DFLASH_END=$(FLASH_END)ul -I$(abspath $(CORE)) \
	  $(abspath boot_pic18.c) $(abspath $(CORE)/vscp_boot_resident.c) -o vscp-boot-pic$(MCU).elf
	@echo "Built $@"

clean:
	rm -rf $(BUILD)

.PHONY: all clean
