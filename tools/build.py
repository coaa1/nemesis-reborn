"""Builds Nemesis.exe: your own retail tpw.exe with the mods from src/mod added to it.

    python tools/build.py [--exe original/tpw.exe] [--out build/Nemesis.exe] [mod.cpp ...]

With no files given, every src/mod/*.cpp is built.

How it works:
  1. Each mod is compiled with Visual C++ 14.0 (Visual Studio 2015) into a COFF object file.
  2. The objects are laid out one after another, as they will sit in memory in a new section named
     .nemesis at the end of the exe, and their relocations are filled in. A symbol a mod does not define
     itself is looked up in tools/addresses.txt, which gives the address of every game function,
     variable, C runtime function and import slot the mods use.
  3. The exe is patched:
       - a game function listed under [replace] in addresses.txt that a mod defines again gets a jump to
         the mod's version over its first five bytes, so every caller of the original runs the mod's;
       - a function listed in tools/call_sites.txt takes the place of the function called by the call
         instruction at the address given there (only that one call changes);
       - a function named nemesis_start, if a mod defines one, runs before the game's own entry point.
  4. The new section is appended and the PE header updated. The input exe is never written.

Only the exe whose SHA-256 is EXPECTED_SHA256 is accepted: every address in addresses.txt belongs to it.

Needs Python 3.8 or later (standard library only) and Visual C++ 14.0. If the compiler or the Windows 10
SDK is not in its default place, set NEMESIS_VC (the VC folder, holding bin/cl.exe) or NEMESIS_SDK (the
versioned SDK include folder, holding um, shared and ucrt).
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
MOD_DIR = REPO / 'src/mod'
GAME_DIR = REPO / 'src/nemesis'
ADDRESSES = REPO / 'tools/addresses.txt'
CALL_SITES = REPO / 'tools/call_sites.txt'
RUNTIME_SOURCE = REPO / 'tools/runtime.cpp'
OBJECT_DIR = REPO / 'build/obj'
INCLUDE_DIR = REPO / 'tools/include'

EXPECTED_SHA256 = 'ee167d152aa8c0afbf9937a676574c2f8bedf1e5344531b2542376ad0e6d22fa'
IMAGE_BASE = 0x400000
SECTION_NAME = b'.nemesis'

DEFAULT_VC = Path(r'C:\Program Files (x86)\Microsoft Visual Studio 14.0\VC')
SDK_ROOT = Path(r'C:\Program Files (x86)\Windows Kits\10\Include')
DEFAULT_SDK_VERSION = '10.0.22621.0'

# Flags for every mod: optimised x86 code with x87 floating point, no buffer checks, no default libraries
# (there is nothing to link them with: the game's own C runtime is used).
COMMON_FLAGS = [
    '-nologo', '-c', '-O2', '-Oi', '-GS-', '-TP', '-W3', '-Zl', '-arch:IA32', '-fp:precise', '-Zc:threadSafeInit-',
    '-wd4244', '-wd4018', '-wd4101', '-wd4102', '-wd4146', '-wd4554', '-wd4700', '-wd4312', '-wd4311', '-wd4996',
]

# Extra flags for a mod that includes headers of the game's source (src/nemesis): its classes must be
# laid out and allocated exactly as the game's, so no RTTI and no sized deallocation,
# and the Windows headers come from the SDK.
GAME_HEADER_FLAGS = [
    '-vd1', '-GR-', '-wd4250', '-wd4597', '-wd4749', '-wd4624', '-wd4291', '-Zc:sizedDealloc-',
]

# The helper functions VC 14.0 may call (memcpy, _ftol2, ...) are compiled small and without intrinsics.
RUNTIME_FLAGS = ['-nologo', '-c', '-O1', '-Oi-', '-GS-', '-Zl', '-arch:IA32', '-TP']

# A unit with try or catch is built with C++ exceptions; `// @exceptions` asks for them without a try.
EXCEPTIONS = re.compile(r'\btry\s*\{|\bcatch\s*\(|^// @exceptions\b', re.M)
EXCEPTIONS_WITHOUT_GAME_HEADERS = re.compile(r'\btry\s*\{|\bcatch\s*\(')
INCLUDE_LINE = re.compile(r'#include\s+"([\w/]+\.h)"')

# COFF section flags and relocation types used below
SCN_UNINITIALIZED_DATA = 0x00000080
SCN_LNK_REMOVE = 0x00000800
SCN_MEM_DISCARDABLE = 0x02000000
SYM_CLASS_EXTERNAL = 2
SYM_ABSOLUTE = -1
REL_I386_DIR32 = 0x06
REL_I386_REL32 = 0x14
NEW_SECTION_FLAGS = 0xE0000060          # code, initialised data, execute, read, write

OPCODE_JMP = 0xE9
OPCODE_CALL = 0xE8
OPCODE_PUSH = 0x68


class BuildError(Exception):
    pass


# ------------------------------------------------------------------------------------------- addresses

def read_addresses(path):
    """Reads tools/addresses.txt.

    Returns (addresses, replaced): addresses maps every listed symbol to its address; replaced maps the
    symbols of the [replace] section, the game functions a mod may define again, to their address."""
    addresses, replaced = {}, {}
    section = None
    for number, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        if line.startswith('[') and line.endswith(']'):
            section = line[1:-1]
            continue
        parts = line.split()
        if len(parts) != 2:
            raise BuildError(f'{path.name}:{number}: expected "symbol address"')
        symbol, address = parts[0], int(parts[1], 16)
        if section == 'replace':
            replaced[symbol] = address
        else:
            addresses[symbol] = address
    return addresses, replaced


def read_call_sites(path):
    """Reads tools/call_sites.txt: one "name address" pair per line, text after # a comment.

    Returns {name: address}: the function a mod defines under that name (extern "C") is called by the
    call instruction at that address instead of the function the original called there."""
    sites = {}
    for number, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 2:
            raise BuildError(f'{path.name}:{number}: expected "name address"')
        sites[parts[0]] = int(parts[1], 16)
    return sites


def undecorated(symbol):
    """The name of an extern "C" function as written in the source: _name (cdecl), @name@8 (fastcall), _name@8 (stdcall)."""
    return re.sub(r'@\d+$', '', symbol).lstrip('_@')


# ------------------------------------------------------------------------------------------- compiling

def find_compiler():
    """Returns the VC folder of Visual C++ 14.0 (NEMESIS_VC, or where Visual Studio 2015 installs it)."""
    vc = Path(os.environ.get('NEMESIS_VC') or DEFAULT_VC)
    if not (vc / 'bin/cl.exe').exists():
        raise BuildError(f'Visual C++ 14.0 not found at {vc}: install Visual Studio 2015 C++ tools or set NEMESIS_VC')
    return vc


def find_sdk():
    """Returns the versioned Windows 10 SDK include folder: NEMESIS_SDK, else 10.0.22621.0 (the version the
    build was checked with), else the newest one installed."""
    if os.environ.get('NEMESIS_SDK'):
        candidates = [Path(os.environ['NEMESIS_SDK'])]
    else:
        installed = sorted(SDK_ROOT.glob('10.*'), key=lambda p: [int(n) for n in p.name.split('.') if n.isdigit()], reverse=True)
        candidates = [SDK_ROOT / DEFAULT_SDK_VERSION] + installed
    for sdk in candidates:
        if (sdk / 'um/windows.h').exists() and (sdk / 'ucrt/stdlib.h').exists():
            return sdk
    raise BuildError(f'no Windows 10 SDK headers found under {SDK_ROOT}: install the SDK or set NEMESIS_SDK')


def compiler_environment(vc):
    """An environment in which cl.exe finds its own tools and the compiler's headers, and nothing else."""
    env = {k: v for k, v in os.environ.items() if k.upper() not in ('INCLUDE', 'LIB', 'CL', '_CL_')}
    env['PATH'] = os.pathsep.join([str(vc / 'bin'), str(vc.parent / 'Common7/IDE'), env.get('PATH', '')])
    env['INCLUDE'] = str(vc / 'include')
    return env


