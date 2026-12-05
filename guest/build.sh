#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: $0 PATH_TO_BOOT_DIRECTORY" >&2
    exit 2
fi

guest_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
ui_dir=$(CDPATH='' cd -- "$guest_dir/../ui" && pwd)
mkdir -p -- "$1"
boot_dir=$(CDPATH='' cd -- "$1" && pwd)
image=orbit-arm64-builder:alpine-3.23

docker build --platform linux/arm64 -t "$image" "$guest_dir"
docker run --rm --platform linux/arm64 \
    --volume "$ui_dir:/orbit-ui:ro" \
    --volume "$boot_dir:/boot-output" \
    "$image"
