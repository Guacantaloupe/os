import struct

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

# ---- function table from .pdata --------------------------------------
p = [s for s in secs if s[0] == '.pdata'][0]
funcs = []
for off in range(0, p[2], 12):
    begin, end, unwind = struct.unpack_from('<III', b, p[3] + off)
    if begin:
        funcs.append((begin, end, unwind))
# fix duplicates (chained entries share begin==end)
funcs = [(s, e, u) for (s, e, u) in funcs if e > s]
funcs.sort()

def func_of(rva):
    for s, e, u in funcs:
        if s <= rva < e:
            return s, e
    return None

# ---- collect lea xrefs ----------------------------------------------
text = read(0x1000, 0x5000)
xrefs = {}
for p2 in range(len(text) - 7):
    if text[p2] in (0x48, 0x4C) and text[p2+1] == 0x8D and (text[p2+2] & 0xC7) == 0x05:
        disp = struct.unpack_from('<i', text, p2 + 3)[0]
        tgt = 0x1000 + p2 + 7 + disp
        xrefs.setdefault(tgt, []).append(0x1000 + p2)

def cstr(rva):
    o = rva_to_off(rva)
    e = b.find(b'\0', o)
    return b[o:e].decode('latin1', 'replace')

byfunc = {}
for tgt, sites in xrefs.items():
    if not (0x7000 <= tgt < 0x8000):
        continue
    s = cstr(tgt)
    if not s or len(s) < 6:
        continue
    for site in sites:
        f = func_of(site)
        if f:
            byfunc.setdefault(f[0], set()).add(s)

print("=== .pdata function table (%d real functions) ===" % len(funcs))
for s, e, u in funcs:
    print("  %#07x .. %#07x  (%5d bytes)" % (s, e, e - s))

print("\n=== functions with assert/reference strings ===")
for fs in sorted(byfunc):
    f = func_of(fs)
    print("  func %#07x..%#07x (%d bytes):" % (f[0], f[1], f[1] - f[0]))
    for st in sorted(byfunc[fs]):
        print("      | %s" % st)