def compile_source(vc, source, obj, flags):
    """Compiles one file and returns the object file's bytes."""
    obj.unlink(missing_ok=True)
    result = subprocess.run([str(vc / 'bin/cl.exe'), *flags, str(source), '-Fo' + str(obj)],
                            cwd=str(source.parent), env=compiler_environment(vc), stdin=subprocess.DEVNULL,
                            capture_output=True, text=True, errors='replace', timeout=300)
    if result.returncode or not obj.exists():
        raise BuildError(f'{source.name} does not compile:\n{result.stdout}{result.stderr}')
    return obj.read_bytes()


def uses_game_headers(text):
    """Does the mod include a header of the game's source?"""
    return any((GAME_DIR / header).exists() for header in INCLUDE_LINE.findall(text))


def mod_flags(text, sdk):
    """The compiler flags for one mod."""
    flags = COMMON_FLAGS + ['-I' + str(INCLUDE_DIR), '-I' + str(MOD_DIR)]
    if uses_game_headers(text):
        flags += ['-I' + str(GAME_DIR), '-I' + str(sdk / 'um'), '-I' + str(sdk / 'shared'), '-I' + str(sdk / 'ucrt')]
        flags += GAME_HEADER_FLAGS
        if EXCEPTIONS.search(text):
            flags.append('-EHsc')
    elif EXCEPTIONS_WITHOUT_GAME_HEADERS.search(text):
        flags.append('-EHsc')
    return flags


