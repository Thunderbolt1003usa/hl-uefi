"""Fetch the upstream revisions used by the port and apply its patches."""

from pathlib import Path
import subprocess
import sys


SOURCE = Path(__file__).resolve().parent
ROOT = SOURCE.parent
UPSTREAM = {
    "FWGS/xash3d-fwgs": "364b08f1f654587df9f17bbc371607242894e2de",
    "FWGS/hlsdk-portable": "b562490665c48d273f352d62228577cd003c4d92",
    "tianocore/edk2": "06376ff96a49c1a1779ea40bc84bd4318a2f18ff",
    "tianocore/edk2-libc": "a0b0542bc280a10e123e0215aeef7182e7d7f2f3",
    "tianocore/edk2-BaseTools-win32": "dc6be144884230c92390f529efdacf36aabbb8a5",
}
SUBMODULES = {
    "xash3d-fwgs": ("3rdparty/mainui", "3rdparty/library_suffix"),
    "hlsdk-portable": ("freevgui",),
    "edk2": ("MdePkg/Library/MipiSysTLib/mipisyst",
             "MdeModulePkg/Library/BrotliCustomDecompressLib/brotli"),
}
PATCHES = {
    "xash3d-fwgs": "fwgs.patch",
    "xash3d-fwgs/3rdparty/library_suffix": "library-suffix.patch",
    "xash3d-fwgs/3rdparty/mainui/miniutl": "miniutl.patch",
    "hlsdk-portable": "hlsdk.patch",
    "hlsdk-portable/freevgui": "freevgui.patch",
    "edk2-libc": "edk2-libc.patch",
}


def git(directory, *args, **kwargs):
    return subprocess.run(["git", "-c", "core.autocrlf=false", "-C", directory, *args],
                          text=True, **kwargs)


def checkout(repository, revision):
    directory = ROOT / repository.split("/")[1]
    url = f"https://github.com/{repository}.git"
    if not directory.exists() or not any(directory.iterdir()):
        directory.mkdir(exist_ok=True)
        git(directory, "init", "-q", check=True)
        git(directory, "remote", "add", "origin", url, check=True)
    if not (directory / ".git").exists():
        sys.exit(f"{directory} already exists and is not a Git checkout.")

    head = git(directory, "rev-parse", "--verify", "HEAD", capture_output=True)
    if head.returncode:
        git(directory, "fetch", "--depth=1", url, revision, check=True)
        git(directory, "checkout", "--detach", revision, check=True)
    elif head.stdout.strip() != revision:
        sys.exit(f"{directory} is at {head.stdout.strip()}. Expected {revision}.")

    modules = SUBMODULES.get(directory.name)
    if modules:
        recurse = ["--recursive"] if directory.name == "xash3d-fwgs" else []
        status = git(directory, "submodule", "status", *recurse, "--", *modules,
                     capture_output=True, check=True)
        if any(line.startswith(("+", "U")) for line in status.stdout.splitlines()):
            sys.exit(f"A submodule in {directory} is not at its pinned revision.")
        git(directory, "submodule", "update", "--init", *recurse, "--depth=1",
            "--", *modules, check=True)


def main():
    for repository, revision in UPSTREAM.items():
        checkout(repository, revision)
    for directory, filename in PATCHES.items():
        patch = SOURCE / filename
        # Skip a complete patch on subsequent builds. git apply itself is atomic.
        if git(ROOT / directory, "apply", "--reverse", "--check", patch,
               capture_output=True).returncode:
            git(ROOT / directory, "apply", patch, check=True)


if __name__ == "__main__":
    main()
