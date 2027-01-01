.PHONY: all run clean disk format-disk fonte uefi-iso uefi-check

AS = nasm
CC = gcc
LD = ld

ASFLAGS = -f elf32
CFLAGS = -m32 -ffreestanding -fno-stack-protector -fno-pic -mno-sse -mno-sse2 -mno-mmx -fno-tree-loop-distribute-patterns -fno-builtin -O2 -Wall -Wextra
LDFLAGS = -m elf_i386 -T linker.ld

C_SOURCES = libc.c kernel.c gdt.c idt.c graphics.c notepad.c calc.c desktop.c mouse.c keyboard.c rtc.c explorer.c fs/storage.c fs/fat32.c drivers/ata.c usb.c
OBJS = boot.o bios.o $(C_SOURCES:.c=.o)
HEADERS = $(wildcard *.h fs/*.h drivers/*.h)

all: fonte
	$(MAKE) promptos.iso

fonte:
	@if ls assets | grep -qiE "\.(ttf|cur|ico)$$"; then python3 import_assets.py assets; fi

boot.o: boot.s
	$(AS) $(ASFLAGS) boot.s -o boot.o

bios.o: bios.s
	$(AS) $(ASFLAGS) bios.s -o bios.o

%.o: %.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

isodir/boot/kernel.bin: $(OBJS) linker.ld
	mkdir -p isodir/boot/grub
	$(LD) $(LDFLAGS) -o isodir/boot/kernel.bin $(OBJS)

promptos.iso: isodir/boot/kernel.bin isodir/boot/grub/grub.cfg
	grub-mkrescue -o promptos.iso isodir

# Hybrid ISO: legacy BIOS + x86_64 UEFI (when GRUB's x86_64-efi platform is installed).
uefi-iso: isodir/boot/kernel.bin isodir/boot/grub/grub.cfg
	@test -d /usr/lib/grub/x86_64-efi || { echo "Erro: GRUB x86_64-efi ausente. Instale o pacote grub-efi-x86_64 ou equivalente da sua distro."; exit 1; }
	@command -v xorriso >/dev/null || { echo "Erro: xorriso nao encontrado."; exit 1; }
	@command -v grub-file >/dev/null || { echo "Erro: grub-file nao encontrado."; exit 1; }
	@grub-file --is-x86-multiboot isodir/boot/kernel.bin || { echo "Erro: kernel nao possui cabecalho Multiboot valido."; exit 1; }
	grub-mkrescue -o promptos-uefi.iso isodir
	@xorriso -indev promptos-uefi.iso -report_el_torito plain 2>&1 | grep -Eqi 'UEFI|0xEF' || { echo "Erro: a imagem gerada nao anuncia uma particao EFI (El Torito 0xEF)."; rm -f promptos-uefi.iso; exit 1; }
	@echo "Imagem UEFI criada: promptos-uefi.iso"

uefi-check: uefi-iso
	@echo "Verificando entradas de boot da ISO:"
	@xorriso -indev promptos-uefi.iso -report_el_torito plain 2>&1

run: all disk
	@test -f promptos-test-disk.img || { \
		echo "Erro: promptos-test-disk.img nao existe. Execute 'make disk' primeiro."; \
		exit 1; \
	}
	qemu-system-i386 \
		-boot order=d \
		-cdrom promptos.iso \
		-drive file=promptos-test-disk.img,format=raw,if=ide,index=0 \
		-vga std \
		-rtc base=localtime \
		-serial stdio

clean:
	rm -f $(OBJS) isodir/boot/kernel.bin promptos.iso promptos-uefi.iso promptos-test-disk.img

disk: promptos-test-disk.img

format-disk: promptos-test-disk.img
	bash tools/format_test_disk.sh promptos-test-disk.img

promptos-test-disk.img: tools/make_test_disk.py
	python3 tools/make_test_disk.py
	bash tools/format_test_disk.sh $@
