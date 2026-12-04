import re, sys
base = 0x140000000
lines = open('_dis.txt', encoding='utf-8', errors='replace').read().splitlines()
lo = int(sys.argv[1], 16); hi = int(sys.argv[2], 16)
for ln in lines:
    m = re.match(r'\s*([0-9a-f]+):\s*(.*)', ln)
    if not m:
        continue
    a = int(m.group(1), 16) - base
    if lo <= a < hi:
        print("%#08x  %s" % (a, m.group(2)))
