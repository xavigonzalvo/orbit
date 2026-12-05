# Orbit

Orbit is an ARM64 Linux guest that boots into a custom windowed desktop. The desktop and built-in apps are drawn in C at the virtual display’s pixel resolution. Orbit requests a 1920 × 1200 mode and uses FreeType for anti-aliased text. Open Files, Notes, System, and Terminal from the desktop or launcher. Use the taskbar to switch between open apps. Drag a title bar to move a window and drag its lower-right corner to resize it. Use the title bar controls to minimize, maximize, or close the window. Select a minimized app in the taskbar to restore it.

Files browses the guest’s filesystem and previews plain text files, including `/home/orbit/Documents/Welcome.txt`. Press F5 in Files to refresh the current directory. Notes is a multiline scratchpad for the current desktop session. System shows details from the running guest. Terminal opens an interactive BusyBox shell inside the VM. Restart and Shut Down are available through the desktop and ask for confirmation.

F10 opens the launcher, Shift+F10 opens the power menu, and Alt+1 through Alt+4 open Files, Notes, System, and Terminal. Alt+Tab cycles through open windows and Alt+F4 closes the focused window. Use Escape to dismiss menus and confirmations.

## Build and run

If your download includes `boot/Image` and `boot/rootfs.cpio.gz`, you can launch it immediately. To build the guest from source, start Docker and run the command below. It downloads the Alpine Linux virtual kernel and its dependencies, compiles the desktop, and assembles the kernel and initramfs in `boot/`. The build requires internet access.

```sh
./guest/build.sh boot
```

Install QEMU with ARM64 system emulation. On macOS, the Homebrew command is `brew install qemu`. From this folder, run:

```sh
./run-qemu.sh
```

The launcher uses QEMU's ARM64 `virt` machine, a virtio display, and virtio input devices. It loads the Linux kernel and compressed root filesystem directly. The guest has no network adapter. Data in the guest's RAM filesystem resets on reboot. The desktop and its Terminal shell run as root inside the guest.

## Boot the live ISO

`orbit-arm64.iso` is an ARM64 UEFI live image for a QEMU `virt` VM. In UTM on Apple Silicon, create a Linux VM with the QEMU backend and choose the ISO as the boot image. Enable UEFI boot, leave Secure Boot disabled, use a VirtIO GPU display, and leave USB input enabled. The desktop starts from RAM and a hard drive is optional.

To boot the ISO with QEMU directly, place it at `outputs/orbit-arm64.iso` and run:

```sh
./run-iso.sh
```

To rebuild it from the guest boot files, start Docker and run:

```sh
./guest/build.sh boot
./guest/iso/build.sh boot outputs/orbit-arm64.iso
```

## Check the VM

With Python 3 and QEMU installed, run:

```sh
python3 checks/smoke.py ./run-qemu.sh
```

The test exercises the desktop through the virtual display and input devices, runs a command in Terminal, and checks that the guest restarts and shuts down.

## Run through Docker on macOS

With Docker Desktop running, the included QEMU container can serve the display locally:

```sh
docker build -t orbit-qemu qemu
docker run --rm -it -p 127.0.0.1:5900:5900 \
  -v "$PWD:/orbit:ro" -w /orbit \
  -e QEMU_DISPLAY=vnc=0.0.0.0:0 orbit-qemu ./run-qemu.sh
```

Open `vnc://127.0.0.1:5900` in Screen Sharing. Shut Down in the guest ends the container.
