"""Hleb Sans: Onest (OFL, hleb_font_OFL.txt) as two static fonts GDI can load, regular and semibold.

Run: python3 make_hleb_font.py "Onest[wght].ttf" .   (fontTools)
"""
import sys
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
src,out=sys.argv[1:3]
for wght,style,bold in ((400,'Regular',0),(600,'Bold',1)):
    f=TTFont(src)
    f=instantiateVariableFont(f,{'wght':wght})
    n=f['name']; keep=[r for r in n.names if r.nameID in (0,13,14)]; n.names=keep
    for i,s in ((1,'Hleb Sans'),(2,style),(3,f'HlebSans-{style}'),(4,f'Hleb Sans {style}'),(6,f'HlebSans-{style}')):
        n.setName(s,i,3,1,0x409)
    if 'STAT' in f: del f['STAT']
    o=f['OS/2']; o.usWeightClass=700 if bold else 400
    o.fsSelection=(o.fsSelection&~0x61)|(0x20 if bold else 0x40); f['head'].macStyle=bold
    for t in ('GPOS','GSUB','GDEF'):
        if t in f: del f[t]      # GDI reads none of them
    f.save(f'{out}/hleb_{style.lower()}.ttf')
