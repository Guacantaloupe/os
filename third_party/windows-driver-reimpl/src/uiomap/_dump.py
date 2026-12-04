import struct
PATH = r"C:\Windows\system32\DriverStore\FileRepository\uiomap.inf_amd64_16bca85dc6b65e2c\uiomap.sys"
b=open(PATH,'rb').read()
pe=struct.unpack_from('<I',b,0x3c)[0]; ns=struct.unpack_from('<H',b,pe+6)[0]; osz=struct.unpack_from('<H',b,pe+20)[0]
base=struct.unpack_from('<Q',b,pe+24+24)[0]
secs=[]
so=pe+24+osz
for i in range(ns):
    o=so+i*40; nm=b[o:o+8].rstrip(b'\0').decode('latin1'); vsz,va,rsz,ro=struct.unpack_from('<IIII',b,o+8); secs.append((nm,va,vsz,ro,rsz))
def off(rva):
    for nm,va,vsz,ro,rsz in secs:
        if va<=rva<va+max(vsz,rsz) and rva-va<rsz: return ro+rva-va
def dump(rva,n,label):
    o=off(rva); print("--- %s @ rva %#x ---"%(label,rva))
    for i in range(0,n,16):
        chunk=b[o+i:o+i+16]
        hx=' '.join('%02x'%c for c in chunk)
        asc=''.join(chr(c) if 32<=c<127 else '.' for c in chunk)
        print("  %#07x  %-47s  %s"%(rva+i,hx,asc))
dump(0x7000,0x30,".rdata head: UNICODE_STRINGs + loadcfg")
print("sddl len bytes:", b[off(0x7010):off(0x7018)].hex())
for nm,va,vsz,ro,rsz in secs:
    if nm in ('.data','.bss','PAGE'):
        pass
dump(0x90f0,0x120,".data globals 0x90f0")
dump(0x91c0,0xc0,".data globals 0x91c0")
dump(0x9250,0x40,".data globals 0x9250")
dump(0x9510,0x30,".data globals 0x9510 (beyond vsz?)")