def compile_all(sources):
    """Compiles the mods and the runtime helpers -> [(name, object bytes)], in link order."""
    vc = find_compiler()
    sdk = find_sdk()
    OBJECT_DIR.mkdir(parents=True, exist_ok=True)
    objects = []
    for source in sources:
        text = source.read_text(encoding='utf-8')
        data = compile_source(vc, source, OBJECT_DIR / f'{source.stem}.obj', mod_flags(text, sdk))
        objects.append((source.name, data))
    objects.append((RUNTIME_SOURCE.name, compile_source(vc, RUNTIME_SOURCE, OBJECT_DIR / 'runtime.obj', RUNTIME_FLAGS)))
    return objects


# ------------------------------------------------------------------------------------------- object files

class Section:
    def __init__(self, number, name, size, data_offset, relocations_offset, relocation_count, flags):
        self.number = number
        self.name = name
        self.size = size
        self.data_offset = data_offset
        self.relocations_offset = relocations_offset
        self.relocation_count = relocation_count
        self.flags = flags

    def is_loaded(self):
        """Is this section part of the program (not debug information, linker directives or empty)?"""
        if self.flags & (SCN_MEM_DISCARDABLE | SCN_LNK_REMOVE):
            return False
        return self.size > 0 and not self.name.startswith('.debug')

    def is_uninitialized(self):
        return bool(self.flags & SCN_UNINITIALIZED_DATA)


class Symbol:
    def __init__(self, name, value, section_number, storage_class):
        self.name = name
        self.value = value
        self.section_number = section_number
        self.storage_class = storage_class


class ObjectFile:
    """The parts of a COFF object file the linker needs: sections, symbols and relocations."""

    def __init__(self, name, data):
        self.name = name
        self.data = data
        _, section_count, _, symbols_offset, symbol_count, optional_size, _ = struct.unpack_from('<HHIIIHH', data, 0)
        self.strings_offset = symbols_offset + 18 * symbol_count
        self.sections = []
        for i in range(section_count):
            header = 20 + optional_size + 40 * i
            name_bytes = data[header:header + 8].rstrip(b'\0').decode('latin1')
            size, data_offset, relocations_offset, _, relocation_count, _, flags = \
                struct.unpack_from('<IIIIHHI', data, header + 16)
            self.sections.append(Section(i + 1, name_bytes, size, data_offset, relocations_offset, relocation_count, flags))
        self.symbols = {}
        index = 0
        while index < symbol_count:
            entry = symbols_offset + 18 * index
            value, section_number, _, storage_class, aux_count = struct.unpack_from('<IhHBB', data, entry + 8)
            self.symbols[index] = Symbol(self.symbol_name(data[entry:entry + 8]), value, section_number, storage_class)
            index += 1 + aux_count

    def symbol_name(self, raw):
        """A short name is stored in place; a long one is an offset into the string table."""
        if raw[:4] == b'\0\0\0\0':
            start = self.strings_offset + struct.unpack_from('<I', raw, 4)[0]
            return self.data[start:self.data.index(b'\0', start)].decode('latin1')
        return raw.rstrip(b'\0').decode('latin1')

    def relocations(self, section):
        """Yields (offset in section, symbol, type) for each relocation of the section."""
        for i in range(section.relocation_count):
            offset, symbol_index, kind = struct.unpack_from('<IIH', self.data, section.relocations_offset + 10 * i)
            yield offset, self.symbols[symbol_index], kind


# ------------------------------------------------------------------------------------------- linking

