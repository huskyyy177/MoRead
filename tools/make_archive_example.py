"""Build a tagged, fictional tide record with a CSV and an incremental index.

Run with MoRead's document Python. The CJK font is the Apache-2.0-licensed
Droid Sans Fallback in MuPDF. No system fonts or network access are needed.
"""
from pathlib import Path

import pymupdf as pdf


DEST = Path(__file__).resolve().parents[1] / 'examples' / 'Harbor-Record.pdf'
INK = '0.08 0.18 0.20'
TEAL = '0.02 0.33 0.32'
MUTED = '0.28 0.36 0.37'
ORANGE = '0.66 0.25 0.09'
HEIGHT = 720
font = pdf.Font('cjk')
doc = pdf.open()
page = doc.new_page(width=540,height=HEIGHT)
page.insert_font(fontname='Tide',fontbuffer=font.buffer)
root = doc.pdf_catalog()
sections = []
content = []


def create(body, data=None):
    index = doc.get_new_xref()
    doc.update_object(index,body)
    if data is not None:
        doc.update_stream(index,data)
    return index


def literal(value):
    return '<feff'+value.encode('utf-16-be').hex()+'>'


def text(value, x, y, size, color=INK):
    glyphs = [font.has_glyph(ord(c)) for c in value]
    if not all(glyphs):
        raise ValueError('Missing glyph in '+value)
    codes = ''.join(f'{g:04x}' for g in glyphs)
    return f'BT {color} rg /Tide {size} Tf 1 0 0 1 {x} {HEIGHT-y} Tm <{codes}> Tj ET'


def mark(role, paint, alt=''):
    if role=='Artifact':
        content.append('/Artifact BMC\n'+paint+'\nEMC')
    else:
        i=len(sections)
        sections.append((role,alt))
        content.append(f'/{role} <</MCID {i}>> BDC\n{paint}\nEMC')


def rect(x, y, w, h, color):
    return f'{color} rg {x} {HEIGHT-y-h} {w} {h} re f'


def path(points):
    return ' '.join(f'{x} {HEIGHT-y} '+('m' if i==0 else 'l') for i,(x,y) in enumerate(points))


mark('Artifact','\n'.join([rect(0,0,540,720,'0.986 0.986 0.972'),rect(0,0,540,7,TEAL),
     rect(40,37,5,11,ORANGE),rect(49,31,5,17,TEAL),rect(58,25,5,23,TEAL),
     text('M O R E A D    /    A R C H I V E',74,45,9,TEAL),text('FIELD NOTE    07',415,45,10,MUTED)]))
mark('H1',text('港湾潮位观测记录',38,106,32))
mark('P',text('北岸观测站    /    2026 年 8 月 18 日    /    单位为米',40,139,12,MUTED))
mark('Artifact',rect(40,163,460,1,'0.77 0.83 0.80'))
mark('H2',text('两次潮峰相隔约十二小时',40,205,19,TEAL))
mark('P',text('第一次高潮在清晨六点，第二次在傍晚六点。两次记录的峰值相差 0.3 米。',40,231,11))
samples = [(0,.7),(2,1.4),(4,2.6),(6,3.2),(8,2.5),(10,1.3),(12,.5),(14,1.1),
           (16,2.4),(18,2.9),(20,2.2),(22,1.2),(24,.7)]
points=[(70+h*17,round(431-43*v,1)) for h,v in samples]
figure=[rect(40,255,460,221,'0.94 0.96 0.94')]
for level in range(4):
    y=431-level*43
    figure.extend([text(str(level),51,y+4,9,MUTED),rect(70,y,408,.45,'0.69 0.77 0.76')])
for hour in (0,6,12,18,24):
    figure.append(text(f'{hour:02}:00',58+17*hour,454,9,MUTED))
figure.append('0.73 0.88 0.84 rg '+path([(70,431),*points,(478,431)])+' h f')
figure.append(f'{TEAL} RG 2.6 w 1 j '+path(points)+' S')
for i in (3,9):
    x,y=points[i]
    figure.extend([rect(x-3.5,y-3.5,7,7,ORANGE),text(f'{samples[i][1]} m',x-13,y-11,11,ORANGE)])
mark('Figure','\n'.join(figure),'折线图。零时潮位 0.7 米，六时升至 3.2 米，正午降至 0.5 米，十八时升至 2.9 米，午夜回到 0.7 米。')
mark('H2',text('关于这份记录',40,521,18,TEAL))
mark('P',text('观测表每两小时记录一次潮位，全天共十三个数据点。附件 tides.csv 含原始数值。',40,549,11))
mark('P',text('这些数据用于演示文档检查和归档，均为虚构，请勿用于航行。',40,572,11))
mark('Artifact',rect(40,634,460,1,'0.77 0.83 0.80'))
mark('P',text('在墨阅按 Ctrl + Shift + I 可查看本页的结构、附件和修订记录。',40,661,10,MUTED))
mark('Artifact',text('01   /   01',456,661,10,MUTED))
page.set_contents(create('<<>>','\n'.join(content).encode('ascii')))
doc.xref_set_key(page.xref,'Tabs','/S')
doc.xref_set_key(page.xref,'StructParents','0')

tree=create('<<>>')
reading=create('<<>>')
refs=[]
for i,(role,alt) in enumerate(sections):
    description=' /Alt '+literal(alt) if alt else ''
    ref=create(f'<</Type/StructElem/S/{role}/P {reading} 0 R/Pg {page.xref} 0 R/K {i}{description}>>')
    refs.append(f'{ref} 0 R')
children='['+' '.join(refs)+']'
parents=create(f'<</Nums [0 {children}]>>')
doc.update_object(reading,f'<</Type/StructElem/S/Document/P {tree} 0 R/K {children}>>')
doc.update_object(tree,f'<</Type/StructTreeRoot/K [{reading} 0 R]/ParentTree {parents} 0 R/ParentTreeNextKey 1>>')
for key,value in (('StructTreeRoot',f'{tree} 0 R'),('MarkInfo','<</Marked true>>'),('Lang','(zh-CN)')):
    doc.xref_set_key(root,key,value)

csv=('hour,level_m\r\n'+''.join(f'{h},{v}\r\n' for h,v in samples)).encode('ascii')
stream=create(f'<</Type/EmbeddedFile/Subtype/text#2Fcsv/Params<</Size {len(csv)}/ModDate(D:20260818120000Z)>>>>',csv)
file=create(f'<</Type/Filespec/F(tides.csv)/UF(tides.csv)/Desc(Fictional tide data)/AFRelationship/Data'
            f'/EF<</F {stream} 0 R/UF {stream} 0 R>>>>')
doc.xref_set_key(root,'Names',f'<</EmbeddedFiles<</Names [(tides.csv) {file} 0 R]>>>>')
doc.xref_set_key(root,'AF',f'[{file} 0 R]')
doc.set_metadata(dict(title='港湾潮位观测记录',author='MoRead',subject='北岸观测站',creator='MoRead examples'))
doc.subset_fonts()
doc.save(DEST,garbage=2,deflate=True)
doc.close()
# One deliberately incremental metadata revision in the same sample.
with pdf.open(DEST) as final:
    final.set_metadata(dict(final.metadata,subject='北岸观测站 · 已核对',modDate='D:20260820080000Z'))
    final.saveIncr()
