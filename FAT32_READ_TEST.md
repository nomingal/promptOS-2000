# promptOS FAT32 read test (QEMU / ATA PIO)

The FAT32 layer mounts MBR FAT32 partitions, lists directory entries, resolves
simple 8.3 paths, and reads files into a caller-provided buffer. VFAT long
filenames and filesystem writes are not implemented yet.

## 1. Build a fresh test disk and the ISO

```sh
make clean
make disk
make
```

`make disk` creates a disposable blank disk image. Do this before formatting,
not after: it replaces the image and therefore erases its contents.

## 2. Format and populate both partitions

```sh
LOOP=$(sudo losetup --find --show --partscan promptos-test-disk.img)
sudo mkfs.fat -F 32 -n SYSTEM "${LOOP}p1"
sudo mkfs.fat -F 32 -n DATA "${LOOP}p2"
mkdir -p /tmp/promptos-system /tmp/promptos-data
sudo mount "${LOOP}p1" /tmp/promptos-system
sudo mount "${LOOP}p2" /tmp/promptos-data
printf 'Hello from SYSTEM FAT32!\n' | sudo tee /tmp/promptos-system/PROMPTOS.TXT >/dev/null
printf 'Hello from DATA FAT32!\n' | sudo tee /tmp/promptos-data/DATA.TXT >/dev/null
sync
sudo umount /tmp/promptos-system /tmp/promptos-data
sudo losetup -d "$LOOP"
```

## 3. Run without recreating the disk

```sh
make run
```

The `run` target intentionally does not depend on `disk`, so it will not
replace the formatted image. If the image does not exist, `make run` stops and
asks you to run `make disk` explicitly.

The serial output should show the root files and a line like
`FAT32 file read promptos.txt: ... preview: Hello from SYSTEM FAT32!`.

## Important

Do not run `make clean` or `make disk` after formatting and before the test:
`make clean` removes the image, while `make disk` creates a new blank one.
