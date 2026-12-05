#!/bin/sh
set -eu

script_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
qemu=${QEMU_BIN:-qemu-system-aarch64}
iso=${QEMU_ISO:-"$script_dir/outputs/orbit-arm64.iso"}
if [ ! -s "$iso" ]; then
    printf 'Missing Orbit ISO: %s\n' "$iso" >&2
    exit 1
fi
if [ -n "${QEMU_DISPLAY:-}" ]; then
    set -- -display "$QEMU_DISPLAY" "$@"
fi
case ${QEMU_INPUT:-virtio} in
    virtio) set -- -device virtio-keyboard-pci -device virtio-mouse-pci "$@" ;;
    usb) set -- -device qemu-xhci -device usb-kbd -device usb-mouse "$@" ;;
    tablet) set -- -device qemu-xhci -device usb-kbd -device usb-tablet "$@" ;;
    *) printf 'QEMU_INPUT must be virtio, usb, or tablet.\n' >&2; exit 2 ;;
esac
iso=$(printf '%s' "$iso" | sed 's/,/,,/g')
exec "$qemu" \
    -machine virt -accel "${QEMU_ACCEL:-tcg}" -cpu max -smp 2 -m 512M \
    -bios "${QEMU_EFI:-edk2-aarch64-code.fd}" \
    -device virtio-scsi-pci -drive "if=none,id=orbitcd,media=cdrom,readonly=on,format=raw,file=$iso" \
    -device scsi-cd,drive=orbitcd,bootindex=1 \
    -device virtio-gpu-pci,xres=1920,yres=1200 \
    -nic none -monitor none -serial "${QEMU_SERIAL:-stdio}" \
    "$@"
