DEVKITPRO ?= /opt/devkitpro
CC := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-gcc
AR := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-ar
CFLAGS := -std=gnu11 -O2 -Wall -Wextra -Werror -march=armv8-a+crc+crypto -fPIC -ffreestanding -fno-stack-protector -I$(DEVKITPRO)/libnx/include
all: build/libusbcart_fs_backend.a
build:
	mkdir -p $@
build/%.o: source/%.c source/*.h ../common/*.h | build
	$(CC) $(CFLAGS) -c $< -o $@
build/libusbcart_fs_backend.a: build/usbcart_fs_backend.o build/usbcart_fs_ipc.o
	$(AR) rcs $@ $^
.PHONY: all
