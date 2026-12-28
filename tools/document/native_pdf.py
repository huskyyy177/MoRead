"""Object-preserving PDF exports. Only called in a read-only worker.

The caller commits archive output only after independent veraPDF validation.
Redaction intentionally accepts only a static subset. Never flatten or keep
a partially processed document silently.
"""
from collections import Counter, defaultdict
from datetime import datetime, timezone
import math
import re
import uuid

from lxml import etree
import pymupdf as pdf

from inspector import SOURCE_LIMIT
from inspect_pdf import base_font_candidate, key, signature_fields


class Rejected(Exception):
    pass


def require(ok, code):
    if not ok:
        raise Rejected(code)


def original(source):
    data = source.read(SOURCE_LIMIT+1)
    require(0 < len(data) <= SOURCE_LIMIT, 'SOURCE')
    doc = pdf.open(stream=data, filetype='pdf')
    require(not doc.needs_pass and not doc.is_encrypted and not doc.metadata.get('encryption')
            and not key(doc, -1, 'Encrypt') and doc.permissions & 24 == 24, 'LOCKED')
    require(not doc.is_repaired and 0 < len(doc) <= 5000 and doc.xref_length() <= 300000, 'SOURCE')
    root = doc.pdf_catalog()
    require(not key(doc, root, 'AcroForm/XFA') and not key(doc, root, 'Perms')
            and doc.get_sigflags() <= 0 and not signature_fields(doc, len(data))['signatures'], 'LOCKED')
    return doc


