#!/bin/sh
# Builds secureboot/promptosx64.efi: standalone GRUB + kernel + GPG signatures,
# then signed for UEFI Secure Boot. Run as your normal user, from the project root.
set -eu
KEY="${GPG_KEY:-D8489BD3A9A44A701D4A7A47EA2612375287BE38}"
OUT=secureboot/promptosx64.efi
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

make isodir/boot/kernel.bin
cat > "$T/grub.cfg" << 'CFG'
set gfxpayload=1920x1080x32,1024x768x32,auto
multiboot /boot/kernel.bin $grub_platform
boot
CFG
cp isodir/boot/kernel.bin "$T/kernel.bin"
gpg --export "$KEY" > "$T/pub.gpg"
for f in grub.cfg kernel.bin; do gpg --default-key "$KEY" --detach-sign "$T/$f"; done

# every module must be preloaded: lockdown refuses unsigned ones
grub-mkstandalone -O x86_64-efi --disable-shim-lock --pubkey="$T/pub.gpg" \
  $([ -f /usr/share/grub/sbat.csv ] && echo --sbat=/usr/share/grub/sbat.csv) \
  --modules="multiboot all_video efi_gop gcry_sha256 gcry_sha512 gcry_rsa pgp normal configfile echo" \
  -o "$OUT" \
  "boot/grub/grub.cfg=$T/grub.cfg" "boot/grub/grub.cfg.sig=$T/grub.cfg.sig" \
  "boot/kernel.bin=$T/kernel.bin" "boot/kernel.bin.sig=$T/kernel.bin.sig"

${SIGN:-sudo sbctl sign} "$OUT"
echo "OK: $OUT"
