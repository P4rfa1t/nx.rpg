ifndef DEVKITPRO
$(error Set DEVKITPRO to the devkitPro installation directory)
endif

NAME := switch-fs-selftest
LIBNX_LABEL ?= $(shell dkp-pacman -Q libnx 2>/dev/null | cut -d" " -f2)
LABEL := $(if $(LIBNX_LABEL),$(LIBNX_LABEL),unknown)
CXX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-g++
NX := $(DEVKITPRO)/libnx
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
FLAGS := $(ARCH) -D__SWITCH__ -D_POSIX_C_SOURCE=200809L -isystem $(NX)/include -std=c++20 -O2 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections
OUT := build/$(NAME)

.PHONY: all
all: $(OUT).nro

build:
	mkdir -p $@

$(OUT).elf: source/main.cpp source/probe.hpp Makefile | build
	$(CXX) $(FLAGS) -DFS_LIBNX_LABEL='"$(LABEL)"'  -specs=$(NX)/switch.specs -Wl,-Map,$(OUT).map -o $@ $< -L$(NX)/lib -lnx

$(OUT).nacp: Makefile | build
	$(DEVKITPRO)/tools/bin/nacptool --create "Switch FS Selftest $(LABEL)" "FS Tools" "1.0.0" $@

$(OUT).nro: $(OUT).elf $(OUT).nacp
	$(DEVKITPRO)/tools/bin/elf2nro $< $@ --icon=$(NX)/default_icon.jpg --nacp=$(OUT).nacp