def xmp(doc, profile, info=None):
    """Merge into the source packet. Never replace a malformed packet with a blank one."""
    ns = {'x': 'adobe:ns:meta/', 'rdf': 'http://www.w3.org/1999/02/22-rdf-syntax-ns#',
          'pdfaid': 'http://www.aiim.org/pdfa/ns/id/', 'dc': 'http://purl.org/dc/elements/1.1/',
          'xmp': 'http://ns.adobe.com/xap/1.0/', 'xmpMM': 'http://ns.adobe.com/xap/1.0/mm/',
          'pdfuaid': 'http://www.aiim.org/pdfua/ns/id/', 'pdf': 'http://ns.adobe.com/pdf/1.3/'}

    def t(prefix, tag):
        return '{'+ns[prefix]+'}'+tag

    packet = doc.get_xml_metadata()
    if packet:
        require(len(packet) <= 4 << 20 and not re.search(r'<!DOCTYPE|<!ENTITY',packet,re.I), 'XMP')
        try:
            source = etree.fromstring(packet.encode(),etree.XMLParser(load_dtd=False,
                resolve_entities=False, no_network=True, huge_tree=False))
        except (etree.XMLSyntaxError, ValueError):
            raise Rejected('XMP') from None
        require(sum(1 for _ in source.iter())<=50000, 'XMP')
        rdf = source if source.tag==t('rdf','RDF') else source.find(t('rdf','RDF'))
        require(rdf is not None, 'XMP')
        if source is rdf:
            tree = etree.Element(t('x','xmpmeta'), nsmap=ns)
            tree.append(rdf)
        else:
            tree = source
    else:
        require(not key(doc,doc.pdf_catalog(),'Metadata'), 'XMP')
        tree = etree.Element(t('x','xmpmeta'), nsmap=ns)
        rdf = etree.SubElement(tree,t('rdf','RDF'))
    about = t('rdf','about')
    descriptions = list(rdf.findall(t('rdf','Description')))
    target = next((desc.get(about,'') for desc in descriptions), '')
    descriptions = [desc for desc in descriptions if desc.get(about,'')==target]

    def exists(name):
        # Empty properties (in particular Qt's xmp:CreatorTool="") still
        # occupy a key. Adding a second copy would invalidate the packet.
        return any(name in d.attrib or d.find(name) is not None for d in descriptions)

    # Converting a copy does not certify other historical subset declarations.
    ids = (ns['pdfaid'],ns['pdfuaid'],'http://www.npes.org/pdfx/ns/id/',
           'http://www.aiim.org/pdfvt/ns/id/')
    refresh = {t('xmp','ModifyDate'),t('xmp','MetadataDate'),t('xmpMM','InstanceID'),t('pdf','Producer')}
    if info is not None and profile[0] in ('1','2','3'):
        # Some producers use Adobe's newer pdf:Trapped property even when
        # targeting an older XMP vocabulary. Keep it as the PDF name entry.
        trapped = t('pdf','Trapped')
        values = {key(doc,-1,'Info/Trapped').lstrip('/')}
        for desc in descriptions:
            values.update([desc.get(trapped,''),desc.findtext(trapped,'')])
        values.discard('')
        require(len(values)<=1 and values <= {'True','False','Unknown'}, 'XMP')
        if values:
            info['Trapped'] = values.pop()
        refresh.add(trapped)

    def outdated(name):
        return name in refresh or etree.QName(name).namespace in ids

    for desc in descriptions:
        for name in list(desc.attrib):
            if outdated(name):
                del desc.attrib[name]
        for node in list(desc):
            if isinstance(node.tag,str) and outdated(node.tag):
                desc.remove(node)
    description = etree.SubElement(rdf,t('rdf','Description'),nsmap=ns)
    description.set(about,target)
    ua = profile.startswith('ua')
    if ua:
        description.set(t('pdfuaid','part'),profile[-1])
        if profile=='ua2':
            description.set(t('pdfuaid','rev'),'2024')
    else:
        description.set(t('pdfaid','part'),profile[0])
        if profile[0]=='4':
            description.set(t('pdfaid','rev'),'2020')
        if len(profile)>1:
            description.set(t('pdfaid','conformance'),profile[1].upper())

    meta = doc.metadata
    for field, tag, container in [('title','title','Alt'), ('author','creator','Seq'),
                                   ('subject','description','Alt')]:
        if meta.get(field) and not exists(t('dc',tag)):
            require(len(meta[field])<=65536, 'XMP')
            item = etree.SubElement(etree.SubElement(etree.SubElement(
                description,t('dc',tag)),t('rdf',container)),t('rdf','li'))
            if container=='Alt':
                item.set('{http://www.w3.org/XML/1998/namespace}lang','x-default')
            item.text=meta[field]
    if ua:
        require((meta.get('title') or '').strip() or any(
            d.get(t('dc','title'),'').strip() or any(''.join(e.itertext()).strip() for e in d.findall(t('dc','title')))
            for d in descriptions), 'TAGS')
    if meta.get('keywords') and not exists(t('pdf','Keywords')):
        description.set(t('pdf','Keywords'),meta['keywords'])
    if not exists(t('xmp','CreatorTool')):
        description.set(t('xmp','CreatorTool'),meta.get('creator') or 'MoRead')
    if not exists(t('xmp','CreateDate')):
        match = re.fullmatch(r'(?:D:)?(\d{4})(\d{2})(\d{2})(\d{2})(\d{2})(\d{2})(Z|[+-]\d\d.?\d\d.?)?',
                             meta.get('creationDate') or '')
        if match:
            y,m,d,h,minute,sec,offset = match.groups()
            zone = re.sub(r"[':]",'',offset or '')
            if len(zone)==5:
                zone=zone[:3]+':'+zone[3:]
            try:
                date=datetime.fromisoformat(f'{y}-{m}-{d}T{h}:{minute}:{sec}{zone}')
                description.set(t('xmp','CreateDate'),date.isoformat(timespec='seconds'))
            except ValueError:
                pass
    description.set(t('pdf','Producer'),'MoRead')
    now = datetime.now(timezone.utc).isoformat(timespec='seconds')
    for field in ('ModifyDate','MetadataDate'):
        description.set(t('xmp',field),now)
    if not exists(t('xmpMM','DocumentID')):
        description.set(t('xmpMM','DocumentID'),'uuid:'+str(uuid.uuid4()))
    description.set(t('xmpMM','InstanceID'),'uuid:'+str(uuid.uuid4()))
    return ('<?xpacket begin="\ufeff" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
            + etree.tostring(tree,encoding='unicode') + '\n<?xpacket end="w"?>')

