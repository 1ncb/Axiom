#!/usr/bin/env python3
"""Minimal DEX method dumper (stdlib only) - used for S4/Phase-4 JNI inventory.

Usage: dex_methods.py <classes.dex> [substring ...]
Prints every method of every class whose class name or method name contains
one of the substrings (default: all). Native methods are marked [native].
"""
import struct, sys


def uleb(data, off):
    r = 0
    sh = 0
    while True:
        b = data[off]
        off += 1
        r |= (b & 0x7f) << sh
        if not b & 0x80:
            return r, off
        sh += 7


class Dex:
    def __init__(self, data):
        self.d = data
        (self.string_ids_size, self.string_ids_off,
         self.type_ids_size, self.type_ids_off,
         self.proto_ids_size, self.proto_ids_off,
         self.field_ids_size, self.field_ids_off,
         self.method_ids_size, self.method_ids_off,
         self.class_defs_size, self.class_defs_off) = struct.unpack_from('<12I', data, 56)
        self.strings = self._strings()
        self.types = [self.strings[struct.unpack_from('<I', data, self.type_ids_off + 4 * i)[0]]
                      for i in range(self.type_ids_size)]
        self.protos = self._protos()
        self.methods = self._methods()

    def _strings(self):
        out = []
        for i in range(self.string_ids_size):
            off = struct.unpack_from('<I', self.d, self.string_ids_off + 4 * i)[0]
            _, off = uleb(self.d, off)  # utf16 length
            end = self.d.index(b'\0', off)
            out.append(self.d[off:end].decode('utf-8', 'replace'))
        return out

    def _type_list(self, off):
        if off == 0:
            return []
        n = struct.unpack_from('<I', self.d, off)[0]
        return [self.types[struct.unpack_from('<H', self.d, off + 4 + 2 * i)[0]] for i in range(n)]

    def _protos(self):
        out = []
        for i in range(self.proto_ids_size):
            ret_idx, params_off = struct.unpack_from('<II', self.d, self.proto_ids_off + 12 * i + 4)
            out.append((self.types[ret_idx], self._type_list(params_off)))
        return out

    def _methods(self):
        out = []
        for i in range(self.method_ids_size):
            cls, proto, name = struct.unpack_from('<HHI', self.d, self.method_ids_off + 8 * i)
            ret, params = self.protos[proto]
            ps = ', '.join(params)
            out.append((self.types[cls], self.strings[name], f'({ps}){ret}'))
        return out

    def classes(self):
        for i in range(self.class_defs_size):
            (cls_idx, access, super_idx, _iface, _src, _ann,
             class_data_off, _static_values) = struct.unpack_from('<8I', self.d, self.class_defs_off + 32 * i)
            cname = self.types[cls_idx]
            methods = []
            if class_data_off:
                off = class_data_off
                sf, off = uleb(self.d, off)
                inf, off = uleb(self.d, off)
                dm, off = uleb(self.d, off)
                vm, off = uleb(self.d, off)
                for _ in range(sf + inf):
                    _, off = uleb(self.d, off)
                    _, off = uleb(self.d, off)
                for count in (dm, vm):
                    midx = 0
                    for _ in range(count):
                        diff, off = uleb(self.d, off)
                        flags, off = uleb(self.d, off)
                        code_off, off = uleb(self.d, off)
                        midx += diff
                        methods.append((midx, flags, code_off))
            yield cname, access, methods


def main():
    path = sys.argv[1]
    pats = sys.argv[2:]
    data = open(path, 'rb').read()
    dex = Dex(data)
    for cname, access, methods in dex.classes():
        rows = []
        for midx, flags, code_off in methods:
            mclass, mname, proto = dex.methods[midx]
            text = f'{cname}->{mname}{proto}'
            if not pats or any(p in text for p in pats):
                kind = 'native' if flags & 0x100 else 'code' if code_off else 'abstract'
                rows.append(f'  [{"native" if kind == "native" else kind:8}] {mname}{proto}')
        if rows:
            print(f'class {cname} (access 0x{access:x})')
            print('\n'.join(rows))


if __name__ == '__main__':
    main()
