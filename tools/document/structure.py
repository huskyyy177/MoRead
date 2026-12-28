"""MoRead document representation. Offsets are UTF-16, rectangles normalized XYWH."""
from base64 import b64encode
from collections import Counter
from io import BytesIO
import json
import math
import re
from statistics import median

import pymupdf as pdf
from PIL import Image, ImageChops, ImageFilter, ImageOps

MAX_SOURCE = 512 << 20
pdf.TOOLS.mupdf_display_warnings(False)
pdf.TOOLS.mupdf_display_errors(False)


def open_pdf(stream,edit=False):
    stream.seek(0,2)
    if stream.tell()>MAX_SOURCE:
        raise ValueError('PDF exceeds the 512 MiB document worker limit')
    stream.seek(0)
    doc = pdf.open(stream=stream.read(), filetype='pdf')
    if doc.needs_pass or doc.metadata.get('encryption') or not doc.permissions & pdf.PDF_PERM_COPY:
        raise ValueError("PDF content is restricted")
    if edit and (not doc.permissions & pdf.PDF_PERM_MODIFY or doc.get_sigflags()>0):
        raise ValueError("PDF editing is restricted or the PDF contains signature fields")
    if not 1 <= len(doc) <= 50000:
        raise ValueError('Invalid page count')
    return doc


def ulen(text):
    return len(text.encode('utf-16-le')) // 2


def plain(text):
    return re.sub(r'\s+', ' ', text).strip()


def area(box):
    return box[2] * box[3]


def union(boxes):
    if not boxes:
        return []
    x, y = min(b[0] for b in boxes), min(b[1] for b in boxes)
    return [x,y,max(b[0]+b[2] for b in boxes)-x,max(b[1]+b[3] for b in boxes)-y]


def normalized(rect, page):
    if page.rotation:
        rect = pdf.Rect(rect)*page.rotation_matrix
    x,y,r,b = rect
    w,h=page.rect.width,page.rect.height
    x,y,r,b=max(0,min(1,x/w)),max(0,min(1,y/h)),max(0,min(1,r/w)),max(0,min(1,b/h))
    return [round(number,6) for number in (x,y,max(0,r-x),max(0,b-y))]


def png(picture):
    stream = BytesIO()
    picture.save(stream,format='PNG')
    return 'data:image/png;base64,' + b64encode(stream.getvalue()).decode('ascii')


def render(page, edge=1300, box=None):
    clip = page.rect
    if box:
        x,y,w,h=box
        clip = clip & pdf.Rect(x*clip.width,y*clip.height,(x+w)*clip.width,(y+h)*clip.height)
    if clip.is_empty:
        raise ValueError("Empty region")
    factor = min(4, edge/max(1,clip.width,clip.height))
    pix=page.get_pixmap(matrix=pdf.Matrix(factor,factor),clip=clip,alpha=False,annots=False)
    return Image.frombytes("RGB",(pix.width,pix.height),pix.samples)