def store_object(doc, value, data=None):
    number = doc.get_new_xref()
    doc.update_object(number, value)
    if data is not None:
        doc.update_stream(number, data)
    return number


def remove(doc, xref, name):
    # PyMuPDF 2 can write a literal null in place of a deleted key.
    # Remove the dictionary entry itself, including on the trailer.
    native = pdf._as_pdf_document(doc)
    obj = native.pdf_trailer() if xref < 0 else native.pdf_load_object(xref)
    obj.pdf_dict_dels(name)


def declare_identity_fonts(doc, page, checked):
    """Make an implicit identity mapping explicit for embedded TrueType descendants.

    Preserve every authored mapping. Custom encodings and non-identity CID
    collections are left to the validator, never substituted or re-encoded.
    """
    repaired = 0
    for ref,_,subtype,_,_,encoding,*_ in page.get_fonts(full=True):
        if not ref or ref in checked or subtype!='Type0' or encoding not in ('Identity-H','Identity-V'):
            continue
        checked.add(ref)
        if key(doc,ref,'Encoding') not in ('/Identity-H','/Identity-V'):
            continue
        child = re.fullmatch(r'\[\s*(\d+)\s+\d+\s+R\s*\]',key(doc,ref,'DescendantFonts'))
        if not child:
            continue
        number = int(child[1])
        if (key(doc,number,'Subtype')!='/CIDFontType2' or key(doc,number,'CIDToGIDMap')
                or key(doc,number,'CIDSystemInfo/Registry')!='Adobe'
                or key(doc,number,'CIDSystemInfo/Ordering')!='Identity'):
            continue
        program = re.fullmatch(r'(\d+)\s+\d+\s+R',key(doc,number,'FontDescriptor/FontFile2'))
        if program and doc.xref_is_stream(int(program[1])):
            doc.xref_set_key(number,'CIDToGIDMap','/Identity')
            repaired += 1
    return repaired


def base_metrics(name, win):
    """Read the built-in renderer's encoding and widths without opening a
    system font. Only fixed Base 14 names enter this small metric sheet.
    StandardEncoding and WinAnsiEncoding disagree even on ASCII quotes.
    """
    require(name in pdf.Base14_fontnames and name.startswith(('Helvetica', 'Courier', 'Times-')), 'FONT')
    font = pdf.Font(name)
    cff = font.buffer
    # Name INDEX of the single CFF 1 program shipped by this MuPDF build.
    require(cff[:8] == b'\x01\x00\x04\x02\x00\x01\x01\x01' and 2 <= cff[8] <= 64, 'FONT')
    postscript = cff[9:8+cff[8]].decode('ascii')
    require(re.fullmatch(r'Nimbus(?:Sans|MonoPS|Roman)-(?:Regular|Bold|Italic|BoldItalic)',postscript), 'FONT')
    with pdf.open() as table:
        page = table.new_page(width=5000, height=60)
        encoding = '/Encoding /WinAnsiEncoding' if win else ''
        table.xref_set_key(page.xref, 'Resources',
            f'<< /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /{name} {encoding} >> >> >>')
        op = b'BT /F 10 Tf 12 30 Td <' + bytes(range(32,256)).hex().encode() + b'> Tj ET'
        page.set_contents(store_object(table,'<<>>',op))
        glyphs = [c[:2] for run in page.get_texttrace() for c in run['chars']]
    require(len(glyphs)==224,'FONT')
    widths, differences, mapping = [], [], []
    for code, (unicode, gid) in enumerate(glyphs, 32):
        if gid == 0:
            widths.append(0)
            differences.append('/.notdef')
            continue
        require(0 < gid < font.glyph_count and 0 < unicode < 0xfffd and not 0xd800 <= unicode <= 0xdfff,'FONT')
        glyph = pdf.mupdf.fz_get_glyph_name2(font.this,gid)
        require(re.fullmatch(r'[A-Za-z0-9._-]{1,64}',glyph),'FONT')
        differences.append('/'+glyph)
        widths.append(round(1000*pdf.mupdf.fz_advance_glyph(font.this,gid,0)))
        mapping.append(f'<{code:02X}> <{unicode:04X}>')
    cmap = ['/CIDInit /ProcSet findresource begin','12 dict begin','begincmap',
            '/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def',
            '/CMapName /Adobe-Identity-UCS def','/CMapType 2 def',
            '1 begincodespacerange','<00> <FF>','endcodespacerange']
    for i in range(0,len(mapping),100):
        part = mapping[i:i+100]
        cmap.extend([f'{len(part)} beginbfchar',*part,'endbfchar'])
    cmap.extend(['endcmap','CMapName currentdict /CMap defineresource pop','end','end',''])
    box = font.bbox
    bbox = ' '.join(str(round(v*1000)) for v in (box.x0,box.y0,box.x1,box.y1))
    italic = 'Italic' in postscript
    flags = 32 | int(name.startswith('Courier')) | (2 if name.startswith('Times-') else 0) | (64 if italic else 0)
    descriptor = (f'/Type /FontDescriptor /FontName /{postscript} /Flags {flags} /FontBBox [{bbox}] '
                  f'/Ascent {round(1000*font.ascender)} /Descent {round(1000*font.descender)} '
                  f'/CapHeight {round(1000*font.glyph_bbox(72).y1)} /ItalicAngle {-12 if italic else 0} '
                  f'/StemV {140 if "Bold" in postscript else 80}')
    return postscript, cff, descriptor, widths, differences, '\n'.join(cmap).encode('ascii')


