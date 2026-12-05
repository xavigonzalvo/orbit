#!/usr/bin/env python3
"""Exercise the Orbit desktop against a booted QEMU guest."""
import argparse
import json
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time


class Qmp:
    def __init__(self, process):
        self.process = process
        self.pending = bytearray()
        self.events = []

    def read(self, timeout=10):
        deadline = time.monotonic() + timeout
        while b"\n" not in self.pending:
            remaining = max(0, deadline - time.monotonic())
            if not select.select([self.process.stdout], [], [], remaining)[0]:
                raise TimeoutError("Timed out waiting for QEMU")
            chunk = os.read(self.process.stdout.fileno(), 65536)
            if not chunk:
                raise RuntimeError("QEMU closed the monitor")
            self.pending.extend(chunk)
        line, _, self.pending = self.pending.partition(b"\n")
        return json.loads(line)

    def call(self, command, **arguments):
        message = {"execute": command, "arguments": arguments}
        self.process.stdin.write(json.dumps(message).encode() + b"\n")
        self.process.stdin.flush()
        while True:
            reply = self.read()
            if "event" in reply:
                self.events.append(reply)
            elif "error" in reply:
                raise RuntimeError(str(reply["error"]))
            else:
                return reply["return"]

    def key(self, *names):
        self.call("send-key", keys=[{"type": "qcode", "data": name} for name in names])
        time.sleep(0.2)

    def pointer(self, x, y):
        self.call("input-send-event", events=[
            {"type": "rel", "data": {"axis": "x", "value": x}},
            {"type": "rel", "data": {"axis": "y", "value": y}},
        ])
        time.sleep(0.2)

    def button(self, down):
        self.call("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}},
        ])
        time.sleep(0.15)

    def click(self):
        self.button(True)
        self.button(False)


def ppm(path):
    magic, dimensions, depth, pixels = path.read_bytes().split(b"\n", 3)
    if magic != b"P6" or depth != b"255":
        raise ValueError("Unexpected QEMU display format")
    width, height = map(int, dimensions.split())
    if len(pixels) != width * height * 3:
        raise ValueError("Incomplete QEMU display dump")
    return width, height, pixels


# Logical resolution of the Orbit desktop.
WIDTH, HEIGHT = 960, 600


