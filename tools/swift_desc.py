#!/usr/bin/env python3
"""Inspect Swift type context descriptors in a Mach-O slice (arm64 or x86_64).

Usage: swift_desc.py BINARY [filter]
Lists every type in __swift5_types with its kind, flags, metadata-initialization kind and, for
singleton-initialized types, the cache / incomplete-metadata / completion-function addresses.
Used to check CoMac's swift_getSingletonMetadata trailing-object arithmetic against real binaries.
"""
import struct, sys

CPU_ARM64, CPU_X86_64 = 0x0100000C, 0x01000007


def slice_of(data, want=CPU_ARM64):
    magic = struct.unpack_from('>I', data, 0)[0]
    if magic in (0xCAFEBABE, 0xCAFEBABF):
        n = struct.unpack_from('>I', data, 4)[0]
        wide = magic == 0xCAFEBABF
        for i in range(n):
            if wide:
                ct, _, off, size = struct.unpack_from('>iiQQ', data, 8 + i * 32)
            else:
                ct, _, off, size = struct.unpack_from('>iiII', data, 8 + i * 20)
            if ct == want:
                return data[off:off + size]
        raise SystemExit('arch not found')
    return data


class MachO:
    def __init__(self, d):
        self.d = d
        ncmds = struct.unpack_from('<I', d, 16)[0]
        off = 32
        self.segs, self.sects = [], {}
        for _ in range(ncmds):
            cmd, size = struct.unpack_from('<II', d, off)
            if cmd == 0x19:
                segname = d[off + 8:off + 24].rstrip(b'\0').decode()
                vm, vsz, fo, fsz = struct.unpack_from('<QQQQ', d, off + 24)
                nsect = struct.unpack_from('<I', d, off + 64)[0]
                self.segs.append((vm, vsz, fo, fsz))
                s = off + 72
                for _ in range(nsect):
                    sn = d[s:s + 16].rstrip(b'\0').decode()
                    addr, ssz = struct.unpack_from('<QQ', d, s + 32)
                    so = struct.unpack_from('<I', d, s + 48)[0]
                    self.sects[sn] = (addr, ssz, so)
                    s += 80
            off += size

    def off(self, vm):
        for v, vs, fo, fs in self.segs:
            if v <= vm < v + fs:
                return fo + vm - v
        return None

    def u32(self, vm):
        return struct.unpack_from('<I', self.d, self.off(vm))[0]

    def i32(self, vm):
        return struct.unpack_from('<i', self.d, self.off(vm))[0]

    def rel(self, vm):
        r = self.i32(vm)
        return vm + r if r else 0

    def cstr(self, vm):
        o = self.off(vm)
        if o is None:
            return '?'
        e = self.d.index(b'\0', o)
        return self.d[o:e].decode('utf-8', 'replace')


def main():
    m = MachO(slice_of(open(sys.argv[1], 'rb').read()))
    flt = sys.argv[2] if len(sys.argv) > 2 else None
    addr, size, _ = m.sects['__swift5_types']
    for i in range(0, size, 4):
        p = addr + i
        r = m.i32(p)
        d = p + (r & ~3)
        if r & 3:
            continue  # indirect
        flags = m.u32(d)
        kind = flags & 0x1F
        generic = (flags >> 7) & 1
        kfl = flags >> 16
        name = m.cstr(m.rel(d + 8))
        if flt and flt not in name:
            continue
        init = kfl & 3
        line = f'{d:#x} kind={kind} gen={generic} kflags={kfl:#06x} init={init} {name}'
        if init == 1 and not generic:
            if kind == 16:
                t = d + 44
                if kfl & (1 << 13):
                    t += 4  # resilient superclass
            elif kind in (17, 18):
                t = d + 28
            else:
                t = None
            if t:
                line += (f'\n    cache={m.rel(t):#x} incomplete={m.rel(t + 4):#x} '
                         f'completion={m.rel(t + 8):#x}')
        print(line)


if __name__ == '__main__':
    main()
