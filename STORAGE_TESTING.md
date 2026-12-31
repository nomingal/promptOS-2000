# promptOS storage bring-up (stage 1)

This stage adds an ATA PIO block driver and an MBR partition scanner. It is a
bring-up step for the future USB pendrive driver: it does **not** yet implement
USB host controllers, USB Mass Storage, FAT32 mounting, or file operations.

## Build prerequisites

On Debian/Ubuntu, install the usual 32-bit freestanding toolchain and GRUB/QEMU
utilities (package names may vary): `gcc`, `binutils`, `make`, `nasm`,
`grub-pc-bin`, `xorriso`, and `qemu-system-x86`.

## Build and run

```sh
make clean
python3 tools/make_test_disk.py
make
qemu-system-i386 -cdrom promptos.iso \
  -drive file=promptos-test-disk.img,format=raw,if=ide,index=0 \
  -vga std -rtc base=localtime
```

The test image is disposable and contains an MBR with two FAT32-LBA partition
type entries. The partitions are deliberately not formatted yet. The kernel
probes ATA disks and scans MBR entries during startup. There is no on-screen
storage diagnostic in this stage; the public C API in `fs/blockdev.h` exposes
device and partition information to later diagnostics and the FAT32 layer.

## Important limitations

- The current driver is ATA PIO (legacy IDE), not USB. It is useful for testing
  the block-device and partition layers under QEMU, but it will not access a
  physical USB stick on real hardware.
- Only MBR partition tables are scanned. GPT is not implemented.
- The driver currently supports 28-bit LBA and ATA disks; ATAPI devices are
  skipped. It uses polling, not interrupts or DMA.
- Do not point write tests at a real disk. `block_write()` is destructive.
