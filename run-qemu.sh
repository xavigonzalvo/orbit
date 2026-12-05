#!/bin/sh
set -eu

if [ "${1:-}" = --help ] || [ "${1:-}" = -h ]; then
    cat <<'USAGE'
Usage: ./run-qemu.sh [additional QEMU arguments]

Boots the ARM64 guest in a QEMU window. The boot directory must contain
Image and rootfs.cpio.gz. The guest serial console is printed in this terminal.

Environment overrides:
  QEMU_BIN        QEMU executable (default: qemu-system-aarch64)
  QEMU_BOOT_DIR   Path to guest boot files (default: boot beside this script)
  QEMU_DISPLAY    Display backend (use none for headless testing)
  QEMU_SERIAL     Serial backend (default: stdio)
  QEMU_ACCEL      Accelerator (default: tcg, optionally hvf or kvm)
USAGE
    exit 0
fi

script_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
boot_dir=${QEMU_BOOT_DIR:-"$script_dir/boot"}
qemu=${QEMU_BIN:-qemu-system-aarch64}
accel=${QEMU_ACCEL:-tcg}

if ! command -v "$qemu" >/dev/null 2>&1; then
    printf 'QEMU executable not found: %s\n' "$qemu" >&2
    case $(uname -s) in
        Darwin) printf 'Install QEMU with: brew install qemu\n' >&2 ;;
        *) printf 'Install a QEMU package that includes qemu-system-aarch64.\n' >&2 ;;
    esac
    exit 1
fi

for file in "$boot_dir/Image" "$boot_dir/rootfs.cpio.gz"; do
    if [ ! -s "$file" ]; then
        printf 'Missing guest boot file: %s\n' "$file" >&2
        exit 1
    fi
done

if [ -n "${QEMU_DISPLAY:-}" ]; then
    set -- -display "$QEMU_DISPLAY" "$@"
fi

exec "$qemu" \
    -machine virt -accel "$accel" -cpu max -smp 2 -m 512M \
    -kernel "$boot_dir/Image" -initrd "$boot_dir/rootfs.cpio.gz" \
    -append 'console=ttyAMA0 quiet loglevel=3 vt.global_cursor_default=0 video=Virtual-1:1920x1200' \
    -device virtio-gpu-pci,xres=1920,yres=1200 \
    -device virtio-keyboard-pci \
    -device virtio-mouse-pci \
    -nic none -monitor none -serial "${QEMU_SERIAL:-stdio}" \
    "$@"
