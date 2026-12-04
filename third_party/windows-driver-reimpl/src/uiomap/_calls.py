import struct, re, collections

PATH = r"C:\Windows\system32\DriverStore\FileRepository\uiomap.inf_amd64_16bca85dc6b65e2c\uiomap.sys"
b = open(PATH, 'rb').read()
pe = struct.unpack_from('<I', b, 0x3c)[0]
nsec = struct.unpack_from('<H', b, pe + 6)[0]
optsz = struct.unpack_from('<H', b, pe + 20)[0]
base = struct.unpack_from('<Q', b, pe + 24 + 24)[0]
entry = struct.unpack_from('<I', b, pe + 24 + 16)[0]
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

lines = open('_dis.txt', encoding='utf-8', errors='replace').read().splitlines()
calls = collections.defaultdict(set)
impsites = collections.defaultdict(set)
for ln in lines:
    m = re.match(r'\s*([0-9a-f]+):\s*(.*)', ln)
    if not m:
        continue
    addr = int(m.group(1), 16) - base
    rest = m.group(2)
    if not re.search(r'\b(call|jmp)\b', rest):
        continue
    f = func_of(addr)
    if not f:
        continue
    cm = re.search(r'#\s*0x([0-9a-f]+)', rest)
    if cm and 'PIT' not in rest:
        tgt = int(cm.group(1), 16) - base
        # only trust when it is a memory operand
        if 'QWORD PTR [rip' in rest or 'PTR [rip' in rest:
            if tgt in iat:
                impsites[f].add(iat[tgt])
            continue
    dm = re.search(r'\bcall\s+0x([0-9a-f]+)', rest)
    if dm:
        calls[f].add(int(dm.group(1), 16) - base)

print("AddressOfEntryPoint = %#x" % entry)
print("=== .pdata functions + imported API per function ===")
for s, e in funcs:
    imps = ", ".join(sorted(impsites.get((s, e), [])))
    print("  %#07x..%#07x (%4d) %s" % (s, e, e - s, imps))

print("\n=== direct call graph ===")
for s, e in funcs:
    tg = sorted(calls.get((s, e), set()))
    if tg:
        print("  %#07x -> %s" % (s, ", ".join("%#x" % t for t in tg)))