def embed_base_fonts(doc, page, seen, cache):
    """Opt-in repair for unmodified Latin Type 1 resources only. No user
    font matching, subset rewriting, width adjustment or text substitution.
    """
    count = 0
    for ref, _, kind, name, *_ in page.get_fonts(full=True):
        if not ref or ref in seen or kind!='Type1' or name not in pdf.Base14_fontnames:
            continue
        seen.add(ref)
        if not base_font_candidate(doc,ref,kind,name):
            continue
        encoding = key(doc,ref,'Encoding')
        index = name, encoding=='/WinAnsiEncoding'
        if index not in cache:
            postscript, program, descriptor, widths, names, cmap = base_metrics(*index)
            file = store_object(doc, '<</Subtype /Type1C>>', program)
            desc = store_object(doc, f'<< {descriptor} /FontFile3 {file} 0 R >>')
            mapping = store_object(doc,'<<>>',cmap)
            advance = store_object(doc,'['+' '.join(map(str,widths))+']')
            enc = '/WinAnsiEncoding'
            if not index[1]:
                diff = store_object(doc,'<</Type /Encoding /Differences [32 '+' '.join(names)+']>>')
                enc = f'{diff} 0 R'
            cache[index] = dict(BaseFont='/'+postscript, FontDescriptor=f'{desc} 0 R',
                                FirstChar='32',LastChar='255',Widths=f'{advance} 0 R',
                                Encoding=enc,ToUnicode=f'{mapping} 0 R')
        for field, value in cache[index].items():
            if field!='ToUnicode' or not key(doc,ref,'ToUnicode'):
                doc.xref_set_key(ref,field,value)
        count += 1
    return count


