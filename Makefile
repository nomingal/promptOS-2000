AS = nasm
CC = gcc
LD = ld

ASFLAGS = -f elf32
CFLAGS = -m32 -ffreestanding -fno-stack-protector -fno-pic -mno-sse -mno-sse2 -mno-mmx -fno-tree-loop-distribute-patterns -O2 -Wall -Wextra
LDFLAGS = -m elf_i386 -T linker.ld

C_SOURCES = kernel.c gdt.c idt.c graphics.c notepad.c calc.c desktop.c mouse.c keyboard.c rtc.c
OBJS = boot.o $(C_SOURCES:.c=.o)

all: fonte
	$(MAKE) promptos.iso

fonte:
	@if ls assets | grep -qiE "\.(ttf|cur)$$"; then python3 import_assets.py assets; fi

boot.o: boot.s
	$(AS) $(ASFLAGS) boot.s -o boot.o

%.o: %.c $(wildcard *.h)
	$(CC) $(CFLAGS) -c $< -o $@

isodir/boot/kernel.bin: $(OBJS) linker.ld
	mkdir -p isodir/boot/grub
	$(LD) $(LDFLAGS) -o isodir/boot/kernel.bin $(OBJS)

promptos.iso: isodir/boot/kernel.bin isodir/boot/grub/grub.cfg
	grub-mkrescue -o promptos.iso isodir

run: all
	qemu-system-i386 -cdrom promptos.iso -vga std -rtc base=localtime

clean:
	rm -f $(OBJS) isodir/boot/kernel.bin promptos.iso