class Display:
    def __init__(self, shot):
        self.width, self.height, self.pixels = shot
        self.stage_width = self.width
        self.stage_height = self.width * HEIGHT // WIDTH
        if self.stage_height > self.height:
            self.stage_height = self.height
            self.stage_width = self.height * WIDTH // HEIGHT
        self.left = (self.width - self.stage_width) // 2
        self.top = (self.height - self.stage_height) // 2

    def position(self, x, y):
        # Round up because the guest renderer rounds down when it samples a logical pixel.
        return (self.left + (x * self.stage_width + WIDTH - 1) // WIDTH,
                self.top + (y * self.stage_height + HEIGHT - 1) // HEIGHT)

    def color(self, x, y):
        px, py = self.position(x, y)
        start = (py * self.width + px) * 3
        return self.pixels[start:start + 3].hex()

    def region(self, x, y, w, h):
        x0, y0 = self.position(x, y)
        x1, y1 = self.position(x + w, y + h)
        return b"".join(
            self.pixels[(py * self.width + x0) * 3:(py * self.width + x1) * 3]
            for py in range(y0, y1)
        )


class Pointer:
    def __init__(self, qmp, display):
        self.qmp = qmp
        self.display = display
        self.x, self.y = display.width // 2, display.height // 2

    def move_to(self, x, y):
        target_x, target_y = self.display.position(x, y)
        while (self.x, self.y) != (target_x, target_y):
            dx = max(-120, min(120, target_x - self.x))
            dy = max(-120, min(120, target_y - self.y))
            self.qmp.pointer(dx, dy)
            self.x += dx
            self.y += dy

    def click(self, x, y):
        self.move_to(x, y)
        self.qmp.click()

    def drag(self, x1, y1, x2, y2):
        self.move_to(x1, y1)
        self.qmp.button(True)
        try:
            self.move_to(x2, y2)
        finally:
            self.qmp.button(False)


def run(qmp, scratch, timeout, screenshot):
    frame_path = scratch / "frame.ppm"

    def wait_for(predicate, description, grace=8):
        deadline = time.monotonic() + grace
        previous_error = None
        while time.monotonic() < deadline:
            try:
                qmp.call("screendump", filename=str(frame_path))
                display = Display(ppm(frame_path))
                if predicate(display):
                    return display
            except (ValueError, RuntimeError) as error:
                previous_error = error
            time.sleep(0.25)
        details = f": {previous_error}" if previous_error else ""
        raise AssertionError(f"Timed out waiting for {description}{details}")

    active_title = "edf1f8"
    inactive_title = "dce4f0"

    def files_open(display):
        return display.color(121, 169) == "5595e8" and display.color(835, 574) == "161d31"

    def notes_open(display):
        return display.color(361, 217) == "42b7a5"

    def system_open(display):
        return display.color(287, 203) == "916cf2"

    def power_menu(display):
        return display.color(752, 423) == "1b2338"

    def click_power(pointer, action_y):
        pointer.click(911, 564)
        wait_for(power_menu, "the power menu")
        pointer.click(840, action_y)

    qmp.read()
    qmp.call("qmp_capabilities")
    desktop = wait_for(files_open, "the desktop with Files open", timeout)
    if screenshot:
        screenshot.write_bytes(frame_path.read_bytes())
    pointer = Pointer(qmp, desktop)

    # Files shows the running guest's root directory at startup.
    breadcrumb = (173, 202, 40, 7)
    root_path = desktop.region(*breadcrumb)
    qmp.key("down")
    qmp.key("ret")
    wait_for(lambda display: display.region(*breadcrumb) != root_path, "a folder open in Files")
    qmp.key("backspace")
    wait_for(lambda display: display.region(*breadcrumb) == root_path, "Files back at the root")
    qmp.key("f10")
    wait_for(lambda display: display.color(17, 343) == "1b2338", "the keyboard launcher")
    qmp.key("esc")
    wait_for(lambda display: display.color(17, 343) != "1b2338", "the launcher dismissed")
    print("Desktop boot, Files navigation and launcher passed", flush=True)

    qmp.key("alt", "2")
    wait_for(
        lambda display: notes_open(display) and display.color(300, 127) == inactive_title,
        "Notes in front of Files",
    )
    editor = (370, 253, 65, 7)
    qmp.key("shift", "h")
    for key in ("e", "l", "l", "o", "spc", "o", "r", "b", "i", "t"):
        qmp.key(key)
    wait_for(lambda display: bytes.fromhex("202b42") in display.region(*editor),
             "Notes text after keyboard input")
    if screenshot:
        screenshot.with_name(f"{screenshot.stem}-windows.ppm").write_bytes(frame_path.read_bytes())

    pointer.click(270, 120)
    wait_for(lambda display: not notes_open(display) and display.color(300, 127) == active_title,
             "Files raised over the Notes editor")
    pointer.drag(270, 120, 310, 96)
    wait_for(lambda display: display.color(340, 103) == active_title and
             display.color(120, 120) != desktop.color(120, 120), "Files title bar moved by dragging")
    print("Window overlap, pointer focus, drag and Notes typing passed", flush=True)

    pointer.click(656, 99)
    wait_for(lambda display: display.color(300, 35) == active_title, "Files maximized")
    pointer.click(884, 31)
    wait_for(lambda display: display.color(340, 103) == active_title and
             display.color(300, 35) != active_title, "Files restored")

    pointer.drag(714, 434, 774, 472)
    wait_for(lambda display: display.color(745, 88) == active_title and
             display.color(200, 464) != desktop.color(200, 464), "Files expanded by its resize grip")

    pointer.click(684, 99)
    wait_for(notes_open, "Files minimized to reveal Notes")
    pointer.click(180, 564)
    wait_for(lambda display: not notes_open(display), "Files restored from its task button")
    pointer.click(748, 99)
    wait_for(notes_open, "Files closed")
    qmp.key("alt", "3")
    wait_for(system_open, "System Info opened from its keyboard shortcut")
    print("Maximize, restore, resize, taskbar minimize, close and System Info passed", flush=True)

    # Match the shell output to the text that was typed after "orbit% echo ".
    terminal_x, terminal_y = 263, 216
    greeting = "orbit terminal"

    def terminal_mask(display, column, row, count):
        x = terminal_x + 20 + column * 6
        y = terminal_y + 51 + row * 12
        # Sample native pixels. Grayscale glyph edges blend with the background.
        rgb = display.region(x, y, count * 6, 12)
        return tuple(red >= 125 for red in rgb[0::3])

    qmp.key("alt", "4")
    wait_for(lambda display: display.color(terminal_x + 16, terminal_y + 25) == "69d0b0" and
             any(terminal_mask(display, 0, 0, 7)), "the Terminal window and guest shell prompt")
    for character in "echo " + greeting:
        qmp.key("spc" if character == " " else character)
    typed = wait_for(lambda display: any(terminal_mask(display, 12, 0, 1)) and
                     any(terminal_mask(display, 11 + len(greeting), 0, 1)) and
                     not any(terminal_mask(display, 0, 1, len(greeting))),
                     "the complete command before execution")
    expected_output = terminal_mask(typed, 12, 0, len(greeting))
    qmp.key("ret")
    wait_for(lambda display: terminal_mask(display, 0, 1, len(greeting)) == expected_output and
             any(terminal_mask(display, 0, 2, 7)), "the echo output and next guest shell prompt")
    if screenshot:
        screenshot.with_name(f"{screenshot.stem}-terminal.ppm").write_bytes(frame_path.read_bytes())
    qmp.key("alt", "1")
    wait_for(lambda display: files_open(display) and display.color(300, 127) == active_title,
             "Files reopened at the root")
    qmp.key("home")
    for _ in range(3):
        qmp.key("down")
    qmp.key("ret")  # /home
    qmp.key("home")
    qmp.key("ret")  # /home/orbit
    qmp.key("home")  # Select Documents and preserve the selection on refresh.
    selected = (300, 249)
    file_name = (151, 274, 6, 7)

    def documents_selected(display):
        return display.color(*selected) == "e7f1fe"

    cached = wait_for(documents_selected, "Documents selected in the Files listing")
    empty_file_row = cached.region(*file_name)

    qmp.key("alt", "4")
    wait_for(lambda display: any(terminal_mask(display, 0, 2, 7)),
             "the previous shell prompt after switching windows")
    for character in "touch a":
        qmp.key("spc" if character == " " else character)
    qmp.key("ret")
    wait_for(lambda display: any(terminal_mask(display, 0, 3, 7)),
             "the shell prompt after creating a file")

    qmp.key("alt", "1")
    wait_for(lambda display: documents_selected(display) and
             display.region(*file_name) == empty_file_row, "the cached listing before refresh")
    qmp.key("f5")
    wait_for(lambda display: documents_selected(display) and
             display.region(*file_name) != empty_file_row, "the new file with Documents still selected")
    qmp.key("alt", "f4")
    qmp.key("alt", "4")
    qmp.key("alt", "f4")
    wait_for(system_open, "System Info revealed by closing Terminal")
    print("Terminal shell, Files refresh and window close passed", flush=True)

    def restart_dialog(display):
        return display.color(580, 335) == "254771"

    click_power(pointer, 450)
    wait_for(restart_dialog, "the Restart confirmation")
    qmp.key("esc")
    wait_for(lambda display: system_open(display) and not restart_dialog(display),
             "the desktop after cancelling Restart")
    click_power(pointer, 450)
    wait_for(restart_dialog, "the Restart confirmation before accepting it")
    pointer.click(605, 345)
    desktop = wait_for(
        lambda display: files_open(display) and any(event["event"] == "RESET" for event in qmp.events),
        "the default desktop after a guest reset",
        timeout,
    )
    print("Restart confirmation, cancellation and reboot passed", flush=True)

    pointer = Pointer(qmp, desktop)
    click_power(pointer, 489)
    wait_for(lambda display: display.color(580, 335) == "a13f54", "the Shut Down confirmation")
    pointer.click(605, 345)
    assert qmp.process.wait(timeout=30) == 0, "QEMU exited unsuccessfully"
    print("Guest shutdown passed", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--screenshot", type=Path, help="Save boot, overlapping-window and Terminal PPM screenshots")
    parser.add_argument("launcher", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="qemu-smoke-") as directory:
        scratch = Path(directory)
        serial = scratch / "serial.log"
        environment = {**os.environ, "QEMU_DISPLAY": "none", "QEMU_SERIAL": f"file:{serial}"}
        with subprocess.Popen([str(args.launcher.resolve()), "-qmp", "stdio"],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              env=environment) as process:
            try:
                run(Qmp(process), scratch, args.timeout, args.screenshot)
            except Exception:
                if serial.exists():
                    print(serial.read_text(errors="replace")[-6000:], flush=True)
                raise
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()


if __name__ == "__main__":
    main()