class Linker:
    """Lays object files out from a fixed address and resolves their symbols."""

    def __init__(self, origin, addresses, replaced):
        self.origin = origin
        self.addresses = addresses
        self.replaced = replaced
        self.code = bytearray()
        self.defined = {}               # symbol -> address, for everything the mods define
        self.unresolved = set()

    def align(self, alignment):
        self.code += b'\xcc' * (-len(self.code) % alignment)

    def place(self, obj):
        """Appends the object's sections and records where its external symbols are -> {section number: address}."""
        placed = {}
        for section in obj.sections:
            if section.name.startswith('.CRT') and section.size:
                raise BuildError(f'{obj.name}: has a static constructor; nothing would run it')
            if not section.is_loaded():
                continue
            self.align(16)
            placed[section.number] = self.origin + len(self.code)
            if section.is_uninitialized():
                self.code += bytes(section.size)
            else:
                self.code += obj.data[section.data_offset:section.data_offset + section.size]
        for symbol in obj.symbols.values():
            if symbol.section_number in placed and symbol.storage_class == SYM_CLASS_EXTERNAL:
                if symbol.name in self.defined and symbol.name in self.replaced:
                    raise BuildError(f'{symbol.name} is defined twice')
                self.defined.setdefault(symbol.name, placed[symbol.section_number] + symbol.value)
        return placed

    def resolve(self, symbol, placed):
        """The address a relocation against `symbol` refers to."""
        if symbol.section_number > 0:
            if symbol.section_number in placed:
                return placed[symbol.section_number] + symbol.value
            return self.defined[symbol.name]
        if symbol.section_number == SYM_ABSOLUTE:
            return symbol.value
        if symbol.name in self.defined:
            return self.defined[symbol.name]
        if symbol.name in self.addresses:
            return self.addresses[symbol.name]
        if symbol.name.strip('_') == 'fltused':          # the compiler's marker that floating point is used
            return 0
        if symbol.storage_class == SYM_CLASS_EXTERNAL and symbol.value:
            # a "common" variable: declared in several units, given room here the first time it is used
            address = self.origin + len(self.code)
            self.defined[symbol.name] = address
            self.code += bytes((symbol.value + 15) & ~15)
            return address
        self.unresolved.add(symbol.name)
        return 0

    def relocate(self, obj, placed):
        """Fills in the 32-bit absolute and relative references of the object's placed sections."""
        for section in obj.sections:
            if section.number not in placed or section.is_uninitialized():
                continue
            for offset, symbol, kind in obj.relocations(section):
                at = placed[section.number] - self.origin + offset
                value = self.resolve(symbol, placed) + struct.unpack_from('<i', self.code, at)[0]
                if kind == REL_I386_REL32:
                    value -= self.origin + at + 4
                elif kind != REL_I386_DIR32:
                    continue
                struct.pack_into('<I', self.code, at, value & 0xffffffff)

    def link(self, objects):
        """Links the objects -> (code bytes, {symbol: address})."""
        loaded = [(obj, self.place(obj)) for obj in objects]
        for obj, placed in loaded:
            self.relocate(obj, placed)
        if self.unresolved:
            raise BuildError('unresolved: ' + ', '.join(sorted(self.unresolved)) +
                             '\n(add them to tools/addresses.txt)')
        return self.code, self.defined


# ------------------------------------------------------------------------------------------- the exe

