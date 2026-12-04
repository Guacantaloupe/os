import struct, re, collections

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
        if va <= rva < va + max(vsz, rsz) and rva - va < rsz:
            return ro + (rva - va)
    return None
def read(rva, n):
    o = rva_to_off(rva)
    return b[o:o+n] if o is not None else b''
def cstr(rva):
    o = rva_to_off(rva)
    if o is None:
        return ''
    e = b.find(b'\0', o)
    return b[o:e].decode('latin1', 'replace')

p = [s for s in secs if s[0] == '.pdata'][0]
funcs = []
for off in range(0, p[2], 12):
    beg, end, unw = struct.unpack_from('<III', b, p[3] + off)
    if beg and end > beg:
        funcs.append((beg, end))
funcs.sort()
def func_of(rva):
    for s, e in funcs:
        if s <= rva < e:
            return (s, e)
    return None

iat = {}
for line in open('_objdump_x.txt', encoding='utf-8', errors='replace'):
    m = re.match(r'\s+([0-9a-f]{8})\s+<none>\s+([0-9a-f]{4})\s+(\S+)', line)
    if m:
        iat[int(m.group(1), 16)] = m.group(3)

refs = collections.defaultdict(set)   # func -> set of descriptive refs
for ln in open('_dis.txt', encoding='utf-8', errors='replace'):
    m = re.match(r'\s*([0-9a-f]+):\s*(.*?)\s*(?:#\s*0x([0-9a-f]+))?$', ln.rstrip())
    if not m:
        continue
    addr = int(m.group(1), 16) - base
    rest = m.group(2)
    cm = m.group(3)
    f = func_of(addr)
    if not f:
        continue
    if cm:
        tgt = int(cm, 16) - base
        if tgt in iat:
            refs[f].add("IAT:" + iat[tgt])
        elif 0 <= tgt < 0x20000:
            s = cstr(tgt)
            if s and all(32 <= ord(c) < 127 for c in s) and len(s) > 5:
                refs[f].add("STR@%#x %r" % (tgt, s[:90]))
            else:
                refs[f].add("DATA@%#x" % tgt)

print("=== per-function references (all sections) ===")
for s, e in funcs:
    r = sorted(refs.get((s, e), []))
    if r:
        print("\nfunc %#07x..%#07x (%d bytes)" % (s, e, e - s))
        for x in r:
            print("    %s" % x)

print("\n=== search whole file for pointers to .rdata 0x78e0 (SDDL) ===")
for pat in (struct.pack('<Q', base + 0x78e0), struct.pack('<I', 0x78e0), struct.pack('<Q', base + 0x7910)):
    idx = 0
    while True:
        idx = b.find(pat, idx)
        if idx < 0:
            break
        print("  found %s at file off %#x (rva %#x)" % (pat.hex(), idx, idx))
        idx += 1
