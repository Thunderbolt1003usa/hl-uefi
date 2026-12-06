"""Link the native Xash3D application and isolate its internal game modules."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import re
import struct
import subprocess


SYMBOL_LENGTH = 18
EXTERNAL_STORAGE = 2
WEAK_EXTERNAL_STORAGE = 105
HERE = Path(__file__).resolve().parent
WORK = HERE.parents[1]


@dataclass(frozen=True)
class Symbol:
    offset: int
    name: bytes
    value: int
    section: int
    storage: int
    type: int


class CoffObject:
    def __init__(self, path: Path):
        self.data = bytearray(path.read_bytes())
        machine, _, _, start, count, _, _ = struct.unpack_from("<HHIIIHH", self.data)
        if machine != 0x8664 or not start:
            raise ValueError(f"Expected regular AMD64 COFF object with a symbol table: {path}")
        self.path = path
        self.strings_start = start + count * SYMBOL_LENGTH
        strings_length = struct.unpack_from("<I", self.data, self.strings_start)[0]
        self.strings = self.data[self.strings_start:self.strings_start + strings_length]
        if self.strings_start + strings_length != len(self.data):
            raise ValueError(f"Unexpected data after the COFF string table: {path}")
        self.symbols = []
        i = 0
        while i < count:
            offset = start + i * SYMBOL_LENGTH
            low, high, value, section, symbol_type, storage, auxiliary = struct.unpack_from("<IIIhHBB", self.data, offset)
            if low == 0:
                end = self.strings.index(0, high)
                name = bytes(self.strings[high:end])
            else:
                name = bytes(self.data[offset:offset + 8]).split(b"\0", 1)[0]
            self.symbols.append(Symbol(offset, name, value, section, storage, symbol_type))
            i += 1 + auxiliary

    def defined_external(self):
        return {symbol.name for symbol in self.symbols if symbol.storage == EXTERNAL_STORAGE
                and (symbol.section > 0 or (symbol.section == 0 and symbol.value != 0))}

    def rename(self, symbols, destination: Path):
        for symbol in self.symbols:
            if symbol.storage not in (EXTERNAL_STORAGE, WEAK_EXTERNAL_STORAGE) or symbol.name not in symbols:
                continue
            name = symbols[symbol.name]
            offset = len(self.strings)
            self.strings.extend(name + b"\0")
            struct.pack_into("<II", self.data, symbol.offset, 0, offset)
        struct.pack_into("<I", self.strings, 0, len(self.strings))
        destination.write_bytes(self.data[:self.strings_start] + self.strings)


def msvc_tool(directory: Path, name: str):
    return str(directory / (name + ".exe"))


def objects(build: Path, target: str):
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    prefix = build / "CMakeFiles" / f"{target}.dir"
    paths = (build / row["output"] for row in commands if "output" in row)
    found = sorted(path for path in paths if path.is_relative_to(prefix))
    if not found:
        raise RuntimeError(f"No compiled objects for {target} in {build}")
    return found


def sdk_exports(module: str):
    """Keep the HLSDK entry points and map entity names in each component."""
    return set((HERE / f"{module}.exports").read_bytes().splitlines())


def pack_module(build, stage, name, targets, exports, declarations):
    chunks = [CoffObject(path) for target in targets for path in objects(build, target)]
    local = set.union(*(chunk.defined_external() for chunk in chunks))
    pairs = {symbol: f"hl_{name}__".encode() + symbol for symbol in local}
    keys = exports & local
    if not keys:
        raise RuntimeError(f"No exports matched for {name}")
    if name == "server":
        # The SDK serializes think, touch and other entity callbacks by name.
        methods = {symbol.name for chunk in chunks for symbol in chunk.symbols
                   if symbol.storage == EXTERNAL_STORAGE and symbol.section > 0 and symbol.type & 0x20
                   and re.fullmatch(rb"\?[A-Za-z_][A-Za-z0-9_]*@[A-Za-z0-9_?@$]+", symbol.name)}
        for index, method in enumerate(sorted(methods)):
            pairs[method] = f"hl_server__saved_callback_{index}".encode()
        keys |= methods
    keys = sorted(keys)
    renamed = []
    for index, chunk in enumerate(chunks):
        destination = stage / f"{name}-{index}.obj"
        chunk.rename(pairs, destination)
        renamed.append(destination)

    for key in keys:
        declarations.append(f"extern void {pairs[key].decode('ascii')}(void);")
    declarations.append(f"struct table_s lib_{name}_exports[] = {{")
    for key in keys:
        declarations.append(f'    {{ "{key.decode()}", (void *)&{pairs[key].decode()} }},')
    declarations.append("    { 0, 0 }\n};\n")
    print(f"{name}: {len(chunks)} objects, {len(keys)} exports", flush=True)
    return renamed


def link(build: Path, msvc: Path, edk_main: Path):
    stage = build / "native-link"
    stage.mkdir(exist_ok=True)
    declarations = ["struct table_s { const char *name; void *pointer; };"]
    linker_objects = []
    definitions = (
        ("filesystem_stdio", ("fwgs_filesystem",), {b"GetFSAPI", b"CreateInterface"}),
        ("ref_soft", ("fwgs_renderer",), {b"GetRefAPI"}),
        ("menu", ("fwgs_menu",), {b"GetMenuAPI", b"GetExtAPI", b"GiveTextAPI", b"AddTouchButtonToList", b"CreateInterface"}),
        ("client", ("sdk_client", "sdk_vgui"), sdk_exports("client")),
        ("server", ("sdk_server",), sdk_exports("server")),
    )
    for name, targets, exports in definitions:
        linker_objects.extend(pack_module(build, stage, name, targets, exports, declarations))
    source = stage / "exports.c"
    source.write_text("\n".join(declarations), encoding="ascii")
    tables = stage / "exports.obj"
    subprocess.run([msvc_tool(msvc, "cl"), "/nologo", "/c", "/Zl", f"/Fo{tables}", str(source)], check=True)
    stack = stage / "stack_probe.obj"
    subprocess.run([msvc_tool(msvc, "ml64"), "/nologo", "/c", f"/Fo{stack}", str(HERE / "stack_probe.asm")],
                   check=True)
    linker_objects.extend([tables, stack, edk_main / "AutoGen.obj"])
    for target in ("fwgs_engine", "fwgs_public", "fw_entry", "sdk_version"):
        linker_objects.extend(objects(build, target))
    runtime = [Path(row.strip().strip('"')) for row in (edk_main / "static_library_files.lst").read_text().splitlines()
               if row.strip() and not row.strip().strip('"').endswith("\\Main.lib")]
    game = build / "halflife.efi"
    response = stage / "link.rsp"
    response.write_text("\n".join(f'"{path}"' for path in linker_objects + runtime), encoding="utf-8")
    subprocess.run([msvc_tool(msvc, "link"), "/nologo", "/nodefaultlib", "/opt:ref", "/opt:icf=10",
                    "/machine:x64", "/ltcg", "/entry:_ModuleEntryPoint", "/subsystem:efi_application",
                    "/fixed:no", "/ignore:4210", f"/out:{game}", f"@{response}"], check=True)
    print(game)


if __name__ == "__main__":
    arguments = argparse.ArgumentParser(description=__doc__)
    arguments.add_argument("--build", type=Path, default=WORK / "fwgs-uefi")
    arguments.add_argument("--msvc", required=True, type=Path, help="The VC bin/Hostx64/x64 directory")
    arguments.add_argument("--edk-main", type=Path, default=WORK / ("edk2/Build/AppPkg/RELEASE_VS2022/X64/"
                                                                  "edk2-libc/AppPkg/Applications/Main/Main/OUTPUT"))
    options = arguments.parse_args()
    link(options.build.resolve(), options.msvc.resolve(), options.edk_main.resolve())
