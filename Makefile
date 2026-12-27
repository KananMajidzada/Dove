CC = gcc
LD = ld
OBJCOPY = objcopy
LIMINE = limine
QEMU = qemu-system-x86_64
WINDOW_QEMU ?= $(or $(wildcard /usr/bin/qemu-system-x86_64),$(QEMU))
VIEW ?= $(if $(strip $(DISPLAY)$(WAYLAND_DISPLAY)),$(if $(filter gtk,$(shell $(QEMU) -display help)),gtk,none),none)
RAM ?= 128M
STORE ?= dove.store
LIMINE_DIR = $(shell $(LIMINE) --print-datadir)
LIMINE_DOC = /usr/share/doc/limine

CFLAGS = -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding \
         -fno-stack-protector -fno-pic -fno-pie -m64 -mcmodel=kernel \
         -mno-red-zone -mgeneral-regs-only
USER_CFLAGS = $(filter-out -mcmodel=kernel,$(CFLAGS)) -mcmodel=small \
              -fno-tree-loop-distribute-patterns -ffunction-sections -fdata-sections

.PHONY: all iso disk run run-window programs test clean
all: build/dove.elf

build:
	mkdir -p $@

KERNEL_C = main memory cpu console serial screen keyboard timer thread
KERNEL_OBJS = $(KERNEL_C:%=build/%.o) build/entry.o build/user.o build/exceptions.o

$(KERNEL_C:%=build/%.o): build/%.o: kernel/%.c $(wildcard kernel/*.h) | build
	$(CC) $(CFLAGS) -c $< -o $@

build/entry.o build/exceptions.o: build/%.o: kernel/%.S | build
	$(CC) -m64 -c $< -o $@

build/user_entry.o: user/entry.S | build
	$(CC) -m64 -c $< -o $@

build/user_runtime.o: user/runtime.c | build
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/object.o: user/object.c user/object.h user/store.h user/call.h kernel/syscall.h | build
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/disk.o: user/disk.c user/disk.h kernel/io.h | build
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/store.o: user/store.c user/store.h user/object.h user/disk.h | build
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/lib.o: user/lib.c user/lib.h user/object.h user/call.h kernel/syscall.h | build
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/dsh.o build/hello.o build/edit.o: build/%.o: user/%.c user/lib.h user/object.h user/call.h kernel/syscall.h | build
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/object.elf: build/object.o build/store.o build/disk.o build/user_entry.o build/user_runtime.o user/link.ld
	$(LD) -nostdlib --gc-sections -T user/link.ld -o $@ $(filter %.o,$^)

build/dsh.elf build/hello.elf build/edit.elf: build/%.elf: build/%.o build/lib.o build/user_entry.o build/user_runtime.o user/link.ld
	$(LD) -nostdlib --gc-sections -T user/link.ld -o $@ $(filter %.o,$^)

build/%.bin: build/%.elf
	$(OBJCOPY) -O binary $< $@

build/user.o: kernel/user.S build/object.bin build/dsh.bin | build
	$(CC) -m64 -c $< -o $@

build/dove.elf: $(KERNEL_OBJS) kernel/link.ld
	$(LD) -nostdlib -z max-page-size=0x1000 -T kernel/link.ld -o $@ $(KERNEL_OBJS)

iso: build/dove.iso

build/dove.iso: build/dove.elf limine.conf LICENSE LICENSE.font
	mkdir -p build/iso/boot/limine build/iso/EFI/BOOT
	cp LICENSE LICENSE.font build/iso/
	cp $(LIMINE_DOC)/COPYING $(LIMINE_DOC)/3RDPARTY.md build/iso/boot/limine/
	cp build/dove.elf build/iso/boot/
	cp limine.conf $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin $(LIMINE_DIR)/limine-uefi-cd.bin build/iso/boot/limine/
	cp $(LIMINE_DIR)/BOOTX64.EFI build/iso/EFI/BOOT/
	xorriso -as mkisofs -b boot/limine/limine-bios-cd.bin \
	    -no-emul-boot -boot-load-size 4 -boot-info-table \
	    --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part \
	    --efi-boot-image --protective-msdos-label build/iso -o $@
	$(LIMINE) bios-install $@

disk: $(STORE)

$(STORE):
	@tmp=$$(mktemp "$@.XXXXXX"); \
	printf DOVEINIT > "$$tmp" && truncate -s 1M "$$tmp" && ln "$$tmp" "$@"; \
	status=$$?; rm -f "$$tmp"; exit $$status

run-window: QEMU := $(WINDOW_QEMU)
run-window: VIEW = gtk

run run-window: build/dove.iso $(STORE)
	$(QEMU) -machine pc -boot order=d -cdrom $< -drive file=$(STORE),if=ide,index=0,format=raw,cache=writeback -m $(RAM) -display $(VIEW) -serial stdio -monitor none

programs: build/put build/hello.bin build/edit.bin $(STORE)
	$< $(STORE) hello build/hello.bin
	$< $(STORE) edit build/edit.bin

build/put: tools/put.c tools/host.h user/object.c user/store.c user/object.h user/store.h user/disk.h kernel/syscall.h | build
	$(CC) -std=c17 -O2 -Wall -Wextra -Werror $< -o $@

test: build/store_test
	$<

build/store_test: tests/store.c tools/host.h user/object.c user/store.c user/object.h user/store.h user/disk.h kernel/syscall.h | build
	$(CC) -std=c17 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined $< -o $@

clean:
	rm -rf build
