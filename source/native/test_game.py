"""Run halflife.efi from OVMF's UEFI Shell on a workspace-only virtual USB disk."""

from __future__ import annotations

import argparse
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fat16 import Fat16


PROJECT = Path(__file__).resolve().parents[1]
WORK = PROJECT.parent
spec = importlib.util.spec_from_file_location("shell_test", PROJECT / "test-probe.py")
shell_test = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shell_test)


def omit_optional_data(directory: str, names: list[str]):
    folder = Path(directory)
    if folder.name == "valve":
        return {name for name in names if name.lower() in {"media", "overviews", "controller_configs"}}
    if folder.name == "maps" and folder.parent.name == "valve":
        return {name for name in names if not re.match(r"[ct]\d[a-z]\d", name, re.I)}
    return set()


def sync_journal(image, app):
    with image.open("rb") as raw:
        journal = Fat16(raw).journal()
    if journal:
        (app / "logs/qemu-captured.log").write_bytes(journal)
    return journal.decode("ascii", errors="replace")


def wait_for_game(needle, image, app, vm, limit):
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline and vm.poll() is None:
        if needle in sync_journal(image, app):
            return
        time.sleep(0.2)
    raise RuntimeError(f"Guest did not log {needle!r}")


def wait_for_gameplay_frame(qmp, path, vm):
    deadline = time.monotonic() + 55
    # The software renderer quantizes the Ukrainian flag to these two RGB colors.
    blue = bytes((0, 85, 181)) * 18
    yellow = bytes((255, 215, 0)) * 18
    while time.monotonic() < deadline and vm.poll() is None:
        qmp.call("screendump", filename=path.as_posix())
        _, sizes, _, rgb = path.read_bytes().split(b"\n", 3)
        width, height = map(int, sizes.split())
        hud = rgb[width * (height - 50) * 3:]
        if blue in hud and yellow in hud:
            return
        time.sleep(0.5)
    raise RuntimeError("The game never drew its HUD during the playtest")


