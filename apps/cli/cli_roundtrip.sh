#!/bin/sh
# CLI round-trip: video -> .csi2 -> decode must be error-free; a corrupted file must fail.
set -eu
CLI="$1"
DIR=$(mktemp -d)
trap 'rm -r "$DIR"' EXIT

ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=160x90:rate=30 -frames:v 5 -pix_fmt yuv420p "$DIR/clip.mp4"
"$CLI" encode -i "$DIR/clip.mp4" -o "$DIR/clip.csi2" --format raw10 --size 160x90 --line-sync
"$CLI" decode -i "$DIR/clip.csi2" -o "$DIR/out.raw" --format raw10 --size 160x90
test "$(wc -c < "$DIR/out.raw")" -eq $((160 * 90 * 2 * 5))

# Flip one payload byte: decode must report errors (exit 1).
printf '\377' | dd of="$DIR/clip.csi2" bs=1 seek=200 conv=notrunc 2>/dev/null
if "$CLI" decode -i "$DIR/clip.csi2" -o - --format raw10 --size 160x90 >/dev/null; then
    echo "corrupted stream decoded without errors" >&2
    exit 1
fi
echo "cli round-trip OK"
