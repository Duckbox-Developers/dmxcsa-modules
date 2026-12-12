#!/usr/bin/env python3
"""print the built-in default of int module params of a (stripped) .ko"""
import struct, sys
d = open(sys.argv[1], 'rb').read(); want = sys.argv[2:]
is64 = d[4] == 2; en = '<' if d[5] == 1 else '>'
if is64:
    shoff, = struct.unpack(en+'Q', d[40:48]); shentsize, shnum, shstrndx = struct.unpack(en+'HHH', d[58:64])
else:
    shoff, = struct.unpack(en+'I', d[32:36]); shentsize, shnum, shstrndx = struct.unpack(en+'HHH', d[46:52])
secs = []
for i in range(shnum):
    o = shoff + i*shentsize
    if is64: name, typ, flags, addr, off, size, link, info, align, entsize = struct.unpack(en+'IIQQQQIIQQ', d[o:o+64])
    else:    name, typ, flags, addr, off, size, link, info, align, entsize = struct.unpack(en+'IIIIIIIIII', d[o:o+40])
    secs.append(dict(name=name, typ=typ, off=off, size=size, link=link, info=info))
strtab = secs[shstrndx]
def sname(s): b = d[strtab['off']+s['name']:]; return b[:b.index(b'\0')].decode()
byname = {sname(s): i for i, s in enumerate(secs)}
pi = byname.get('__param')
if pi is None: sys.exit('no __param section')
def syms(si):
    s = secs[si]; out = []
    n = s['size'] // (24 if is64 else 16)
    for k in range(n):
        o = s['off'] + k*(24 if is64 else 16)
        if is64: nm, info, other, shndx, value, size = struct.unpack(en+'IBBHQQ', d[o:o+24])
        else:    nm, value, size, info, other, shndx = struct.unpack(en+'IIIBBH', d[o:o+16])
        out.append((shndx, value))
    return out
rel = []
for i, s in enumerate(secs):
    if s['typ'] in (4, 9) and s['info'] == pi:      # SHT_RELA / SHT_REL
        st = syms(s['link']); rela = s['typ'] == 4
        es = (24 if rela else 16) if is64 else (12 if rela else 8)
        for k in range(s['size'] // es):
            o = s['off'] + k*es
            if is64:
                roff, rinfo = struct.unpack(en+'QQ', d[o:o+16]); symi = rinfo >> 32
                add = struct.unpack(en+'q', d[o+16:o+24])[0] if rela else struct.unpack(en+'Q', d[secs[pi]['off']+roff:secs[pi]['off']+roff+8])[0]
            else:
                roff, rinfo = struct.unpack(en+'II', d[o:o+8]); symi = rinfo >> 8
                add = struct.unpack(en+'i', d[o+8:o+12])[0] if rela else struct.unpack(en+'I', d[secs[pi]['off']+roff:secs[pi]['off']+roff+4])[0]
            shndx, val = st[symi]
            rel.append((roff, shndx, val + add))
rel.sort()
names = {}
for idx, (roff, shndx, tgt) in enumerate(rel):
    if 0 < shndx < len(secs) and secs[shndx]['typ'] == 1:
        b = d[secs[shndx]['off']+tgt:secs[shndx]['off']+tgt+64]
        s = b[:b.index(b'\0')].decode('latin1') if b'\0' in b else ''
        if s in want or (not want and s.isidentifier()):
            for roff2, sh2, t2 in rel[idx+1:idx+5]:
                if 0 < sh2 < len(secs) and sname(secs[sh2]) in ('.data', '.bss') :
                    v = 0 if secs[sh2]['typ'] == 8 else struct.unpack(en+'i', d[secs[sh2]['off']+t2:secs[sh2]['off']+t2+4])[0]
                    names[s] = v; break
print(' '.join(f'{k}={names.get(k, "?")}' for k in (want or sorted(names))))