def archive(doc, profile, icc, progress, embed_base=False):
    require(profile in ('1a','1b','2a','2b','2u','3a','3b','3u','4','4e','4f','ua1','ua2'), 'PROFILE')
    require(type(embed_base) is bool, 'PROFILE')
    root = doc.pdf_catalog()
    ua = profile.startswith('ua')
    if ua or profile.endswith('a'):
        # No synthetic tag trees or guessed reading order. Preserve authored
        # semantics and have the external validator inspect the final bytes.
        require(key(doc,root,'StructTreeRoot/K') and key(doc,root,'MarkInfo/Marked') == 'true'
                and key(doc,root,'Lang').strip(), 'TAGS')
    if ua:
        kind, value = doc.xref_get_key(root,'ViewerPreferences')
        if kind == 'xref':
            doc.xref_set_key(int(value.split()[0]),'DisplayDocTitle','true')
        else:
            doc.xref_set_key(root,'ViewerPreferences/DisplayDocTitle','true')
    # Do not assign a new color meaning to a document with an existing
    # output intent. Its suitability is checked by the selected profile.
    if not ua and key(doc, root, 'OutputIntents') in ('', '[]'):
        require(icc is not None,'ICC')
        color = icc.read((1 << 20)+1)
        require(128 < len(color) <= 1 << 20 and color[8] == 2 and color[16:20] == b'RGB '
                and color[36:40] == b'acsp' and int.from_bytes(color[:4]) == len(color), 'ICC')
        profile_id = store_object(doc, '<</N 3>>', color)
        oid = store_object(doc, '<</Type /OutputIntent /S /GTS_PDFA1 '
                           '/OutputConditionIdentifier (sRGB IEC61966-2.1) '
                           '/Info (sRGB IEC61966-2.1) /DestOutputProfile %d 0 R>>' % profile_id)
        doc.xref_set_key(root, 'OutputIntents', f'[{oid} 0 R]')
    fonts, base_seen, programs = set(), set(), {}
    mappings = embedded = 0
    for i, page in enumerate(doc):
        progress(i, len(doc))
        require(not page.rect.is_empty and not page.rect.is_infinite, 'SOURCE')
        mappings += declare_identity_fonts(doc,page,fonts)
        if embed_base:
            embedded += embed_base_fonts(doc,page,base_seen,programs)
        # The independent validator checks any remaining font resources.
        if not ua and profile[0] != '4':
            for n, kind, _ in page.annot_xrefs():
                if kind == pdf.PDF_ANNOT_POPUP:
                    continue
                # Changing visibility would misrepresent the source.
                flags = int(key(doc, n, 'F') or 0)
                if not flags & (1 | 2 | 32):
                    doc.xref_set_key(n, 'F', str(flags | 4))
    info = {}
    doc.set_xml_metadata(xmp(doc, profile, info))
    if not ua:
        remove(doc, -1, 'Info')
        if info.get('Trapped'):
            ref = store_object(doc,'<</Trapped /'+info['Trapped']+'>>')
            doc.xref_set_key(-1, 'Info', f'{ref} 0 R')
    remove(doc, root, 'Version')
    result = doc.tobytes(garbage=2, deflate=True, use_objstms=0, raise_on_repair=True)
    # Changing the version header cannot make unsupported features compliant.
    # The version token has fixed width, so xref offsets stay intact.
    version = {'1': b'1.4', '2': b'1.7', '3': b'1.7', '4': b'2.0',
               'ua1': b'1.7','ua2': b'2.0'}[profile if ua else profile[0]]
    require(re.match(rb'^%PDF-\d\.\d', result), 'SOURCE')
    result = b'%PDF-'+version+result[8:]
    progress(len(doc), len(doc))
    return dict(pages=len(doc), profile=profile, native=True, explicitFontMaps=mappings,
                baseFontsEmbedded=embedded), result


def masks_for(doc, regions):
    require(isinstance(regions, list) and 0 < len(regions) <= 1000, 'MASK')
    masks = defaultdict(list)
    for entry in regions:
        require(isinstance(entry, list) and len(entry) == 5, 'MASK')
        index, x, y, w, h = entry
        require(type(index) is int and 0 <= index < len(doc)
                and all(type(t) in (float, int) and math.isfinite(t) for t in (x,y,w,h))
                and min(x, y) >= 0 and min(w, h) > 0 and max(x+w, y+h) <= 1.000001, 'MASK')
        page = doc[index]
        width, height = page.rect.width, page.rect.height
        visual = pdf.Rect(x*width, y*height, (x+w)*width, (y+h)*height) & page.rect
        require(min(visual.width, visual.height) >= 1, 'MASK')
        # The viewer's rectangle is on the displayed crop box. MuPDF edits
        # unrotated user space. Round outward by one point before deletion.
        area = (visual + (-1,-1,1,1)) & page.rect
        masks[index].append((area * page.derotation_matrix, visual))
    return masks


