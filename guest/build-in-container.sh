#!/bin/sh
set -eu

scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
cd "$scratch"
# Fetch the signed kernel APK and extract it without running Alpine's boot hooks.
apk fetch linux-virt
apk verify linux-virt-*.apk
mkdir kernel
tar -xf linux-virt-*.apk -C kernel
kernel_source=$(find kernel/boot -maxdepth 1 -type f -name vmlinuz-virt)
test -n "$kernel_source"
if gzip -t "$kernel_source" 2>/dev/null; then
    gzip -dc "$kernel_source" > Image
elif [ "$(od -An -tx1 -j4 -N4 "$kernel_source" | tr -d ' \n')" = 7a696d67 ]; then
    # Alpine wraps its compressed kernel in Linux's EFI zboot header.
    encoding=$(dd if="$kernel_source" bs=1 skip=24 count=4 2>/dev/null)
    test "$encoding" = gzip
    payload_offset=$(od -An -tu4 -j8 -N4 "$kernel_source")
    payload_size=$(od -An -tu4 -j12 -N4 "$kernel_source")
    tail -c "+$((payload_offset + 1))" "$kernel_source" |
        head -c "$((payload_size))" | gzip -dc > Image
else
    cp "$kernel_source" Image
fi
# An uncompressed arm64 boot Image has the ARM64 magic at offset 0x38.
test "$(od -An -tx1 -j56 -N4 Image | tr -d ' \n')" = 41524d64

module_dir=$(find kernel -type d -name '*-virt' -path '*/lib/modules/*')
test -n "$module_dir"
release=${module_dir##*/}
# kmod looks below /lib/modules while the APK can use Alpine's /usr merge.
mkdir -p kernel/lib/modules
if [ "$module_dir" != "kernel/lib/modules/$release" ]; then
    ln -s "../../usr/lib/modules/$release" "kernel/lib/modules/$release"
fi
if [ -L "$module_dir/vmlinuz" ] && [ ! -e "$module_dir/vmlinuz" ]; then
    # The APK's kernel link targets the guest boot directory.
    rm "$module_dir/vmlinuz"
fi
depmod -b "$scratch/kernel" "$release"

mkdir -p root/bin root/sbin root/etc root/dev root/proc root/sys root/lib/modules root/usr/bin root/usr/share/orbit
mkdir -p root/home/orbit/Documents
cat > root/home/orbit/Documents/Welcome.txt <<'WELCOME'
Welcome to Orbit.

Drag a title bar to move a window. Drag its lower-right
corner to resize it. Open or restore apps from the
taskbar, and open the power menu to restart or shut down.

Notes is available for a quick draft during this session.
WELCOME
cp /bin/busybox.static root/bin/busybox
for applet in sh mount insmod sleep \
    cat clear cp date df du echo env find grep head id less ls mkdir mv ps pwd \
    rm sort tail touch uname vi wc; do
    ln -s busybox "root/bin/$applet"
done
for applet in init reboot poweroff; do
    ln -s ../bin/busybox "root/sbin/$applet"
done
install -m 0755 /usr/local/share/orbit/init root/init
install -m 0755 /usr/local/share/orbit/start-ui root/usr/bin/start-ui
install -m 0644 /usr/local/share/orbit/inittab root/etc/inittab

for module in virtio_gpu virtio_input evdev xhci_pci usbhid hid_generic; do
    modprobe -d "$scratch/kernel" -S "$release" --show-depends "$module"
done > module-dependencies
awk '/^insmod / && !seen[$2]++ { print $2 }' module-dependencies > module-files
while IFS= read -r source; do
    filename=${source##*/}
    name=${filename%%.ko*}.ko
    case "$filename" in
        *.ko) cp "$source" "root/lib/modules/$name" ;;
        *.ko.gz) gzip -dc "$source" > "root/lib/modules/$name" ;;
        *.ko.xz) xz -dc "$source" > "root/lib/modules/$name" ;;
        *.ko.zst) zstd -qdc "$source" > "root/lib/modules/$name" ;;
        *) echo "Unsupported module format: $source" >&2; exit 1 ;;
    esac
    echo "/lib/modules/$name"
done < module-files > root/etc/orbit-modules

cp -R /orbit-ui ui
make -C ui clean
make -C ui CFLAGS="-O2 -Wall -Wextra" LDFLAGS="-static" PKG_CONFIG_FLAGS="--static"
install -m 0755 ui/orbit-ui root/usr/bin/orbit-ui
install -m 0644 /usr/share/fonts/dejavu/DejaVuSansMono.ttf root/usr/share/orbit/
install -m 0644 /usr/local/share/orbit/licenses/* root/usr/share/orbit/

# Linux opens this node before /init can mount devtmpfs.
mknod -m 0600 root/dev/console c 5 1
(
    cd root
    find . | LC_ALL=C sort | cpio -o --format=newc --owner=0:0
) | gzip -n > rootfs.cpio.gz

install -m 0644 Image rootfs.cpio.gz /boot-output/