class Executable:
    """The retail exe being patched, with the PE header fields the build reads and writes."""

    def __init__(self, data):
        self.data = bytearray(data)
        self.pe = struct.unpack_from('<I', self.data, 0x3C)[0]
        self.section_count = struct.unpack_from('<H', self.data, self.pe + 6)[0]
        optional_size = struct.unpack_from('<H', self.data, self.pe + 20)[0]
        self.optional = self.pe + 24
        self.section_table = self.optional + optional_size

    @property
    def entry_point(self):
        return struct.unpack_from('<I', self.data, self.optional + 16)[0]

    @entry_point.setter
    def entry_point(self, rva):
        struct.pack_into('<I', self.data, self.optional + 16, rva)

    @property
    def image_size(self):
        return struct.unpack_from('<I', self.data, self.optional + 56)[0]

    @image_size.setter
    def image_size(self, size):
        struct.pack_into('<I', self.data, self.optional + 56, size)

    def headers_size(self):
        return struct.unpack_from('<I', self.data, self.optional + 60)[0]

    def file_offset(self, address):
        """The file offset of the byte at virtual address `address`."""
        rva = address - IMAGE_BASE
        for i in range(self.section_count):
            header = self.section_table + 40 * i
            virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from('<IIII', self.data, header + 8)
            if virtual_address <= rva < virtual_address + min(virtual_size, raw_size):
                return raw_offset + rva - virtual_address
        raise BuildError(f'{address:08x} is not in the exe')

    def write_jump(self, at, target):
        """Overwrites the five bytes at address `at` with `jmp target`."""
        struct.pack_into('<Bi', self.data, self.file_offset(at), OPCODE_JMP, target - (at + 5))

    def redirect_call(self, at, target):
        """Makes the call instruction at address `at` call `target` instead."""
        offset = self.file_offset(at)
        if self.data[offset] != OPCODE_CALL:
            raise BuildError(f'there is no call at {at:08x}')
        struct.pack_into('<i', self.data, offset + 1, target - (at + 5))

    def add_section(self, name, content, rva):
        """Appends a section holding `content` at `rva`, page-aligned in the file and in memory."""
        header = self.section_table + 40 * self.section_count
        if header + 40 > self.headers_size():
            raise BuildError('no room in the PE header for another section')
        raw = content + bytes(-len(content) % 0x1000)
        self.data += bytes(-len(self.data) % 0x1000)
        struct.pack_into('<8sIIIIIIHHI', self.data, header, name, len(content), rva, len(raw), len(self.data),
                         0, 0, 0, 0, NEW_SECTION_FLAGS)
        self.section_count += 1
        struct.pack_into('<H', self.data, self.pe + 6, self.section_count)
        self.image_size = rva + len(raw)
        self.data += raw


def read_original(path):
    """Reads the retail exe, refusing any other file."""
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != EXPECTED_SHA256:
        raise BuildError(f'{path} is not the retail tpw.exe this build is made for\n'
                         f'  SHA-256 {digest}\n  expected {EXPECTED_SHA256}')
    return data


def build(sources, original, out):
    """Compiles and links the mods and writes the patched exe to `out`."""
    exe = Executable(read_original(original))
    addresses, replaced = read_addresses(ADDRESSES)
    objects = [ObjectFile(name, data) for name, data in compile_all(sources)]

    section_rva = exe.image_size
    origin = IMAGE_BASE + section_rva
    code, defined = Linker(origin, addresses, replaced).link(objects)

    hooked = []
    for symbol, address in defined.items():
        if symbol in replaced:
            exe.write_jump(replaced[symbol], address)
            hooked.append(replaced[symbol])
    call_sites = read_call_sites(CALL_SITES)
    for symbol, address in defined.items():
        site = call_sites.get(undecorated(symbol))
        if site is not None:
            exe.redirect_call(site, address)

    start = next((a for s, a in defined.items() if s.strip('_') == 'nemesis_start'), None)
    if start is not None:
        # A stub that pushes the game's entry point and jumps to nemesis_start: its ret then goes on there.
        game_entry = IMAGE_BASE + exe.entry_point
        code += b'\xcc' * (-len(code) % 16)
        stub_at = origin + len(code)
        code += struct.pack('<BIB', OPCODE_PUSH, game_entry, OPCODE_JMP)
        code += struct.pack('<i', start - (stub_at + 10))
        exe.entry_point = stub_at - IMAGE_BASE

    exe.add_section(SECTION_NAME, bytes(code), section_rva)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(exe.data)

    names = out.with_name(out.stem + '.names.txt')        # where each mod symbol landed, for a debugger
    names.write_text(''.join(f'{a:08x} {s}\n' for s, a in sorted(defined.items(), key=lambda item: item[1])))
    print(f'{out}: {len(hooked)} functions replaced, {len(code)} bytes added')


def main():
    parser = argparse.ArgumentParser(description='Builds Nemesis.exe from tpw.exe and the mods in src/mod.')
    parser.add_argument('--exe', default=str(REPO / 'original/tpw.exe'), help='the retail tpw.exe (default: original/tpw.exe)')
    parser.add_argument('--out', default=str(REPO / 'build/Nemesis.exe'), help='where to write the result')
    parser.add_argument('files', nargs='*', help='mods to build (default: every src/mod/*.cpp)')
    args = parser.parse_args()
    sources = [Path(f).resolve() for f in args.files] or sorted(MOD_DIR.glob('*.cpp'))
    original, out = Path(args.exe).resolve(), Path(args.out).resolve()
    if out == original:
        raise BuildError('--out must not be the input exe')
    try:
        build(sources, original, out)
    except BuildError as error:
        sys.exit(str(error))


if __name__ == '__main__':
    main()