def touches(rect, masks):
    return any(rect.intersects(area) for area, _ in masks)


class ImageOrder(pdf.mupdf.PdfProcessor2):
    """Use PDF operators to bind each placement to its resource name.

    Equal dimensions or repeated colours cannot identify which source stream
    to change. Forms, inline images, masks and ambiguous paints are refused.
    """
    def __init__(self):
        super().__init__()
        self.names = []
        self.unsupported = False
        self.use_virtual_op_Do_image()
        self.use_virtual_op_BI()
        self.use_virtual_op_Do_form()

    def op_Do_image(self, ctx, name, image):
        if not name or len(self.names) >= 512:
            self.unsupported = True
        else:
            self.names.append(name)

    def op_BI(self, *_):
        self.unsupported = True

    def op_Do_form(self, *_):
        self.unsupported = True


def image_plan(page, masks):
    m = pdf.mupdf
    native = pdf._as_pdf_page(page)
    doc = page.parent
    resource = m.pdf_page_resources(native)
    images = m.pdf_dict_gets(resource, 'XObject')
    order = ImageOrder()
    try:
        m.pdf_process_contents(order, pdf._as_pdf_document(doc), resource, m.pdf_page_contents(native), m.FzCookie())
    finally:
        order.pdf_close_processor()
    require(not order.unsupported and order.names, 'IMAGE')
    refs = page.get_images(full=True)
    table = {r[7]:r for r in refs}
    paints = page.get_image_info()
    require(len(order.names)==len(paints) and len(table)==len(refs) and len(refs)<=512, 'IMAGE')
    usage = Counter(order.names)
    plan = []
    total = 0
    for name,paint in zip(order.names,paints):
        ref = table.get(name)
        require(ref and not ref[-1] and ref[0]>0 and ref[2:4]==(paint['width'],paint['height'])
                and m.pdf_to_num(m.pdf_dict_gets(images,name))==ref[0], 'IMAGE')
        transform = pdf.Matrix(*paint['transform'])
        require(all(math.isfinite(v) for v in transform) and max(abs(v) for v in transform)<1e6, 'IMAGE')
        original = pdf.Rect(0,0,1,1)*transform
        if not touches(original,masks):
            continue
        # Permit quarter-turns and reflections. Reject shears and arbitrary
        # angles instead of removing an imprecise bounding area.
        require((transform.b==transform.c==0 and min(abs(transform.a),abs(transform.d))>=1)
                or (transform.a==transform.d==0 and min(abs(transform.b),abs(transform.c))>=1),'IMAGE')
        xref = ref[0]
        total += ref[2]*ref[3]
        require(usage[name]==1 and not ref[1] and ref[4]==8 and 0<ref[2]*ref[3] and total<=32_000_000,'IMAGE')
        allowed = {'Type','Subtype','ColorSpace','Length','BitsPerComponent','Width','Height',
                   'Filter','DecodeParms','Interpolate','Name','Intent'}
        codec = key(doc,xref,'Filter')
        require(not set(doc.xref_get_keys(xref)).difference(allowed) and key(doc,xref,'Subtype')=='/Image'
                and codec in ('','/DCTDecode','/FlateDecode','/RunLengthDecode','/LZWDecode')
                and ref[5] in ('DeviceGray','DeviceRGB','ICCBased','DeviceCMYK')
                and paint.get('colorspace') in (1,3,4)
                and not (paint['colorspace']==4 and codec=='/DCTDecode'), 'IMAGE')
        inverse = ~transform
        pixels = pdf.Matrix(ref[2],ref[3])
        bounds = pdf.IRect(0,0,ref[2],ref[3])
        patches = []
        for area,_ in masks:
            overlap = original & area
            if overlap.is_empty:
                continue
            # Round outwards and remove the interpolation neighbourhood too.
            rect = ((overlap * inverse * pixels) + (-2,-2,2,2)).irect & bounds
            require(not rect.is_empty and not rect.is_infinite, 'IMAGE')
            patches.append(rect)
        require(patches, 'IMAGE')
        plan.append((xref,ref[2:4],paint['colorspace'],patches))
    require(plan and len({p[0] for p in plan})==len(plan), 'IMAGE')
    return plan


