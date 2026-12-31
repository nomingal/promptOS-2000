#!/usr/bin/env bash
set -euo pipefail
IMG="${1:-promptos-test-disk.img}"
export MTOOLS_SKIP_CHECK=1
P1="$IMG@@$((2048*512))"
P2="$IMG@@$(((2048+262144)*512))"
mformat -i "$P1" -F -c 1 -h 255 -s 63 -H 2048 -T 262144 -v SYSTEM ::
mformat -i "$P2" -F -c 1 -h 255 -s 63 -H 264192 -T 260096 -v DATA ::
mmd -i "$P1" ::DOCS
mmd -i "$P2" ::PROJECTS
echo "Hello from promptOS 2000 SYSTEM volume!" | mcopy -i "$P1" - ::README.TXT
echo "This file was read from FAT32." | mcopy -i "$P1" - ::DOCS/TEST.TXT
echo "Hello from the DATA volume!" | mcopy -i "$P2" - ::DATA.TXT
echo "Test disk ready."
