#!/usr/bin/env python3
"""Offline, read-only wl_interface inspector for little-endian AArch64 ELF.

Requires pyelftools. Does not load/execute the library or connect to a device.
Only decodes interface metadata; it does not establish request safety/semantics.
"""
import argparse
import json
import struct
from pathlib import Path

from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection


class ElfReader:
    def __init__(self, stream):
        self.elf = ELFFile(stream)
        if (self.elf.elfclass != 64 or not self.elf.little_endian
                or self.elf['e_machine'] != 'EM_AARCH64'):
            raise ValueError('Expected little-endian ELF64 AArch64')
        self.segments = [(s['p_vaddr'], s.data()) for s in self.elf.iter_segments()
                         if s['p_type'] == 'PT_LOAD']
        self.relocations = {}
        for section in self.elf.iter_sections():
            if not isinstance(section, RelocationSection):
                continue
            symbols = self.elf.get_section(section['sh_link'])
            for rel in section.iter_relocations():
                kind = rel['r_info_type']
                addend = rel.entry.get('r_addend', 0)
                if kind == 1027:  # R_AARCH64_RELATIVE; base is zero offline
                    self.relocations[rel['r_offset']] = addend
                elif kind in (257, 1025):  # ABS64, GLOB_DAT
                    symbol = symbols.get_symbol(rel['r_info_sym'])
                    if symbol['st_shndx'] != 'SHN_UNDEF':
                        self.relocations[rel['r_offset']] = symbol['st_value'] + addend
                    else:
                        self.relocations[rel['r_offset']] = 0

    def read(self, address, size):
        for base, data in self.segments:
            offset = address - base
            if 0 <= offset and offset + size <= len(data):
                return data[offset:offset + size]
        raise ValueError(f'Address outside file-backed segments: {address:#x}')

    def pointer(self, address):
        if address in self.relocations:
            return self.relocations[address]
        return struct.unpack('<Q', self.read(address, 8))[0]

    def string(self, address):
        if not address:
            raise ValueError('NULL string')
        result = bytearray()
        for i in range(256):
            value = self.read(address + i, 1)[0]
            if value == 0:
                return result.decode('ascii')
            result.append(value)
        raise ValueError('Unterminated or long string')

    def interface(self, address):
        name = self.string(self.pointer(address))
        version, requests = struct.unpack('<ii', self.read(address + 8, 8))
        events = struct.unpack('<i', self.read(address + 24, 4))[0]
        if not (1 <= version <= 64 and 0 <= requests <= 128 and 0 <= events <= 128):
            raise ValueError('Invalid interface counts/version')
        result = {'name': name, 'address': hex(address), 'version': version}
        for key, count, offset in [('requests', requests, 16), ('events', events, 32)]:
            table = self.pointer(address + offset)
            result[key] = []
            for opcode in range(count):
                message = table + opcode * 24
                result[key].append({'opcode': opcode,
                                    'name': self.string(self.pointer(message)),
                                    'signature': self.string(self.pointer(message + 8))})
        return result

    def find(self, names):
        seen = set()
        for section in self.elf.iter_sections():
            if section['sh_type'] != 'SHT_PROGBITS' or not section['sh_flags'] & 2:
                continue
            for address in range(section['sh_addr'], section['sh_addr'] + section['sh_size'] - 39, 8):
                try:
                    if self.string(self.pointer(address)) not in names:
                        continue
                    result = self.interface(address)
                except (ValueError, UnicodeDecodeError, struct.error):
                    continue
                if address not in seen:
                    seen.add(address)
                    yield result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('--interface', action='append', dest='interfaces',
                        help='Exact interface name; may be repeated')
    args = parser.parse_args()
    names = set(args.interfaces or ['xdg_toplevel', 'weston_qti_extn',
                                   'gbm_buffer_backend', 'gbm_buffer_params'])
    with args.elf.open('rb') as stream:
        result = list(ElfReader(stream).find(names))
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0 if result else 1


if __name__ == '__main__':
    raise SystemExit(main())
