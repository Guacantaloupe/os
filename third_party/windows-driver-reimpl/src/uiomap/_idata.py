import struct
PATH=r"C:\Windows\system32\DriverStore\FileRepository\uiomap.inf_amd64_16bca85dc6b65e2c\uiomap.sys"
b=open(PATH,'rb').read()
def dump(rva,n,label):
    print("--- %s rva %#x ---"%(label,rva))
    for i in range(0,n,16):
        c=b[rva+i:rva+i+16]
        print("  %#07x  %-47s  %s"%(rva+i,' '.join('%02x'%x for x in c),''.join(chr(x) if 32<=x<127 else '.' for x in c)))
dump(0xb140,0x60,".idata tail")
# reloc scan for 0xb178
rel=0x10000
print("--- relocs containing 0xb178 ---")
while True:
    page,size=struct.unpack_from('<II',b,rel)
    if size==0: break
    n=(size-8)//2
    for i in range(n):
        e=struct.unpack_from('<H',b,rel+8+i*2)[0]
        t=e&0xfff; typ=e>>12
        if page+t in (0xb178,0xb170,0xb180):
            print("  base %#x type %d rva %#x"%(page,typ,page+t))
    rel+=size
print("--- load config ---")
lc=0x7020
for name,o,sz in [("Size",0,4),("TimeDateStamp",4,4),("GuardCFCheckFunctionPointer",0x70,8),("GuardCFDispatchFunctionPointer",0x78,8),("GuardCFFunctionTable",0x80,8),("GuardCFFunctionCount",0x88,8),("GuardFlags",0x90,4),("SecurityCookie",0x58,8)]:
    v=struct.unpack_from('<Q' if sz==8 else '<I',b,lc+o)[0]
    print("  %-30s = %#x"%(name,v))
