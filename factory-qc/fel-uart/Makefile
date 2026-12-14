CROSS_COMPILE ?= riscv64-linux-
OUT_DIR ?= $(CURDIR)/build
CC = $(CROSS_COMPILE)gcc
OBJCOPY = $(CROSS_COMPILE)objcopy

.PHONY: all
all: $(OUT_DIR)/fel-uart.bin

$(OUT_DIR):
	mkdir -p "$@"

$(OUT_DIR)/fel-uart.elf: start.S bridge.c link.ld Makefile | $(OUT_DIR)
	$(CC) -march=rv64imac_zicsr_zifencei -mabi=lp64 -mcmodel=medany -Os \
		-ffreestanding -fno-builtin -fno-stack-protector -fno-pic -msmall-data-limit=0 \
		-Wall -Wextra -Werror -nostdlib -static -no-pie \
		-Wl,--no-relax,--build-id=none,-T,link.ld -o "$@" start.S bridge.c

$(OUT_DIR)/fel-uart.bin: $(OUT_DIR)/fel-uart.elf
	$(OBJCOPY) -O binary "$<" "$@"
