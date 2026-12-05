#!/usr/bin/env python3
"""Exercise the virtual display, keyboard, pointer, reboot and shutdown."""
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

    def key(self, name):
        self.call("send-key", keys=[{"type": "qcode", "data": name}])
        time.sleep(0.25)

    def pointer(self, x, y):
        self.call("input-send-event", events=[
            {"type": "rel", "data": {"axis": "x", "value": x}},
            {"type": "rel", "data": {"axis": "y", "value": y}},
        ])
        time.sleep(0.2)

    def click(self):
        for down in (True, False):
            self.call("input-send-event", events=[
                {"type": "btn", "data": {"button": "left", "down": down}},
            ])
            time.sleep(0.15)


def ppm(path):
    magic, dimensions, depth, pixels = path.read_bytes().split(b"\n", 3)
    if magic != b"P6" or depth != b"255":
        raise ValueError("Unexpected QEMU display format")
    width, height = map(int, dimensions.split())
    if len(pixels) != width * height * 3:
        raise ValueError("Incomplete QEMU display dump")
    return width, height, pixels


def stage(shot):
    width, height, _ = shot
    stage_width = min(width, height * 4 // 3)
    stage_height = min(height, width * 3 // 4)
    return (width - stage_width) // 2, (height - stage_height) // 2, stage_width, stage_height


def color(shot, x, y):
    left, top, width, height = stage(shot)
    position = ((top + y * height // 480) * shot[0] + left + x * width // 640) * 3
    return shot[2][position:position + 3].hex()


def run(qmp, scratch, timeout, screenshot):
    frame_path = scratch / "frame.ppm"

    def frame():
        qmp.call("screendump", filename=str(frame_path))
        return ppm(frame_path)

    def wait_for(predicate, description, grace=timeout):
        deadline = time.monotonic() + grace
        previous_error = None
        while time.monotonic() < deadline:
            try:
                current = frame()
                if predicate(current):
                    return current
            except (ValueError, RuntimeError) as error:
                previous_error = error
            time.sleep(0.25)
        raise AssertionError(f"Timed out waiting for {description}: {previous_error}")

    def home_focused(shot):
        return color(shot, 80, 180) == "244943"

    def restart_focused(shot):
        return color(shot, 80, 250) == "244943"

    def confirmation(shot):
        return color(shot, 80, 300) == "244943"

    qmp.read()
    qmp.call("qmp_capabilities")
    home = wait_for(home_focused, "the Orbit home screen")
    if screenshot:
        screenshot.write_bytes(frame_path.read_bytes())
    qmp.key("ret")
    wait_for(lambda shot: color(shot, 80, 345) == "244943", "System Info")
    qmp.key("esc")
    wait_for(home_focused, "home after Escape")
    print("Boot and System Info keyboard flow passed", flush=True)

    _, _, _, stage_height = stage(home)
    qmp.pointer(0, -(40 * stage_height // 480))
    qmp.click()
    wait_for(lambda shot: color(shot, 80, 345) == "244943", "System Info after pointer click")
    qmp.key("esc")
    wait_for(home_focused, "home after pointer test")
    print("Pointer flow passed", flush=True)

    qmp.key("tab")
    wait_for(restart_focused, "focus on Restart")
    qmp.key("ret")
    wait_for(confirmation, "restart confirmation")
    qmp.key("esc")
    wait_for(restart_focused, "home after cancelling Restart")
    qmp.key("ret")
    qmp.key("tab")
    qmp.key("ret")
    wait_for(lambda shot: home_focused(shot) and any(e["event"] == "RESET" for e in qmp.events),
             "QEMU reset and return to the home screen")
    print("Restart confirmation, cancellation and reboot passed", flush=True)

    qmp.key("tab")
    qmp.key("tab")
    wait_for(lambda shot: color(shot, 80, 320) == "244943", "focus on Shut Down")
    qmp.key("ret")
    wait_for(confirmation, "shutdown confirmation")
    qmp.key("tab")
    qmp.key("ret")
    assert qmp.process.wait(timeout=30) == 0, "QEMU exited unsuccessfully"
    print("Guest shutdown passed", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--screenshot", type=Path, help="Save the booted home screen as a PPM file")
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
