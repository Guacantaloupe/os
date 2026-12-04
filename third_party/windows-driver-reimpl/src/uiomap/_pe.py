import struct, sys, re

PATH = r"C:\Windows\system32\DriverStore\FileRepository\uiomap.inf_amd64_16bca85dc6b65e2c\uiomap.sys"
b = open(PATH, 'rb').read()
pe = struct.unpack_from('<I', b, 0x3c)[0]
nsec = struct.unpack_from('<H', b, pe + 6)[0]
optsz = struct.unpack_from('<H', b, pe + 20)[0]
base = struct.unpack_from('<Q', b, pe + 24 + 24)[0]
secs = []
so = pe + 24 + optsz
for i in range(nsec):
    o = so + i * 40
    name = b[o:o+8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, ro = struct.unpack_from('<IIII', b, o + 8)
    secs.append((name, va, vsz, ro, rsz))

def rva_to_off(rva):
    for name, va, vsz, ro, rsz in secs:
        if va <= rva < va + max(vsz, rsz):
            if rva - va < rsz:
                return ro + (rva - va)
    return None

def sec_of(rva):
    for name, va, vsz, ro, rsz in secs:
        if va <= rva < va + max(vsz, rsz):
            return name
    return None

def read(rva, n):
    o = rva_to_off(rva)
    return b[o:o+n]

print("ImageBase %#x" % base)
for s in secs:
    print("  %-9s va=%#07x vsz=%#07x raw=%#07x rsz=%#07x" % s)

text_name, text_va, text_vsz, text_ro, text_rsz = secs[0]
text = b[text_ro:text_ro+text_rsz]

# ---- RIP-relative xref scan -------------------------------------------
xrefs = {}
for p in range(len(text) - 7):
    if text[p] in (0x48, 0x4C) and text[p+1] == 0x8D and (text[p+2] & 0xC7) == 0x05:
        disp = struct.unpack_from('<i', text, p + 3)[0]
        insn_va = text_va + p
        tgt = insn_va + 7 + disp
        if 0 < tgt < 0x20000:
            xrefs.setdefault(tgt, []).append(insn_va)

# also non-REX lea (48-less) : 8D 0D/15/1D/05/25/2D/35/3D
for p in range(len(text) - 6):
    if text[p] == 0x8D and (text[p+1] & 0xC7) == 0x05:
        disp = struct.unpack_from('<i', text, p + 2)[0]
        insn_va = text_va + p
        tgt = insn_va + 6 + disp
        if 0 < tgt < 0x20000:
            xrefs.setdefault(tgt, []).append(insn_va)

print("\n=== RIP-relative LEA targets in .rdata/.data (sorted) ===")
for tgt in sorted(xrefs):
    if 0x7000 <= tgt < 0xa000:
        sites = ",".join("%x" % s for s in xrefs[tgt])
        raw = read(tgt, 64)
        asc = ''.join(chr(c) if 32 <= c < 127 else '.' for c in raw)
        u = raw.decode('utf-16le', 'replace')
        uasc = ''.join(c if 32 <= ord(c) < 127 else '.' for c in u)
        print("%#07x [%s] sites=%s\n    a: %s\n    u: %s" % (tgt, sec_of(tgt), sites, asc, uasc))

# ---- absolute pointers inside .data/.rdata ----------------------------
print("\n=== 8-byte absolute pointers in .data pointing into image ===")
d_name, d_va, d_vsz, d_ro, d_rsz = [s for s in secs if s[0] == '.data'][0]
for off in range(0, d_rsz - 8, 8):
    v = struct.unpack_from('<Q', b, d_ro + off)[0]
    if base <= v < base + 0x20000:
        rva = v - base
        raw = read(rva, 40)
        asc = ''.join(chr(c) if 32 <= c < 127 else '.' for c in raw)
        print("  .data+%#05x -> %#07x [%s] %s" % (off, rva, sec_of(rva), asc))

print("\n=== all qwords of .data (nonzero) ===")
for off in range(0, d_rsz, 8):
    v = struct.unpack_from('<Q', b, d_ro + off)[0]
    if v:
        print("  +%#05x = %#018x" % (off, v))