def erase_pixels(page, masks):
    doc = page.parent
    result = []
    for ref,size,channels,patches in image_plan(page,masks):
        pix = pdf.Pixmap(doc,ref)
        require((pix.width,pix.height)==size and not pix.alpha and pix.n==channels
                and pix.stride==pix.width*pix.n, 'IMAGE')
        fill = (0,0,0,255) if channels==4 else (0,)*channels
        for rect in patches:
            pix.set_rect(rect,fill)
        # Replace the referenced stream in place, preserving resolution and
        # the source colour space. Do not leave an original image available.
        for name in ('Filter','DecodeParms'):
            remove(doc,ref,name)
        doc.update_stream(ref,pix.samples,compress=True)
        result.append((size,channels,patches))
    return result


def verify_pixels(page, masks, expected):
    plan = image_plan(page,masks)
    require([(size,n,patches) for _,size,n,patches in plan]==expected,'REVIEW')
    for ref,size,channels,patches in plan:
        pix = pdf.Pixmap(page.parent,ref)
        require((pix.width,pix.height)==size and not pix.alpha and pix.n==channels,'REVIEW')
        samples = pix.samples_mv
        fill = bytes((0,0,0,255)) if channels==4 else bytes(channels)
        for r in patches:
            line = fill*r.width
            for y in range(r.y0,r.y1):
                start = y*pix.stride + r.x0*channels
                require(samples[start:start+len(line)]==line,'REVIEW')
        del samples

def static_page(page, masks, references=None):
    # A shared form, marked content or a hidden appearance can contain
    # additional copies. A raster copy is the separate, explicit option.
    require(not page.get_xobjects() and not page.annot_xrefs(), 'COMPLEX')
    require(not any(f[2] == 'Type3' for f in page.get_fonts()), 'COMPLEX')
    require(not any(key(page.parent, page.xref, k) for k in
                    ('PieceInfo', 'AA', 'Metadata', 'PresSteps', 'Group/S/SMask', 'Thumb')), 'COMPLEX')
    content = page.read_contents()
    require(len(content) <= 32 << 20 and not re.search(rb'(?<!\w)(?:BDC|DP|BI|BMC)(?!\w)', content), 'COMPLEX')
    if not masks:
        return
    intersects_image = False
    for kind, bounds in page.get_bboxlog():
        if kind in ('fill-image', 'fill-shade') and touches(pdf.Rect(bounds), masks):
            require(kind == 'fill-image' and references is not None, 'IMAGE')
            intersects_image = True
    if intersects_image:
        for ref, *_ in image_plan(page,masks):
            require(references[ref]==1, 'IMAGE')
    for span in page.get_texttrace():
        require(span['type'] != 3 and span.get('opacity', 1) > .01, 'COMPLEX')
    return intersects_image


