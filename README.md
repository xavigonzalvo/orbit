# Orbit

Orbit is a small ARM64 Linux guest that boots directly into a custom full-screen UI. C code in `ui/` draws the interface and reads keyboard and mouse input. The home screen opens System Info and offers Restart and Shut Down with confirmation. System Info reads the running guest's build, uptime, and memory information.

## Run

Install QEMU with ARM64 system emulation. On macOS, the Homebrew command is `brew install qemu`. From this folder, run:

```sh
./run-qemu.sh
```

Use the mouse, or use Tab to move focus and Enter to activate the focused control. Escape returns to the home screen or cancels a confirmation.

The launcher uses QEMU's ARM64 `virt` machine, a virtio display, and virtio input devices. It loads the Linux kernel and compressed root filesystem directly. The guest has no network adapter. Its root filesystem lives in RAM and starts fresh after each reboot. The UI runs as root inside the guest so it can call BusyBox reboot and poweroff.

## Rebuild

Start Docker and run:

```sh
./guest/build.sh boot
```

The builder downloads the Alpine Linux virtual kernel and its dependencies, compiles the C interface, and assembles the kernel and initramfs in `boot/`. The build requires internet access.

## Check the VM

With Python 3 and QEMU installed, run:

```sh
python3 checks/smoke.py ./run-qemu.sh
```

The check boots QEMU headlessly, reads the virtual display, sends keyboard and mouse events, and confirms that the guest restarts and shuts down.

## Run through Docker on macOS

With Docker Desktop running, the included QEMU container can serve the display locally:

```sh
docker build -t orbit-qemu qemu
docker run --rm -it -p 127.0.0.1:5900:5900 \
  -v "$PWD:/orbit:ro" -w /orbit \
  -e QEMU_DISPLAY=vnc=0.0.0.0:0 orbit-qemu ./run-qemu.sh
```

Open `vnc://127.0.0.1:5900` in Screen Sharing. Shut Down in the guest ends the container.
