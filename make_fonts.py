# Builds anti-aliased VLW fonts (the format LovyanGFX reads) from Roboto.
import sys,struct,font_roboto
from PIL import Image,ImageDraw,ImageFont
asc=[chr(c) for c in range(33,127)]+['\u00b0']
def vlw(path,size,chars):
    f=ImageFont.truetype(path,size); a,d=f.getmetrics(); heads=b''; bits=b''
    for ch in sorted(set(chars)):
        l,t,r,b=f.getbbox(ch,anchor='ls'); w,h=max(1,r-l),max(1,b-t)
        im=Image.new('L',(w,h)); ImageDraw.Draw(im).text((-l,-t),ch,font=f,fill=255,anchor='ls')
        heads+=struct.pack('>7i',ord(ch),h,w,round(f.getlength(ch)),-t,l,0); bits+=im.tobytes()
    return struct.pack('>6i',len(set(chars)),11,size,0,a,d)+heads+bits
o='// Roboto (Apache License 2.0), converted to anti-aliased VLW fonts by make_fonts.py.\n#pragma once\n#include <stdint.h>\n'
for name,p,s,c in (('FONT_HEAD',font_roboto.RobotoMedium,22,asc),('FONT_BODY',font_roboto.Roboto,17,asc),('FONT_SMALL',font_roboto.Roboto,14,asc)):
    b=vlw(p,s,c); print(name,len(b)); o+=f'const uint8_t {name}[] = {{'+','.join(map(str,b))+'};\n'
open(sys.argv[1],'w',newline='\n').write(o)