def test(game: Path, data: Path, shell: Path, qemu: Path, smoke: bool, stock: bool, console_input: bool, hid_report: bool, gauss: bool):
    run = PROJECT / "test-runs" / f"game-{time.time_ns()}"
    disk = run / "fat-volume"
    app = disk / "halflife"
    (app / "logs").mkdir(parents=True)
    shutil.copyfile(game, app / "halflife.efi")
    # QEMU's directory-backed FAT16 disk has a fixed capacity. The native port
    # uses the stock campaign files, WAV metadata, and the standard models.
    shutil.copytree(data / "valve", app / "valve", ignore=omit_optional_data)
    if stock:
        (app / "valve/extras.pk3").unlink(missing_ok=True)
    if smoke:
        weapon = "weapon_gauss" if gauss else "weapon_9mmhandgun"
        ammo = "ammo_gaussclip" if gauss else "ammo_9mmclip"
        actions = "wait 120\n+attack\nwait 220\n-attack\nwait 120\n" if gauss else "wait 520\n"
        (app / "valve/uefi-playtest.cfg").write_text(
            f"sv_cheats 1\nmap c1a0\nwait 60\ngive item_suit\ngive {weapon}\n"
            f"give {ammo}\n{weapon}\nwait 220\necho UEFI_PLAYTEST_ACTIVE\n{actions}"
            "save uefitest\nwait 120\nload uefitest\nwait 180\necho UEFI_PLAYTEST_RELOADED\nquit\n",
            encoding="ascii",
        )
    shell_disk = run / "shell-disk"
    shell_boot = shell_disk / "EFI/BOOT"
    shell_boot.mkdir(parents=True)
    shutil.copyfile(shell, shell_boot / "BOOTX64.EFI")
    code = qemu.parent / "share/edk2-x86_64-code.fd"
    variables = run / "ovmf-vars.fd"
    shutil.copyfile(code.with_name("edk2-i386-vars.fd"), variables)
    transcript = run / "uefi-shell.log"
    print(f"QEMU session: {run}", flush=True)
    environment = os.environ.copy()
    git_dlls = Path(os.environ["ProgramFiles"]) / "Git/mingw64/bin"
    if git_dlls.is_dir():
        environment["PATH"] = str(git_dlls) + os.pathsep + environment["PATH"]
    image = run / "virtual-usb.img"
    subprocess.run([str(qemu.with_name("qemu-img.exe")), "convert", "-f", "vvfat", "-O", "raw",
                    f"fat:{disk.as_posix()}", str(image)], cwd=qemu.parent, env=environment,
                   creationflags=subprocess.CREATE_NO_WINDOW, check=True)

    with shell_test.listener() as (qmp_listener, qmp_port), shell_test.listener() as (serial_listener, serial_port), \
            (run / "qemu.stderr.log").open("wb") as stderr:
        command = [
            str(qemu), "-machine", "q35", "-cpu", "max", "-m", "1024", "-display", "none",
            "-nic", "none", "-monitor", "none", "-serial", f"tcp:127.0.0.1:{serial_port},server=off", "-no-reboot",
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code.as_posix()}",
            "-drive", f"if=pflash,format=raw,unit=1,file={variables.as_posix()}",
            "-drive", f"if=none,id=shell,format=raw,file=fat:rw:{shell_disk.as_posix()}",
            "-device", "virtio-blk-pci,drive=shell,bootindex=1",
            "-drive", f"if=none,id=stick,format=raw,cache=none,file={image.as_posix()}",
            "-device", "qemu-xhci,id=usb", "-device", "usb-storage,drive=stick,bus=usb.0",
            "-device", "usb-mouse,bus=usb.0",
            "-qmp", f"tcp:127.0.0.1:{qmp_port},server=off",
        ]
        if not console_input:
            command.extend(["-device", "usb-kbd,bus=usb.0"])
        if smoke:
            command.extend(["-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0"])
        with subprocess.Popen(command, cwd=qemu.parent, env=environment, stderr=stderr,
                              stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW) as vm:
            try:
                serial, _ = serial_listener.accept()
                control, _ = qmp_listener.accept()
                with serial, control:
                    control.settimeout(10)
                    qmp = shell_test.Qmp(control)
                    shell_test.wait_for_shell(serial, transcript)
                    serial.sendall(b"connect -r\r")
                    shell_test.wait_for_shell(serial, transcript)
                    serial.sendall(b"map -r\r")
                    mappings = shell_test.wait_for_shell(serial, transcript)
                    usb = re.search(rb"\b(FS[0-9]+):[^\r\n]*[\r\n]+[^\r\n]*USB\(", mappings, re.I)
                    if usb is None:
                        raise RuntimeError("Cannot find the virtual USB volume in Shell")
                    serial.sendall(b"ls " + usb[1].lower() + b":\\halflife\\valve\\liblist.gam\r")
                    shell_test.wait_for_shell(serial, transcript)
                    cli = usb[1].lower() + b":\\halflife\\halflife.efi"
                    if console_input:
                        cli += b" -uefi-console-input"
                    if hid_report:
                        cli += b" -uefi-hid-report"
                    if smoke:
                        cli += b" +exec uefi-playtest.cfg"
                    serial.sendall(cli + b"\r")
                    wait_for_game("First frame presented; journal buffered in RAM until exit", image, app, vm, limit=45)
                    startup_log = sync_journal(image, app)
                    if smoke:
                        wait_for_gameplay_frame(qmp, run / "game.ppm", vm)
                    else:
                        time.sleep(1)
                        qmp.call("screendump", filename=(run / "game.ppm").as_posix())
                    if gauss:
                        time.sleep(2)
                        qmp.call("screendump", filename=(run / "gauss-idle.ppm").as_posix())
                        qmp.call("input-send-event", events=[shell_test.qkey("d", True), shell_test.qbutton("left", True)])
                        for frame in range(110):
                            qmp.call("input-send-event", events=[shell_test.qmove("x", 1)])
                            qmp.call("screendump", filename=(run / f"gauss-{frame:02}.ppm").as_posix())
                            time.sleep(0.025)
                        qmp.call("input-send-event", events=[shell_test.qbutton("left", False), shell_test.qkey("d", False)])
                        wait_for_game("UEFI_PLAYTEST_RELOADED", image, app, vm, limit=45)
                        wait_for_game("Xash3D FWGS exit status 0", image, app, vm, limit=40)
                        shell_test.wait_for_shell(serial, transcript, limit=10)
                    elif smoke:
                        qmp.call("input-send-event", events=[shell_test.qkey("d", True)])
                        time.sleep(0.1)
                        qmp.call("input-send-event", events=[shell_test.qkey("w", True)])
                        time.sleep(0.1)
                        qmp.call("input-send-event", events=[shell_test.qmove("x", 80), shell_test.qmove("y", -14),
                                                            shell_test.qbutton("left", True)])
                        time.sleep(0.25)
                        qmp.call("input-send-event", events=[shell_test.qbutton("left", False), shell_test.qkey("w", False)])
                        time.sleep(0.1)
                        qmp.call("input-send-event", events=[shell_test.qkey("d", False)])
                        time.sleep(4)
                        qmp.call("screendump", filename=(run / "game-after-input.ppm").as_posix())
                        assert sync_journal(image, app) == startup_log, "Gameplay wrote to the journal before exit"
                        wait_for_game("UEFI_PLAYTEST_RELOADED", image, app, vm, limit=45)
                        wait_for_game("Xash3D FWGS exit status 0", image, app, vm, limit=40)
                        shell_test.wait_for_shell(serial, transcript, limit=10)
                    else:
                        if not console_input:
                            qmp.call("input-send-event", events=[shell_test.qmove("x", 70), shell_test.qmove("y", 40)])
                        for key in ("grave_accent", "q", "u", "i", "t", "ret"):
                            qmp.call("input-send-event", events=[shell_test.qkey(key, True)])
                            time.sleep(0.12)
                            qmp.call("input-send-event", events=[shell_test.qkey(key, False)])
                            time.sleep(0.12)
                        wait_for_game("Xash3D FWGS exit status 0", image, app, vm, limit=20)
                        shell_test.wait_for_shell(serial, transcript, limit=10)
                    qmp.call("quit")
                    vm.wait(timeout=5)
                    journal = sync_journal(image, app)
                    assert "Journal before shutdown: 1 commits" in journal
                    assert "Frame totals:" in journal
                    if hid_report:
                        assert re.search(r"HID report mode .* interface \d+: 0x0, formats [1-9]", journal), journal
                    if smoke:
                        assert "raw keyboard=2 raw mouse=2" in journal
                        assert "saving game to save/uefitest.sav" in journal.lower()
                        assert "loading game from save/uefitest.sav" in journal.lower()
                        assert journal.count("client connected at") >= 2
                        events = re.search(r"Input totals: key transitions (\d+), mouse motion (\d+), "
                                           r"button transitions (\d+), simultaneous polls (\d+), overflow (\d+)", journal)
                        assert events is not None
                        keys, motion, buttons, simultaneous, overflow = map(int, events.groups())
                        assert keys >= (2 if gauss else 4) and motion >= 1 and buttons >= 2 and simultaneous >= 1 and overflow == 0
                    elif console_input:
                        assert "UEFI text console delivered its first key" in journal
                    else:
                        assert "USB HID first packet: keyboard" in journal
                        assert "USB HID first packet: mouse" in journal
            except Exception:
                print(sync_journal(image, app)[-8000:], flush=True)
                print((run / "qemu.stderr.log").read_text(errors="replace")[-4000:], flush=True)
                raise
            finally:
                if vm.poll() is None:
                    vm.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, default=WORK / "fwgs-uefi/halflife.efi")
    parser.add_argument("--data", type=Path, default=WORK / "efi-game-data")
    parser.add_argument("--shell", type=Path, default=WORK / "downloads/tianocore-shell-x64.efi")
    parser.add_argument("--qemu", type=Path, default=WORK / "qemu/qemu-system-x86_64.exe")
    parser.add_argument("--smoke", action="store_true", help="Start an offline map and capture its video output")
    parser.add_argument("--stock", action="store_true", help="Use only the Half-Life assets from Steam")
    parser.add_argument("--console-input", action="store_true", help="Exercise the firmware keyboard in the menu")
    parser.add_argument("--hid-report", action="store_true", help="Use HID report descriptors for the emulated USB devices")
    parser.add_argument("--gauss", action="store_true", help="Capture primary Gauss fire in the smoke test")
    args = parser.parse_args()
    if args.smoke and args.console_input:
        parser.error("--smoke and --console-input run different tests")
    if args.hid_report and args.console_input:
        parser.error("--hid-report requires direct USB input")
    if args.gauss and not args.smoke:
        parser.error("--gauss requires --smoke")
    test(args.game.resolve(strict=True), args.data.resolve(strict=True), args.shell.resolve(strict=True),
         args.qemu.resolve(strict=True), args.smoke, args.stock, args.console_input, args.hid_report, args.gauss)