def verify_redaction(data, count, masks, patches=None):
    # Inspect the actual exported object graph, not only the displayed black
    # fill. Do not allow stale content streams or previous revisions.
    result = pdf.open(stream=data, filetype='pdf')
    require(not result.is_repaired and len(result)==count and result.version_count==1
            and not key(result, -1, 'Info') and not result.get_xml_metadata()
            and not result.embfile_count(), 'REVIEW')
    for n in range(1, result.xref_length()):
        keys = result.xref_get_keys(n)
        require(not any(k in keys for k in ('ActualText','Alt','Metadata','PieceInfo','JavaScript',
                    'EmbeddedFiles','AcroForm','StructTreeRoot','OCProperties','Annots','AF','RichMediaContent')),
                'REVIEW')
        if 'Subtype' in keys:
            require(key(result, n, 'Subtype') != '/Form', 'REVIEW')
    for index, boxes in masks.items():
        page = result[index]
        for span in page.get_texttrace():
            for glyph in span['chars']:
                if glyph[0] > 32:
                    require(not any(pdf.Rect(glyph[3]).intersects(visual*page.derotation_matrix)
                                    for _, visual in boxes), 'REVIEW')
        if patches and index in patches:
            verify_pixels(page, boxes, patches[index])
        for kind, bounds in page.get_bboxlog():
            if kind in ('fill-image','fill-shade') and touches(pdf.Rect(bounds), boxes):
                require(kind == 'fill-image' and patches and index in patches, 'REVIEW')
        scale = min(3, 2100 / max(page.rect.width, page.rect.height))
        image = page.get_pixmap(matrix=pdf.Matrix(scale, scale), colorspace=pdf.csGRAY, alpha=False)
        for _, rect in boxes:
            area = (rect * pdf.Matrix(scale,scale)).irect & image.irect
            require(area.width>=2 and area.height>=2, 'MASK')
            # Inspect all interior samples, excluding rasterized edge pixels.
            samples = image.samples_mv
            left, right = area.x0+1, area.x1-1
            for y in range(area.y0+1, area.y1-1):
                line = y*image.stride
                require(max(samples[line+left:line+right], default=0) <= 8, 'REVIEW')
            require(image.pixel((area.x0+area.x1)//2, (area.y0+area.y1)//2)[0]<=8, 'REVIEW')


def redact(doc, regions, progress, image_pixels=False):
    catalog = doc.pdf_catalog()
    require(not any(key(doc, catalog, k) for k in (
        'OCProperties','StructTreeRoot','AcroForm','Names/JavaScript','AA','Collection','AF'))
        and not doc.embfile_count(), 'COMPLEX')
    masks = masks_for(doc, regions)
    require(type(image_pixels) is bool, 'IMAGE')
    references = None
    patches = {}
    if image_pixels:
        references = Counter()
        for page in doc:
            references.update(item[0] for item in page.get_images(full=True))
            require(len(references) <= 100000, 'IMAGE')
    # Copy only pages and their resources. No inherited catalog, permissions,
    # attachments, annotations, outline, info dictionary, or history.
    out = pdf.open()
    for i in range(len(doc)):
        page = doc[i]
        affected = static_page(page, masks.get(i, []), references)
        out.insert_pdf(doc, from_page=i, to_page=i, links=False, annots=False, widgets=False,
                       final=i+1 == len(doc))
        target = out[i]
        require(target.rect == page.rect and target.rotation == page.rotation
                and target.cropbox == page.cropbox, 'REVIEW')
        if i in masks:
            if affected:
                patches[i] = erase_pixels(target, masks[i])
            for area, _ in masks[i]:
                target.add_redact_annot(area, fill=(0,0,0), cross_out=False)
            require(target.apply_redactions(images=0 if affected else 1, graphics=2, text=0), 'REVIEW')
            # MuPDF can leave an empty /Annots array after applying the last
            # redaction. Remove the key only after checking no annotation lives.
            require(not target.annot_xrefs(), 'REVIEW')
            remove(out, target.xref, 'Annots')
        target.clean_contents(sanitize=True)
        progress(i+1, len(doc)+1)
    remove(out, out.pdf_catalog(), 'Info')
    data = out.tobytes(garbage=2, deflate=True, raise_on_repair=True)
    verify_redaction(data, len(doc), masks, patches)
    progress(len(doc)+1,len(doc)+1)
    return dict(pages=len(doc), regions=len(regions), checked=True, native=True,
                imagePages=len(patches), imageObjects=sum(map(len,patches.values()))), data


def transform(files, request, progress):
    doc = original(files['source'])
    if request['op'] == 'nativeRedact' and set(files) == {'source'}:
        return redact(doc, request.get('regions'), progress, request.get('imagePixels',False))
    if request['op'] == 'nativeArchive' and set(files) in ({'source'},{'source','icc'}):
        return archive(doc, request.get('profile'), files.get('icc'), progress,
                       request.get('embedBaseFonts', False))
    raise Rejected('PROFILE')