def clean_scan(im, clean=False, split=False):
    # Ignore scanner frame strips, estimate local paper illumination and
    # separate facing leaves at the quietest gutter near the physical centre.
    gray=im.convert('L')
    w,h=gray.size
    if clean:
        thumb=gray.resize((max(2,w//16),max(2,h//16)), Image.Resampling.BOX)
        paper=thumb.filter(ImageFilter.MaxFilter(7)).filter(ImageFilter.GaussianBlur(2)).resize((w,h))
        gray=ImageChops.subtract(gray,paper,offset=248)
        im=ImageOps.autocontrast(gray,cutoff=(.08,.5)).convert('RGB')
    mask=gray.point(lambda v: 255 if v<185 else 0)
    width=mask.resize((w,1),Image.Resampling.BOX)
    height=mask.resize((1,h),Image.Resampling.BOX)
    def clip(a,b):
        while a < b-4 and width.getpixel((a,0)) > 180: a+=1
        while b > a+4 and width.getpixel((b-1,0)) > 180: b-=1
        top,bottom=0,h
        while top<h-4 and height.getpixel((0,top)) > 180: top+=1
        while bottom>top+4 and height.getpixel((0,bottom-1)) > 180: bottom-=1
        hit=mask.crop((a,top,b,bottom)).getbbox()
        if not hit: return im.crop((a,top,b,bottom))
        x,y,r,s=hit
        return im.crop((max(a,x+a-14),max(top,y+top-14),min(b,a+r+14),min(bottom,top+s+14)))
    if split and w>1.10*h:
        gutter=min(range(int(w*.43),int(w*.57)+1),
                   key=lambda i: width.getpixel((i,0)) + 45*abs(i/w-.5))
        return [clip(0,gutter),clip(gutter,w)]
    return [clip(0,w)]


def sort_columns(blocks):
    """Detect persistent gutters. Spanning headings and figures partition bands."""
    if len(blocks) < 2 or any(not b.get('box') for b in blocks):
        return blocks
    def top(b): return b['box'][1], b['box'][0]
    narrow=[b['box'] for b in blocks if .07<b['box'][2]<.58]
    candidates=[]
    for i in range(20,81):
        at=i/100
        left=[r for r in narrow if r[0]+r[2]<=at+.005]
        right=[r for r in narrow if r[0]>=at-.005]
        if not left or not right: continue
        span=len(narrow)-len(left)-len(right)
        if span>len(narrow)*.15: continue
        gap=min(r[0] for r in right)-max(r[0]+r[2] for r in left)
        overlap=min(max(r[1]+r[3] for r in arr) for arr in (left,right))-max(min(r[1] for r in arr) for arr in (left,right))
        if gap<.008 or overlap<=0: continue
        center=(min(r[0] for r in right)+max(r[0]+r[2] for r in left))/2
        candidates.append((min(len(left),len(right))-span*4-abs(at-center),center))
    if not candidates:
        return sorted(blocks,key=top)
    gutters=[]
    for _,x in sorted(candidates,reverse=True):
        if all(abs(other-x)>.17 for other in gutters): gutters.append(x)
        if len(gutters)==3: break
    gutters.sort()
    def column(b):
        x,_,w,_=b['box']
        return sum(x+w/2>g for g in gutters)
    result,band=[],[]
    def flush():
        for block in sorted(band,key=lambda b:(column(b),top(b))):
            block['column']=column(block)
            result.append(block)
        band.clear()
    for b in sorted(blocks,key=top):
        x,_,w,_=b['box']
        if any(x+.015<g<x+w-.015 for g in gutters):
            flush()
            result.append(b)
        else: band.append(b)
    flush()
    return result


def pdf_blocks(page, detailed=False):
    raw = page.get_text('rawdict',flags=pdf.TEXTFLAGS_RAWDICT & ~pdf.TEXT_PRESERVE_IMAGES,sort=False)
    result=[]
    sizes=Counter()
    offset=0
    for block in raw['blocks']:
        if block['type']!=0: continue
        lines,runs,coords=[],[],[]
        length=0
        for line in block['lines']:
            if lines: length+=1
            text=[]
            for span in line['spans']:
                start=length
                for char in span['chars']:
                    content=char['c'].replace('\x00','')
                    if not content: continue
                    text.append(content)
                    count=ulen(content)
                    if detailed:
                        coords.append([length,length+count,*normalized(char['bbox'],page)])
                    length+=count
                if length>start:
                    size=round(span['size'],1)
                    sizes[size]+=length-start
                    runs.append(dict(start=start,end=length,font=span['font'][:120],size=size,
                                     color='#%06x'%(span['color']&0xffffff),flags=span['flags']))
            lines.append(''.join(text))
        body='\n'.join(lines)
        if not body.strip() or not runs: continue
        style=max(runs,key=lambda r:r['end']-r['start'])
        b=dict(type='text',text=body,box=normalized(block['bbox'],page),start=offset,end=offset+length,
               style=style,source='pdf')
        if detailed: b.update(runs=runs,glyphs=coords)
        result.append(b)
        offset+=length+1
    typical=sizes.most_common(1)[0][0] if sizes else 11
    for b in result:
        size=b['style']['size']
        if len(b['text'])<=180 and (size>1.17*typical or (size>=typical and b['style']['flags'] & 16 and len(b['text'])<84)):
            b['type']='paragraph_title'
            b['level']=1 if size>1.45*typical else 2 if size>1.2*typical else 3
        if re.search(r'(?:math|symbol|cmsy|cmex)',b['style']['font'],re.I) or re.search(r'[∫∑∂√∇∏≤≥∞]',b['text']):
            b['type']='display_formula'
    for info in page.get_image_info():
        box=normalized(info['bbox'],page)
        if area(box)<.002 or (result and area(box)>.77): continue
        result.append(dict(type='image',source='pdf',text='',box=box))
    return result


def snapshot_blocks(row,detailed=False):
    body=row.get('text','')
    raw=body.encode('utf-16-le')
    def portion(start,end):
        return raw[start*2:end*2].decode('utf-16-le','replace')
    source=row.get('source','ocr')
    spans=row.get('spans',[])
    marks=row.get('uncertain',[])
    result=[]
    intervals=[]
    def add(start,end,region=None):
        region=region or {}
        keep=start>=0 and end>start and end*2<=len(raw)
        text=portion(start,end) if keep else ''
        kind=region.get('type','text')
        b=dict(type=kind,text=text,source=source,start=start,end=end,corrected=row.get('corrected',False))
        for attr in ('tsv','latex','cells','confidence','level'):
            if attr in region: b[attr]=region[attr]
        if 'x' in region: b['box']=[region.get(k,0) for k in ('x','y','w','h')]
        if keep:
            points=[s for s in spans if start<=s[0]<end]
            if points and not b.get('box'): b['box']=union([s[2:6] for s in points])
            if detailed:
                b['glyphs']=[[a-start,z-start,*box] for a,z,*box in points]
            if marks: b['uncertain']=[[a-start,z-start,c] for a,z,c in marks if start<=a<end]
        if text.strip() or kind in ('image','table','chart','display_formula') or b.get('latex') or b.get('tsv'):
            result.append(b)
    for region in row.get('blocks',[]):
        start,end=region.get('start',-1),region.get('end',-1)
        add(start,end,region)
        if 0<=start<end<=len(raw)//2: intervals.append((start,end))
    cursor=0
    for lo,hi in sorted(intervals)+[(len(raw)//2,len(raw)//2)]:
        if cursor<lo:
            text=portion(cursor,lo)
            for line in text.splitlines(keepends=True):
                n=ulen(line.rstrip('\r\n'))
                if n: add(cursor,cursor+n)
                cursor+=ulen(line)
        cursor=max(cursor,hi)
    if source!='ocr': result.sort(key=lambda b:b['start'])
    return result
