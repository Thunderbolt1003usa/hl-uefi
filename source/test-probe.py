"""Launch the diagnostic from UEFI Shell and exercise USB input through QMP."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import time
from contextlib import contextmanager


HERE = Path(__file__).resolve().parent


class Qmp:
    def __init__(self, connection: socket.socket):
        self.stream = connection.makefile("rwb")
        hello = self.read()
        if "QMP" not in hello:
            raise RuntimeError(f"Invalid QMP greeting: {hello}")
        self.call("qmp_capabilities")

    def read(self):
        line = self.stream.readline()
        if not line:
            raise RuntimeError("QEMU closed the QMP connection")
        return json.loads(line)

    def call(self, command, **arguments):
        body = {"execute": command, "arguments": arguments}
        self.stream.write(json.dumps(body).encode("ascii") + b"\n")
        self.stream.flush()
        while True:
            response = self.read()
            if "error" in response:
                raise RuntimeError(f"{command}: {response['error']}")
            if "return" in response:
                return response["return"]


def qkey(name, down):
    return {"type": "key", "data": {"key": {"type": "qcode", "data": name}, "down": down}}


def qbutton(name, down):
    return {"type": "btn", "data": {"button": name, "down": down}}


def qmove(axis, value):
    return {"type": "rel", "data": {"axis": axis, "value": value}}


def latest_journal(disk: Path) -> str:
    files = sorted((disk / "logs").glob("*.log"))
    return files[-1].read_text(encoding="ascii", errors="replace") if files else ""


def wait_for(needle, disk, process, limit=35):
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline and process.poll() is None:
        if needle in latest_journal(disk):
            return
        time.sleep(0.1)
    raise RuntimeError(f"Guest did not log {needle!r}")


@contextmanager
def listener():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        sock.listen(1)
        sock.settimeout(18)
        yield sock, sock.getsockname()[1]


def wait_for_shell(serial, transcript, limit=38):
    serial.settimeout(0.5)
    deadline = time.monotonic() + limit
    captured = bytearray()
    while time.monotonic() < deadline:
        try:
            received = serial.recv(4096)
        except TimeoutError:
            continue
        if not received:
            break
        captured.extend(received)
        with transcript.open("ab") as file:
            file.write(received)
        plain = re.sub(rb"\x1b\[[=>?]?[0-9;]*[A-Za-z]", b"", captured)
        if re.search(rb"(?:Shell|FS[0-9]+:\\[^\r\n>]*)>\s*$", plain, re.I):
            return plain
    raise RuntimeError(f"OVMF never returned a UEFI Shell prompt. See {transcript}")


def test(qemu: Path, shell: Path, probe: Path, bsp: Path, libc_smoke: Path | None):
    test_dir = HERE / "test-runs" / f"probe-{time.time_ns()}"
    volume = test_dir / "fat-volume"
    application = volume / "halflife"
    (application / "logs").mkdir(parents=True)
    shutil.copyfile(probe, application / "probe.efi")
    if libc_smoke is not None:
        shutil.copyfile(libc_smoke, application / "libc-smoke.efi")
    shell_disk = test_dir / "shell-disk"
    shell_boot = shell_disk / "EFI" / "BOOT"
    shell_boot.mkdir(parents=True)
    shutil.copyfile(shell, shell_boot / "BOOTX64.EFI")
    bsp_dest = application / "valve" / "maps" / "c0a0.bsp"
    bsp_dest.parent.mkdir(parents=True)
    shutil.copyfile(bsp, bsp_dest)
    code = qemu.parent / "share" / "edk2-x86_64-code.fd"
    variables = test_dir / "ovmf-vars.fd"
    shutil.copyfile(code.with_name("edk2-i386-vars.fd"), variables)
    stderr = test_dir / "qemu.stderr.log"
    transcript = test_dir / "uefi-shell.log"
    process_environment = os.environ.copy()
    git_bins = Path(os.environ["ProgramFiles"]) / "Git" / "mingw64" / "bin"
    if git_bins.is_dir():
        process_environment["PATH"] = str(git_bins) + os.pathsep + process_environment["PATH"]

    with listener() as (monitor_listener, port), listener() as (serial_listener, serial_port), stderr.open("wb") as errors:
        arguments = [
            str(qemu), "-machine", "q35", "-m", "512", "-display", "none",
            "-nic", "none", "-monitor", "none", "-serial", f"tcp:127.0.0.1:{serial_port},server=off", "-no-reboot",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code.as_posix()}",
            "-drive", f"if=pflash,format=raw,unit=1,file={variables.as_posix()}",
            "-drive", f"if=none,id=shell,format=raw,file=fat:rw:{shell_disk.as_posix()}",
            "-device", "virtio-blk-pci,drive=shell,bootindex=1",
            "-drive", f"if=none,id=stick,format=raw,file=fat:rw:{volume.as_posix()}",
            "-device", "qemu-xhci,id=usb", "-device", "usb-storage,drive=stick,bus=usb.0",
            "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
            "-qmp", f"tcp:127.0.0.1:{port},server=off",
        ]
        with subprocess.Popen(arguments, cwd=qemu.parent, env=process_environment, stderr=errors,
                              stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW) as process:
            try:
                serial, _ = serial_listener.accept()
                connection, _ = monitor_listener.accept()
                with connection, serial:
                    connection.settimeout(5)
                    qmp = Qmp(connection)
                    wait_for_shell(serial, transcript)
                    if latest_journal(application):
                        raise AssertionError("The application started before the Shell command")
                    serial.sendall(b"connect -r\r")
                    wait_for_shell(serial, transcript)
                    serial.sendall(b"map -r\r")
                    mappings = wait_for_shell(serial, transcript)
                    usb = re.search(rb"\b(FS[0-9]+):[^\r\n]*[\r\n]+[^\r\n]*USB\(", mappings, re.I)
                    if usb is None:
                        raise RuntimeError(f"UEFI Shell did not map the USB application volume. See {transcript}")
                    prefix = usb[1].lower() + b":\\halflife\\"
                    if libc_smoke is not None:
                        serial.sendall(prefix + b"libc-smoke.efi\r")
                        output = wait_for_shell(serial, transcript)
                        if b"Welcome to the world of EDK II" not in output:
                            raise RuntimeError(f"The native standard C library did not print its test message. See {transcript}")
                    serial.sendall(prefix + b"probe.efi\r")
                    wait_for("Input test started", application, process)
                    qmp.call("screendump", filename=(test_dir / "probe.ppm").as_posix())
                    qmp.call("input-send-event", events=[qkey("w", True), qkey("d", True)])
                    time.sleep(0.3)
                    qmp.call("input-send-event", events=[qmove("x", 25), qmove("y", -12), qbutton("left", True)])
                    time.sleep(0.3)
                    qmp.call("input-send-event", events=[qbutton("left", False), qkey("d", False)])
                    time.sleep(0.3)
                    qmp.call("input-send-event", events=[qkey("w", False)])
                    time.sleep(0.2)
                    qmp.call("input-send-event", events=[qkey("esc", True), qkey("esc", False)])
                    wait_for("EFI diagnostics shutdown", application, process, limit=8)
                    wait_for_shell(serial, transcript, limit=8)
                    qmp.call("quit")
                    process.wait(timeout=5)
            finally:
                if process.poll() is None:
                    process.kill()

    journal = latest_journal(application)
    expected = ["BSP version=30", "Selected GOP mode", "800x600", "GOP test pattern present status: 0x0",
                "raw keyboard=1 raw mouse=1", "Buffered engine log path verified", "Key usage 0x1a down", "Key usage 0x7 down",
                "Mouse delta x=25 y=-12", "buttons=0x1", "Key usage 0x7 up", "Key usage 0x1a up",
                "Input test ended: Escape", "Restore console GOP mode", "EFI diagnostics shutdown"]
    for line in expected:
        if line not in journal:
            raise AssertionError(f"Missing {line!r} in the log at {application / 'logs'}")
    if not (journal.index("Key usage 0x1a down") < journal.index("Mouse delta x=25 y=-12")
            < journal.index("Key usage 0x1a up")):
        raise AssertionError("Movement key was not held while mouse activity was delivered")
    print(test_dir)
    print(journal.strip())


if __name__ == "__main__":
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument("--qemu", type=Path, default=HERE.parent / "qemu" / "qemu-system-x86_64.exe")
    options.add_argument("--shell", type=Path, default=HERE.parent / "downloads" / "tianocore-shell-x64.efi")
    options.add_argument("--probe", type=Path, default=HERE / "build" / "probe.efi")
    options.add_argument("--bsp", type=Path, required=True, help="Path to c0a0.bsp in the local Steam installation")
    options.add_argument("--libc-smoke", type=Path, help="Optional EDK2 StdLib Main.efi test application")
    parsed = options.parse_args()
    test(parsed.qemu.resolve(strict=True), parsed.shell.resolve(strict=True),
         parsed.probe.resolve(strict=True), parsed.bsp.resolve(strict=True),
         parsed.libc_smoke.resolve(strict=True) if parsed.libc_smoke else None)
