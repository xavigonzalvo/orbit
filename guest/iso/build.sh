#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    printf 'Usage: %s BOOT_DIRECTORY ISO_PATH\n' "$0" >&2
    exit 2
fi

iso_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
boot_dir=$(CDPATH='' cd -- "$1" && pwd)
output_name=$(basename -- "$2")
mkdir -p -- "$(dirname -- "$2")"
output_dir=$(CDPATH='' cd -- "$(dirname -- "$2")" && pwd)
for file in Image rootfs.cpio.gz; do
    if [ ! -s "$boot_dir/$file" ]; then
        printf 'Missing guest boot file: %s\n' "$boot_dir/$file" >&2
        exit 1
    fi
done

image=orbit-iso-builder:bookworm
docker build --platform linux/arm64 -t "$image" "$iso_dir"
docker run --rm --platform linux/arm64 \
    --mount "type=bind,source=$boot_dir,target=/boot-input,readonly" \
    --mount "type=bind,source=$iso_dir,target=/iso-config,readonly" \
    --mount "type=bind,source=$output_dir,target=/iso-output" \
    "$image" sh -eu -c '
        mkdir -p /stage/boot/grub /stage/orbit
        cp /iso-config/grub.cfg /stage/boot/grub/
        cp /boot-input/Image /boot-input/rootfs.cpio.gz /stage/orbit/
        grub-mkrescue -d /usr/lib/grub/arm64-efi -o /orbit.iso /stage -- -volid ORBIT_LIVE
        cp /orbit.iso "/iso-output/$1"
    ' sh "$output_name"
