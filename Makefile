# Makefile for min-rtos (Zynq-7000 Cortex-A9 / QEMU xilinx-zynq-a9)

CROSS     ?= arm-none-eabi-
CC        := $(CROSS)gcc
SIZE      := $(CROSS)size
OBJDUMP   := $(CROSS)objdump
QEMU      ?= qemu-system-arm

# Default UART0 (0xE0000000) for QEMU `-serial mon:stdio`.
# For RealDigital Blackboard (PS UART1), override: make smoketest UART_BASE=0xE0001000
UART_BASE ?= 0xE0000000u

BUILD_DIR := build
LDSCRIPT  := zynq7000.ld

CFLAGS    := -mcpu=cortex-a9 -marm -mfpu=vfpv3 -mfloat-abi=hard \
             -ffreestanding -O2 -g3 -Wall -Wextra -Irtos-core \
             -DUART_BASE=$(UART_BASE)
ASFLAGS   := -mcpu=cortex-a9 -marm -mfpu=vfpv3 -mfloat-abi=hard -g3
LDFLAGS   := -T $(LDSCRIPT) -nostdlib -Wl,--gc-sections -lgcc

QEMU_FLAGS := -M xilinx-zynq-a9 -m 512M -nographic -serial mon:stdio

SMOKETEST_ELF := $(BUILD_DIR)/smoketest.elf
SMOKETEST_OBJS := $(BUILD_DIR)/arch_a9.o $(BUILD_DIR)/smoketest.o

.PHONY: smoketest run-smoketest debug-smoketest clean

smoketest: $(SMOKETEST_ELF)

$(BUILD_DIR):
	powershell -NoProfile -Command "New-Item -ItemType Directory -Force -Path '$(BUILD_DIR)' | Out-Null"

$(BUILD_DIR)/arch_a9.o: rtos-core/arch_a9.S | $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/smoketest.o: tests/smoketest.c rtos-core/rtos.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(SMOKETEST_ELF): $(SMOKETEST_OBJS) $(LDSCRIPT)
	$(CC) $(CFLAGS) $(SMOKETEST_OBJS) $(LDFLAGS) -o $@
	$(SIZE) $@

run-smoketest: $(SMOKETEST_ELF)
	$(QEMU) $(QEMU_FLAGS) -kernel $(SMOKETEST_ELF)

debug-smoketest: $(SMOKETEST_ELF)
	$(QEMU) $(QEMU_FLAGS) -S -s -kernel $(SMOKETEST_ELF)

clean:
	powershell -NoProfile -Command "if (Test-Path '$(BUILD_DIR)') { Remove-Item -Recurse -Force '$(BUILD_DIR)' }"
