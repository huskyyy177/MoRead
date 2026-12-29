"""Analyze original PDF drawing operations. No changes are saved.

Text traces include ignored text and out-of-box glyphs, unlike extraction
clipped to the visible page. Drawing order matters for occlusion. Suspected
scan layers are retained separately for an optional, local visual comparison.
"""
from base64 import b64encode
from collections import Counter, defaultdict
from io import BytesIO
import math
import re

import pymupdf as pdf

from inspector import MAX_UNITS, clean, color_reason, rgb_hex, prompt, sensitive, PlateRejected, ProofRejected
from pdf_inventory import collect_identity, collect_xmp, inventory, revision_history
from print_review import PrintReview, clipped, observe, paint_details, page_boxes

pdf.TOOLS.mupdf_display_warnings(False)
pdf.TOOLS.mupdf_display_errors(False)
M = pdf.mupdf


def key(doc, xref, name):
    kind, value = doc.xref_get_key(xref, name)
    return '' if kind == 'null' else value


def references(value):
    return [int(n) for n in re.findall(r'(\d+)\s+\d+\s+R\b', value)]


def permissions(s, flags):
    if flags is None:
        return
    for name, bit in (('print', 4), ('edit', 8), ('copy', 16), ('annotate', 32), ('fill', 256),
                      ('accessibility', 512), ('assemble', 1024), ('highPrint', 2048)):
        s.security[name] = bool(flags & bit)
    s.security['highPrint'] &= s.security['print']


def certificate_pdf(session, data, certificate, password):
    # Use pyHanko's public-key security handler and the recipient's own
    # PKCS#12 identity. Never export the key or the decrypted PDF to the host.
    from pyhanko.pdf_utils.reader import PdfFileReader
    from pyhanko.pdf_utils.crypt.api import AuthStatus, PdfMacStatus
    from pyhanko.pdf_utils.crypt.pubkey import PubKeySecurityHandler, SimpleEnvelopeKeyDecrypter
    from pyhanko.pdf_utils.writer import copy_into_new_writer
    from pyhanko.keys.internal import (translate_pyca_cryptography_key_to_asn1,
                                      translate_pyca_cryptography_cert_to_asn1)
    from cryptography.hazmat.primitives.serialization import pkcs12
    reader = PdfFileReader(BytesIO(data), strict=False)
    handler = reader.security_handler
    if not isinstance(handler, PubKeySecurityHandler):
        raise ValueError('Not a supported certificate document')
    cipher = handler.crypt_filter_config.get_for_stream()
    algorithm = {'PubKeyAESCryptFilter': 'AES', 'PubKeyAESGCMCryptFilter': 'AES-GCM',
                 'PubKeyRC4CryptFilter': 'RC4'}.get(type(cipher).__name__)
    bits = 8 * int(getattr(cipher, 'keylen', 0))
    session.security.update(access='certificateRequired', encryption='certificate',
                            algorithm=(f'{algorithm}-{bits}' if algorithm and bits else clean(handler.version.name, 60)))
    if certificate is None:
        return None
    session.security['access'] = 'badCertificate'
    try:
        identity = certificate.read((16 << 20) + 1)
        if len(identity) > 16 << 20:
            return None
        private, cert, _ = pkcs12.load_key_and_certificates(identity, password.encode() if password else None)
        if not private or not cert:
            return None
        credential = SimpleEnvelopeKeyDecrypter(
            cert=translate_pyca_cryptography_cert_to_asn1(cert),
            private_key=translate_pyca_cryptography_key_to_asn1(private))
        auth = reader.decrypt_pubkey(credential)
        if auth.status == AuthStatus.FAILED or auth.mac_status == PdfMacStatus.FAILED:
            return None
        flags = auth.permission_flags
        permissions(session, flags.as_uint32() if flags is not None else None)
        stream = BytesIO()
        copy_into_new_writer(reader).write(stream)
        document = pdf.open(stream=stream.getvalue(), filetype='pdf')
    except Exception:
        return None
    session.security['access'] = 'certificate'
    return document


def open_pdf(session, stream, password, certificate):
    data = stream.read()
    session.original_length = len(data)
    try:
        doc = pdf.open(stream=data, filetype='pdf')
    except Exception:
        return certificate_pdf(session, data, certificate, password)
    if doc.needs_pass:
        session.security.update(access='passwordRequired', encryption='password')
        try:
            version = key(doc, -1, 'Encrypt/V')
            method = key(doc, -1, 'Encrypt/CF/StdCF/CFM')
            bits = key(doc, -1, 'Encrypt/Length')
            algorithm = {'/AESV3': 'AES-256', '/AESV2': 'AES-128', '/V2': 'RC4'}.get(method)
            if not algorithm and version in ('1', '2'):
                algorithm = 'RC4-' + (bits if bits.isdecimal() else '40')
            if algorithm:
                session.security['algorithm'] = algorithm
        except Exception:
            pass  # Some readers refuse access to every key before authentication.
        if password:
            if '\0' in password or not doc.authenticate(password):
                session.security['access'] = 'badPassword'
            else:
                session.security['access'] = 'password'
        if not session.readable():
            doc.close()
            return None
    encryption = doc.metadata.get('encryption')
    if encryption:
        session.security.update(encryption='password', algorithm=clean(encryption, 96))
    else:
        session.security.update(encryption='none')
    permissions(session, doc.permissions)
    return doc


def signature_fields(doc, original_length):
    """Read only field structure and the declared byte ranges.

    A range ending at the file boundary says nothing about its authenticity.
    Certificate previews have been rebuilt, so their offsets are not useful.
    """
    native = pdf._as_pdf_document(doc)
    get = M.pdf_dict_gets
    root = get(M.pdf_trailer(native), 'Root')
    visited, signed = set(), set()
    result = Counter(signatures=0, signatureFields=0, timestamps=0)
    queue = []
    def push(items, inherited):
        n = M.pdf_array_len(items)
        if len(queue)+len(visited)+n > 20000:
            raise ValueError('Field tree limit')
        for i in range(n):
            queue.append((M.pdf_array_get(items,i), inherited))
    push(get(get(root,'AcroForm'),'Fields'), '')
    while queue:
        field, inherited = queue.pop()
        xref = M.pdf_to_num(field)
        if xref and xref in visited:
            continue
        visited.add(xref if xref else -len(visited)-1)
        field_type = M.pdf_to_name(get(field,'FT')) or inherited
        push(get(field,'Kids'), field_type)
        if field_type != 'Sig':
            continue
        sig = get(field, 'V')
        if M.pdf_is_null(get(field,'FT')) and M.pdf_is_null(get(field,'T')) and M.pdf_is_null(sig):
            continue
        result['signatureFields'] += 1
        if M.pdf_is_null(sig):
            continue
        reference = M.pdf_to_num(sig)
        if reference and reference in signed:
            continue
        signed.add(reference)
        if not M.pdf_is_dict(sig) or not M.pdf_to_str_len(get(sig,'Contents')):
            result['incompleteSignatures'] += 1
            continue
        result['signatures'] += 1
        if M.pdf_to_name(get(sig,'SubFilter')) == 'ETSI.RFC3161':
            result['timestamps'] += 1
        if original_length is None:
            continue
        declared = get(sig,'ByteRange')
        valid = M.pdf_array_len(declared) == 4
        if valid:
            ranges = [M.pdf_array_get(declared, i) for i in range(4)]
            valid = all(M.pdf_is_int(item) for item in ranges)
        if valid:
            start, length, resume, remaining = (M.pdf_to_int64(item) for item in ranges)
            valid = start == 0 and 0 < length < resume and remaining > 0 and resume+remaining <= original_length
        if not valid:
            result['invalidRanges'] += 1
        elif resume+remaining < original_length:
            result['earlierRanges'] += 1
        else:
            result['endRanges'] += 1
    return dict(result)


def structure_alternatives(s, doc):
    """Review tagged-PDF accessibility strings without treating them as body."""
    native = pdf._as_pdf_document(doc)
    get = M.pdf_dict_gets
    root = get(get(M.pdf_trailer(native), 'Root'), 'StructTreeRoot')
    stack = [get(root, 'K')]
    visited = set()
    count = 0
    total = 0
    while stack:
        node = stack.pop()
        ref = M.pdf_to_num(node)
        if ref:
            if ref in visited:
                continue
            visited.add(ref)
        count += 1
        if count+len(stack)>50000 or total>2 << 20:
            s.warn('structureLimit')
            break
        if M.pdf_is_array(node):
            size = M.pdf_array_len(node)
            if size+count+len(stack)>50000:
                s.warn('structureLimit')
                break
            stack.extend(M.pdf_array_get(node, i) for i in range(size-1,-1,-1))
        elif M.pdf_is_dict(node):
            for field in ('Alt','ActualText','E','T'):
                obj = get(node,field)
                if not M.pdf_is_string(obj):
                    continue
                text = M.pdf_to_text_string(obj)
                total += len(text)
                s.facts['tagAlternatives'] = s.facts.get('tagAlternatives',0)+1
                if prompt(text) or any(sensitive(text)):
                    s.meta(f'PDF · {field} #{ref or count}', text)
            children = get(node,'K')
            if not M.pdf_is_null(children):
                stack.append(children)


def document_info(s, doc):
    root = doc.pdf_catalog()
    for k, value in doc.metadata.items():
        if k != 'encryption':
            s.meta(k, value)
    if doc.is_repaired:
        s.warn('repaired')
    s.facts.update(xrefObjects=doc.xref_length()-1, tagged=bool(key(doc, root, 'StructTreeRoot')),
                   xmp=bool(key(doc, root, 'Metadata')))
    if s.security['encryption'] != 'certificate':
        s.facts['revisions'] = doc.version_count
    try:
        s.security.update(signature_fields(doc, None if s.security['encryption']=='certificate' else s.original_length))
        if s.security.get('invalidRanges') or s.security.get('incompleteSignatures'):
            s.find('object', 'signatureStructure', -1)
        if (doc.get_sigflags() & 1 and doc.get_sigflags() > 0
                and not s.security.get('signatureFields') and not s.security.get('signatures')):
            s.security.pop('signatures', None)
            s.warn('signaturesPartial')
    except Exception:
        s.warn('signaturesPartial')
    for path, code in [('Names/JavaScript', 'javascript'), ('OpenAction', 'openAction'),
                       ('AA', 'actions'), ('AcroForm/XFA', 'xfa'), ('Collection', 'portfolio')]:
        if key(doc, root, path):
            s.find('object', code, -1)
    num = doc.embfile_count()
    s.facts['attachments'] = num
    if num:
        s.find('object', 'attachments', -1, count=num)
    if not s.security.get('copy'):
        s.warn('copyRestricted')
        return
    try:
        collect_identity(s, doc)
        inventory(s, doc)
    except (MemoryError, RecursionError):
        raise
    except Exception:
        s.warn('inventoryPartial')
    # Read a declaration and the OutputIntent separately. Neither proves
    # conformance or establishes that a press profile matches the media.
    try:
        output_intent(s, doc)
    except Exception:
        s.find('preflight', 'iccInvalid', -1)
        s.inkspace = None
    s.facts['managedCMYK'] = s.inkspace is not None
    info = references(key(doc, -1, 'Info'))
    if info:
        keys = doc.xref_get_keys(info[0])
        if len(keys)>256:
            s.warn('metadataLimit')
        for name in keys[:256]:
            if name in ('Title','Author','Creator','Producer','CreationDate','ModDate','Subject','Keywords'):
                continue
            kind, value = doc.xref_get_key(info[0], name)
            if kind in ('string','name','int','float','bool'):
                s.meta(name, value)
    if s.facts.get('tagged'):
        try:
            structure_alternatives(s,doc)
        except Exception:
            s.warn('structureLimit')
    if s.facts['xmp']:
        try:
            from lxml import etree
            raw = doc.get_xml_metadata()
            if len(raw) > 2 << 20:
                raise ValueError('XMP limit')
            xml = etree.fromstring(raw.encode(), etree.XMLParser(
                resolve_entities=False, load_dtd=False, no_network=True))
            for pos, tag in enumerate(xml.iter()):
                if pos>20000:
                    s.warn('xmpPartial')
                    break
                if not isinstance(tag.tag, str):
                    if tag.text and (prompt(tag.text) or any(sensitive(tag.text))):
                        s.meta('XMP · comment',tag.text)
                    continue
                for name, value in [(tag.tag, tag.text), *tag.attrib.items()]:
                    if not value or not value.strip():
                        continue
                    local = name.rsplit('}', 1)[-1]
                    owner_name = ''
                    if local == 'li':
                        container = tag.getparent()
                        owner = container.getparent() if container is not None else None
                        if owner is not None and isinstance(owner.tag,str):
                            owner_name = owner.tag
                            local = owner.tag.rsplit('}',1)[-1]
                    collect_xmp(s, name, value, owner_name)
                    if local in ('part', 'conformance', 'rev', 'GTS_PDFXVersion', 'CreatorTool',
                                 'CreateDate', 'ModifyDate', 'MetadataDate', 'DocumentID', 'InstanceID',
                                 'title','creator','subject','description','rights','publisher','language',
                                 'Producer','Keywords','Marked','Rating','Label','Country') or prompt(value) or any(sensitive(value)):
                        s.meta('XMP · ' + local, value)
        except Exception:
            s.warn('xmpPartial')


def geometry(page, rect):
    r = pdf.Rect(rect)
    if page.rotation:
        r = r * page.rotation_matrix
    x, y, x1, y1 = r
    w, h = page.rect.width, page.rect.height
    if w <= 0 or h <= 0 or not all(math.isfinite(v) for v in r):
        return [0, 0, 0, 0]
    return [round(max(-100, min(100, n)), 6) for n in (x/w, y/h, max(0, x1-x)/w, max(0, y1-y)/h)]


def rgb(color):
    if isinstance(color, (int, float)):
        return (color,) * 3
    if not color:
        return (0.,) * 3
    if len(color) == 4:
        return tuple((1-c)*(1-color[3]) for c in color[:3])
    if len(color) == 1:
        return tuple(color) * 3
    return tuple(color[:3])


def rect_area(rect):
    return max(0, rect[2]-rect[0]) * max(0, rect[3]-rect[1])


def intersection(a, b):
    return max(0, min(a[2], b[2])-max(a[0], b[0])) * max(0, min(a[3], b[3])-max(a[1], b[1]))


def overlap(a, b):
    return intersection(a, b) / max(.000001, rect_area(a))


def layer_state(s, doc):
    native = pdf._as_pdf_document(doc)
    total = M.pdf_count_layers(native)
    if total > 1024:
        s.warn('layersPartial')
        return native, []
    disabled = []
    for i in range(total):
        active = bool(M.pdf_layer_is_enabled(native, i))
        name = clean(M.pdf_layer_name(native, i), 128)
        if prompt(name) or any(sensitive(name)):
            s.meta(f'OCG {i+1}', name)
            name = f'OCG {i+1}'
        s.layers.append(dict(name=name, enabled=active, index=i))
        if not active:
            disabled.append(i)
            s.find('layers', 'layerOff', -1, layer=name)
    return native, disabled


def body_traces(page):
    # Page.get_texttrace also walks widget and annotation appearances. Run
    # the same trace device on page Contents alone, irrespective of whether
    # the appearance text has an ordinary, hidden or password field flag.
    rotation = page.rotation
    if rotation:
        page.set_rotation(0)
    try:
        traces = []
        device = pdf.extra.JM_new_texttrace_device(traces)
        bounds = M.fz_bound_page(page.this)
        device.ptm = M.FzMatrix(1, 0, 0, -1, 0, bounds.y1)
        try:
            M.fz_run_page_contents(page.this, device, M.FzMatrix(), M.FzCookie())
        finally:
            M.fz_close_device(device)
        return traces
    finally:
        if rotation:
            page.set_rotation(rotation)


def suppressed_text(page, original, native, disabled):
    if not disabled:
        return []
    def identifier(t):
        return (t.get('layer', ''), t['font'], t['bbox'], tuple(c[0] for c in t['chars']))
    seen = Counter(identifier(t) for t in original)
    extra = []
    try:
        for i in disabled:
            M.pdf_enable_layer(native, i, 1)
        for t in body_traces(page):
            k = identifier(t)
            if seen[k]:
                seen[k] -= 1
            else:
                extra.append(t)
    finally:
        for i in disabled:
            M.pdf_enable_layer(native, i, 0)
    return extra


def base_font_candidate(doc, ref, kind, name):
    return bool(ref and kind=='Type1' and name in pdf.Base14_fontnames
                and name.startswith(('Helvetica','Times-','Courier'))
                and key(doc,ref,'BaseFont')=='/'+name
                and key(doc,ref,'Encoding') in ('','/StandardEncoding','/WinAnsiEncoding')
                and not any(key(doc,ref,k) for k in ('FontDescriptor','Widths','FirstChar','LastChar','FontMatrix')))


def fonts(s, doc, page, seen):
    for xref, ext, kind, name, alias, encoding in doc.get_page_fonts(page):
        if xref in seen:
            continue
        seen.add(xref)
        if len(s.fonts) >= 2000:
            s.warn('fontsLimit')
            return
        name = clean(name, 120)
        embedded = ext not in ('', 'n/a') or kind == 'Type3'
        subset = bool(re.match(r'^[A-Z]{6}\+', name))
        item = dict(xref=xref, name=name, format=clean(kind, 48), encoding=clean(encoding, 60),
                    embedded=embedded, subset=subset, page=page)
        if xref > 0:
            item['toUnicode'] = bool(key(doc,xref,'ToUnicode'))
            if not embedded and base_font_candidate(doc,xref,kind,name):
                item['canEmbedBase'] = True
                s.facts['baseFontCandidates'] = s.facts.get('baseFontCandidates',0)+1
        s.fonts.append(item)
        if not embedded:
            s.find('preflight', 'fontMissing', page, font=name, xref=xref)
        if kind == 'Type3':
            s.find('preflight', 'type3', page, font=name)


class SurfaceIndex:
    """Bound comparisons per text run on illustration-heavy pages."""
    def __init__(self, bounds, s):
        self.w, self.h = max(1, bounds.width), max(1, bounds.height)
        self.grid = defaultdict(list)
        self.large = []
        self.images = []
        self.scan_regions = None
        self.s = s
        self.budget = 2_000_000

    def reserve(self, comparisons):
        self.budget -= comparisons
        if self.budget < 0:
            self.s.warn('overlapLimit')
            return False
        return True

    def regions(self, pieces, even=False):
        """Disjoint filled rectangles. Keep holes, merge tiles, and count overlaps once."""
        if not pieces:
            return []
        if len(pieces) == 1:
            return [pieces[0][0]]
        if len(pieces) > 256 or not self.reserve(len(pieces)**2):
            self.s.warn('overlapLimit')
            return []
        events = defaultdict(list)
        for (x0, y0, x1, y1), direction in pieces:
            events[x0].append((y0, y1, direction))
            events[x1].append((y0, y1, -direction))
        active, previous, result = Counter(), {}, []
        xs = sorted(events)
        for x, right in zip(xs, xs[1:]):
            for a, b, weight in events[x]:
                active[a] += weight
                active[b] -= weight
            level = 0
            start = None
            current = {}
            for y in sorted(active):
                level += active[y]
                if (level % 2 if even else level):
                    if start is None:
                        start = y
                elif start is not None:
                    index = previous.get((start, y))
                    if index is None:
                        index = len(result)
                        if index >= 1024:
                            self.s.warn('overlapLimit')
                            return []
                        result.append((x, start, right, y))
                    else:
                        result[index] = (result[index][0], start, right, y)
                    current[start, y] = index
                    start = None
            previous = current
        return result

    def covers(self, rect, chars, above):
        """Check the union at run and glyph granularity, including narrow strips."""
        if not above:
            return None
        parts = self.regions([(clipped(r[0], rect), 1) for r in above])
        area = sum(map(rect_area, parts))
        if not area or not self.reserve(len(parts)*len(chars)):
            return None
        fraction = min(1., area/max(.000001, rect_area(rect)))
        hits = [c[3] for c in chars if c[0] > 32 and rect_area(c[3]) > .001 and
                sum(intersection(c[3], r) for r in parts) >= .7*rect_area(c[3])]
        if fraction < .45 and not hits:
            return None
        return fraction, parts, len(hits)

    def cells(self, rect):
        l, t, r, b = (max(0, min(15, int(16*v/d))) for v, d in zip(rect, (self.w, self.h, self.w, self.h)))
        return range(l, r+1), range(t, b+1)

    def add(self, rect, seq, kind, color, alpha, obj):
        item = (tuple(rect), seq, kind, color, alpha, obj)
        if kind == 'image' and obj.get('opacity', 0) >= .94 and not obj.get('maskSource'):
            self.images.append(tuple(rect))
        xs, ys = self.cells(rect)
        if len(xs)*len(ys) >= 20:
            self.large.append(item)
        else:
            for x in xs:
                for y in ys:
                    self.grid[x, y].append(item)

    def scan_at(self, rect, bounds):
        # A scan may be tiled or painted *after* its search layer. A logo or
        # an isolated patch over text is not sufficient evidence of a scan.
        if self.scan_regions is None:
            self.scan_regions = []
            if 0 < len(self.images) <= 256:
                tiles = [(clipped(r, bounds), 1) for r in self.images if intersection(r, bounds)]
                regions = self.regions(tiles)
                if sum(map(rect_area, regions)) >= .6 * rect_area(bounds):
                    self.scan_regions = regions
        return (self.scan_regions and self.reserve(len(self.scan_regions)) and
                sum(overlap(rect, r) for r in self.scan_regions) >= .9)

    def candidates(self, rect):
        xs, ys = self.cells(rect)
        seen = set()
        lists = [self.large] + [self.grid[x, y] for x in xs for y in ys]
        for group in lists:
            if len(group) > 512:
                self.s.warn('overlapLimit')
            for item in group[-512:]:
                if id(item) in seen:
                    continue
                seen.add(id(item))
                if len(seen) > 768:
                    self.s.warn('overlapLimit')
                    return
                if intersection(rect, item[0]):
                    yield item


def vector_objects(s, page, surfaces, device):
    for drawing in page.get_drawings():
        bounds, seq = drawing['rect'], drawing['seqno']
        color = drawing.get('fill')
        filled = color is not None
        alpha = drawing.get('fill_opacity' if filled else 'stroke_opacity')
        alpha = float(alpha if alpha is not None else 1)
        paint = device.at(seq) if device else {}
        alpha = paint.get('alpha', alpha)
        color = rgb(color if filled else drawing.get('color'))
        items = drawing['items']
        rectangle = filled and len(items) == 1 and items[0][0] == 're'
        row = s.obj('rectangle' if rectangle else 'vector', box=geometry(page, bounds), order=seq,
                    opacity=round(alpha, 3), color=rgb_hex(color), layer=clean(drawing.get('layer'), 100),
                    paths=len(items), **paint_details(paint))
        if drawing.get('width') is not None:
            row['lineWidth'] = round(drawing['width'], 3)
        if filled and drawing.get('color') is not None:
            row['strokeColor'] = rgb_hex(rgb(drawing.get('color')))
        if alpha < .999:
            s.facts['transparent'] += 1
            if alpha <= .01:
                s.find('object', 'transparentObject', page.number, row)
        if (filled and items and all(i[0] == 're' for i in items) and
                not (paint.get('maskSource') or paint.get('softMask'))):
            if len(items) > 256:
                s.warn('overlapLimit')
                continue
            # A path may paint several bars or the outline of a box. Its
            # bounding rectangle alone would hide the empty space between bars.
            pieces = [(clipped(i[1], paint.get('clip')), -1 if len(i)>2 and i[2]<0 else 1)
                      for i in items]
            parts = surfaces.regions([(r,d) for r,d in pieces if rect_area(r)>0], drawing.get('even_odd'))
            for surface in parts:
                surfaces.add(surface, seq, 'rectangle', color, alpha, row)


def image_objects(s, page, surfaces, device):
    images = iter(page.get_image_info())
    for order, (kind, bbox, layer) in enumerate(page.get_bboxlog(layers=True)):
        if kind not in ('fill-image', 'fill-imgmask', 'fill-shade'):
            continue
        paint = device.at(order) if device else {}
        alpha = paint.get('alpha', 1)
        properties = paint_details(paint)
        if kind != 'fill-image':
            s.obj('stencil' if kind == 'fill-imgmask' else 'shade', order=order, box=geometry(page,bbox),
                  layer=clean(layer, 100), opacity=round(alpha, 3), **properties)
            continue
        image = next(images, {})
        w, h = image.get('width', 0), image.get('height', 0)
        name = clean(image.get('cs-name'), 60) or properties.get('space', '')
        properties.pop('space', None)
        box = geometry(page, bbox)
        dpi = round(min(w / max(.01, bbox[2]-bbox[0]), h / max(.01, bbox[3]-bbox[1])) * 72)
        row = s.obj('image', box=box, order=order, layer=clean(layer, 100), space=name,
                    width=w, height=h, dpi=dpi, bits=image.get('bpc', 0), opacity=round(alpha, 3), **properties)
        if alpha < .999:
            s.facts['transparent'] += 1
        surface = clipped(bbox, paint.get('clip'))
        if 0 < dpi < 120 and box[2]*box[3] > .02:
            s.find('preflight', 'imageDpi', page.number, row, dpi=dpi)
        if 'RGB' in name:
            s.facts['rgbImages'] += 1
        if 'CMYK' in name:
            s.facts['cmykImages'] += 1
        if image.get('has-mask') or paint.get('softMask') or paint.get('maskSource'):
            row['mask'] = True
            s.facts['maskedImages'] += 1
            # A transparent image need not conceal the text below it.
            if rect_area(surface):
                surfaces.add(surface, order, 'image', None, 0, row)
        elif alpha > .01 and rect_area(surface):
            surfaces.add(surface, order, 'image', None, alpha, row)


def annotations(s, page, surfaces):
    for xref, kind, _ in page.annot_xrefs():
        # Popup and Link are not ordinary MuPDF annotations. Read dictionaries
        # directly and account for inherited field types and password flags.
        try:
            doc = page.parent
            def get(name):
                return key(doc, xref, name)
            raw = get('Rect')
            rect = None
            if raw.startswith('['):
                coords = [float(n) for n in re.findall(r'[+-]?(?:\d+(?:\.\d*)?|\.\d+)', raw)]
                if len(coords) == 4:
                    rect = pdf.Rect(coords).normalize() * page.transformation_matrix
            alpha = min(1, max(0, float(get('CA') or 1)))
            field = kind == pdf.PDF_ANNOT_WIDGET
            subtype = (get('FT') or get('Parent/FT') or '/Widget') if field else get('Subtype')
            row = s.obj('field' if field else 'annotation', xref=xref, subtype=clean(subtype.lstrip('/'), 50),
                        opacity=round(alpha, 3))
            if rect is not None:
                row['box'] = geometry(page, rect)
            if int(get('F') or 0) & (1 | 2 | 32):
                s.find('object', 'hiddenAnnotation', page.number, row)
            elif kind == pdf.PDF_ANNOT_REDACT:
                s.find('cover', 'pendingRedaction', page.number, row)
            elif kind == pdf.PDF_ANNOT_SQUARE and rect is not None:
                fill = get('IC')
                if fill.startswith('[') and fill != '[]':
                    color = rgb([float(n) for n in fill[1:-1].split()])
                    row['color'] = rgb_hex(color)
                    surfaces.add(rect, 2**31, 'rectangle', color, alpha, row)
            if field:
                flags = int(get('Ff') or get('Parent/Ff') or '0')
                row['readOnly'] = bool(flags & 1)
                row['required'] = bool(flags & 2)
                if subtype == '/Tx' and flags & 8192:
                    row['passwordField'] = True
                elif subtype in ('/Tx', '/Ch'):
                    # Detect risks locally. Do not return field values to the UI.
                    s.auxiliary(row, get('V') or get('Parent/V'), 'fieldValue', reveal=False)
            elif kind not in (pdf.PDF_ANNOT_POPUP, pdf.PDF_ANNOT_LINK):
                s.auxiliary(row, ' '.join([get('Subj'), get('Contents')]), 'annotation')
            if get('A/S') == '/JavaScript':
                s.find('object', 'javascript', page.number, row)
            if get('AA'):
                s.find('object', 'actions', page.number, row)
            if kind == pdf.PDF_ANNOT_FILE_ATTACHMENT:
                s.find('object', 'attachments', page.number, row, count=1)
        except Exception:
            s.warn('annotationsPartial')


class PaperSample:
    """For image backgrounds, estimate the surrounding paper only if a clear
    majority of the sampled pixels agree. Never infer a covered word from it."""
    def __init__(self, page):
        self.page = page
        self.pix = None

    def estimate(self, box):
        if self.pix is None:
            fac = min(2, 960/max(self.page.rect.width, self.page.rect.height))
            self.pix = self.page.get_pixmap(matrix=pdf.Matrix(fac, fac), annots=False)
        p = self.pix
        x, y, w, h = box
        samples = Counter()
        for i in range(12):
            for j in (-.08, .1, .9, 1.08):
                u, v = int((x + (i+.5)*w/12)*p.width), int((y+j*h)*p.height)
                if 0 <= u < p.width and 0 <= v < p.height:
                    samples[tuple(c//8 for c in p.pixel(u, v))] += 1
        if not samples:
            return None
        dominant, count = samples.most_common(1)[0]
        return tuple((8*c+3.5)/255 for c in dominant) if count >= max(8, .65*samples.total()) else None


def local_contrast(surfaces, rect, chars, below, fg, alpha):
    """Look for a short, low-contrast part of an otherwise legible run."""
    if (not below or not any(color is not None and opacity > .01 and overlap(rect, surface) < .999
                             for surface, color, opacity in below) or
            not surfaces.reserve(len(chars)*len(below))):
        return None
    worst, hits = None, []
    for char in chars:
        glyph = char[3]
        if char[0] <= 32 or rect_area(glyph) < .001:
            continue
        paper = (1., 1., 1.)
        for surface, color, opacity in below:
            if overlap(glyph, surface) < .72:
                continue
            if color is None or opacity >= .99:
                paper = color
            elif paper is not None:
                paper = tuple(a*opacity + b*(1-opacity) for a, b in zip(color, paper))
        if paper is None:
            continue
        code, ratio = color_reason(fg, paper, alpha)
        if code:
            hits.append(glyph)
            if worst is None or ratio < worst[1]:
                worst = code, ratio, paper
    return (*worst, hits) if worst else None


def text_object(s, page, span, surfaces, bounds, paper, disabled=False, device=None):
    text = ''.join(chr(ch[0]) if 0 < ch[0] <= 0x10ffff and not 0xd800 <= ch[0] <= 0xdfff
                   else '\ufffd' for ch in span['chars'])
    if not text.strip():
        return
    rect, order = span['bbox'], span['seqno']
    # Search layers often include a synthetic trailing space in the word
    # advance. It can extend outside the crop box even when all letters fit.
    if span['type'] == 3 and text != text.strip():
        ink = [c[3] for c in span['chars'] if c[0] > 32 and rect_area(c[3]) > .001]
        if ink:
            rect = (min(r[0] for r in ink), min(r[1] for r in ink),
                    max(r[2] for r in ink), max(r[3] for r in ink))
    box = geometry(page, rect)
    fg, alpha = rgb(span.get('color')), float(span.get('opacity', 1))
    paint = device.at(order) if device else {}
    alpha = paint.get('alpha', alpha)
    size = float(span.get('size', 0))
    layer = clean(span.get('layer'), 100)
    detail = dict(box=box, font=clean(span.get('font'), 100), size=round(size, 2),
                  color=rgb_hex(fg), opacity=round(alpha, 3), layer=layer, order=order,
                  mode=span['type'], **paint_details(paint))
    reasons = []
    if disabled:
        reasons.append('hiddenLayer')
    if paint.get('maskSource'):
        reasons.append('maskSource')
    if paint.get('clip') is not None and rect_area(rect) > .001:
        fraction = overlap(rect, paint['clip'])
        if fraction < .6 or (fraction < .99 and any(
                c[0] > 32 and rect_area(c[3]) > .001 and overlap(c[3], paint['clip']) < .1
                for c in span['chars'])):
            reasons.append('pathClip')
            detail['visibleFraction'] = round(fraction, 3)
    # Horizontal scaling in OCR placeholder fonts can report a size smaller
    # than 3 pt for a normal-height period or a narrow letter.
    narrow_ocr = (span['type'] == 3 and 'glyphlessfont' in detail['font'].lower()
                  and abs(span.get('dir', (1, 0))[0]) > .98 and rect[3]-rect[1] >= 3)
    if size < 3 and not narrow_ocr:
        reasons.append('tiny')
    if alpha < .999:
        s.facts['transparent'] += 1
    if not intersection(bounds, rect) and rect_area(rect) > .001:
        reasons.append('outside')
    elif 0 < overlap(rect, bounds) < .7:
        reasons.append('clipped')
    bg = (1., 1., 1.)
    below, above = [], []
    if not disabled and 'outside' not in reasons:
        for surface, seq, kind, color, opacity, obj in sorted(surfaces.candidates(rect), key=lambda x: x[1]):
            fraction = overlap(rect, surface)
            if seq < order:
                below.append((surface, color, opacity))
                if fraction >= .72:
                    if kind == 'image':
                        bg = None
                    elif opacity >= .99:
                        bg = color
                    elif bg:
                        bg = tuple(a*opacity + b*(1-opacity) for a, b in zip(color, bg))
            elif seq > order and opacity >= .94:
                above.append((surface, kind, obj))
    # Render mode 3 draws no ink. Image paint order alone cannot tell us
    # whether its contents match the pixels. Keep non-image covers as risks.
    if span['type'] == 3:
        above = [item for item in above if item[1] != 'image']
    cover = surfaces.covers(rect, span['chars'], above)
    if span['type'] == 3:
        if not reasons and not cover and alpha >= .94 and surfaces.scan_at(rect, bounds):
            reasons.append('scanText')
        elif not reasons:
            reasons.append('invisible')
    elif alpha <= .01:
        reasons.append('transparent')
    elif cover and not disabled:
        fraction, parts, count = cover
        # Keep a short list of actual painting objects, in reverse paint order.
        # The text is always quarantined as a whole even for one covered digit.
        sources = {}
        for _, kind, obj in reversed(above):
            obj['cover'] = True
            if obj['index'] >= 0:
                sources[obj['index']] = obj
        _, kind, obj = above[-1]
        reasons.append('coveredImage' if kind == 'image' else 'covered')
        detail.update(coverIndex=obj['index'], coverage=round(fraction, 3),
                      coverIndices=list(sources)[:32], coverCount=len(sources), affectedGlyphs=count,
                      riskAreas=[geometry(page, r) for r in sorted(parts, key=rect_area, reverse=True)[:16]])
        if 'color' in obj:
            detail['coverColor'] = obj['color']
    elif not disabled and 'outside' not in reasons:
        local = local_contrast(surfaces, rect, span['chars'], below, fg, alpha)
        if local:
            code, ratio, bg, hits = local
            detail.update(background=rgb_hex(bg), contrast=ratio, affectedGlyphs=len(hits),
                          riskAreas=[geometry(page, r) for r in hits[:16]])
            reasons.append(code)
        elif bg is None:
            bg = paper.estimate(box)
        if not local and bg is not None:
            code, ratio = color_reason(fg, bg, alpha)
            detail.update(background=rgb_hex(bg), contrast=ratio)
            if code:
                reasons.append(code)
        elif not local and alpha < .14:
            reasons.append('lowOpacity')
    s.text(text, reasons, **detail)


def inspect_page(s, doc, number, native, disabled, seen, press):
    page = doc[number]
    bounds = page.rect * page.derotation_matrix
    if bounds.is_empty or bounds.is_infinite:
        raise ValueError('Invalid page geometry')
    fonts(s, doc, number, seen)
    index = SurfaceIndex(bounds, s)
    paper = PaperSample(page)
    try:
        device = observe(page)
    except (MemoryError, RecursionError):
        raise
    except Exception:
        device = None
    if not device or device.partial:
        s.warn('paintPartial')
    vector_objects(s, page, index, device)
    image_objects(s, page, index, device)
    annotations(s, page, index)
    traces = body_traces(page)
    for span in traces:
        text_object(s, page, span, index, bounds, paper, device=device)
    if device:
        by_order = {r['order']: r for r in s._objects if 'order' in r}
        for origin, text, order in device.alternatives:
            item = by_order.get(order, {})
            s.facts['markedAlternatives'] = s.facts.get('markedAlternatives', 0)+1
            if clean(text, 8192) == item.get('text') or not text.strip():
                continue
            row = s.obj('alternative', order=order, origin=origin)
            if 'box' in item:
                row['box'] = item['box']
            s.find('object', 'markedText', number, row, origin=origin)
            s.auxiliary(row, text, origin)
            if 'text' not in row:
                row['text'] = clean(text, 512)
    if disabled:
        for span in suppressed_text(page, traces, native, disabled):
            text_object(s, page, span, index, bounds, paper, True)
    if key(doc, page.xref, 'AA'):
        s.find('object', 'actions', number)
    press.page(s, doc, page, device)


def inspect_pdf(s, stream, password, certificate):
    doc = open_pdf(s, stream, password, certificate)
    if doc is None:
        return
    if not 0 < len(doc) <= 50000:
        raise ValueError('Page count')
    s.pdf = doc
    s.pages = len(doc)
    s.viewable = True
    s.facts.update(transparent=0, rgbImages=0, cmykImages=0, maskedImages=0)
    document_info(s, doc)
    if not s.security.get('copy'):
        return
    revision_history(s, doc, stream)
    native, disabled = layer_state(s, doc)
    press = PrintReview()
    seen = set()
    if s.pages > MAX_UNITS:
        s.warn('pagesLimit')
    for i in range(min(s.pages, MAX_UNITS)):
        s.begin(i)
        try:
            inspect_page(s, doc, i, native, disabled, seen, press)
        except (MemoryError, RecursionError):
            raise
        except Exception:
            s.warn('pagePartial')
            s.find('object', 'pageError', i)
        s.end()
    s.facts['fonts'] = len(seen)
    s.press = press.finish(s)


def proof_info(data, profile, space):
    label = clean(profile.profile_description,256)
    if prompt(label) or any(sensitive(label)):
        label = ''
    return dict(bytes=data,space=space,name=label[:90],version=f'{data[8]}.{data[9]>>4}.{data[9]&15}')


def load_proof(stream):
    """Only an explicitly granted CMYK output profile can override the preview."""
    from PIL import ImageCms
    try:
        data=stream.read((16<<20)+1)
        if (not 128<=len(data)<=16<<20 or data[36:40]!=b'acsp' or int.from_bytes(data[:4])!=len(data)
                or data[8] not in (2,4) or data[12:20]!=b'prtrCMYK'):
            raise ProofRejected()
        profile=ImageCms.ImageCmsProfile(BytesIO(data)).profile
        if profile.xcolor_space.strip()!='CMYK' or profile.device_class.strip()!='prtr':
            raise ProofRejected()
        cs=M.fz_new_icc_colorspace(M.fz_colorspace_type(pdf.csCMYK.this),0,'MoRead preview',
                                   M.fz_new_buffer_from_copied_data(data))
        if M.fz_colorspace_n(cs)!=4 or not M.fz_colorspace_is_icc(cs):
            raise ProofRejected()
        return proof_info(data,profile,pdf.Colorspace(cs))
    except (MemoryError,RecursionError):
        raise
    except Exception as error:
        raise ProofRejected() from error


def render(doc, index, edge, plate='', inkspace=None, toggled=(), profile=None, intent=1, limit=300,
           allow_spots=True):
    """Apply user changes to this one preview, including the error path."""
    native = pdf._as_pdf_document(doc)
    states = {i: bool(M.pdf_layer_is_enabled(native, i)) for i in toggled}
    try:
        for i, enabled in states.items():
            M.pdf_enable_layer(native, i, int(not enabled))
        page = raster(doc,index,edge,plate,inkspace,profile,intent,limit,allow_spots)
        page['toggled'] = list(toggled)
        return page
    finally:
        for i, enabled in states.items():
            M.pdf_enable_layer(native, i, int(enabled))


def object_detail(s, number, index, part):
    """Rasterize a bounded crop from the open page, with its original appearances."""
    if (s.pdf is None or not s.readable() or s.security.get('copy') is not True or
            any(type(n) is not int for n in (number, index, part)) or number not in s.units or
            not 0 <= index < len(s.units[number])):
        raise ValueError('Object unavailable')
    row = s.units[number][index]
    areas = row.get('riskAreas', ())
    if not -1 <= part < len(areas) or row.get('index') != index:
        raise ValueError('Region unavailable')
    box = row.get('box') if part == -1 else areas[part]
    if not box or len(box) != 4 or not all(math.isfinite(v) for v in box):
        raise ValueError('Region unavailable')
    page = s.pdf[number]
    paper = page.rect
    x, y, w, h = box
    left, top = paper.x0 + x*paper.width, paper.y0 + y*paper.height
    target = pdf.Rect(left, top, left+w*paper.width, top+h*paper.height) & paper
    if target.is_empty or target.is_infinite or not 0 < max(paper.width, paper.height) <= 1e7:
        raise ValueError('Outside visible area')
    margin = max(3., min(32., min(target.width, target.height)*.6))
    crop = pdf.Rect(target.x0-margin, target.y0-margin,
                    target.x1+margin, target.y1+margin) & paper
    scale = min(64., 1534/crop.width, 878/crop.height, 1e7/max(paper.width, paper.height))
    pix = page.get_pixmap(matrix=pdf.Matrix(scale,scale), clip=crop,
                          colorspace=pdf.csRGB, alpha=False, annots=True)
    if (not 0 < pix.width <= 1536 or not 0 < pix.height <= 880 or
            pix.n != 3 or pix.stride != pix.width*3):
        raise ValueError('Region too large')
    return dict(page=number, index=index, part=part, width=pix.width, height=pix.height,
                rgb=b64encode(pix.samples_mv).decode('ascii'))


MAX_SPOTS = 16


def page_inks(page):
    """Enumerate the page-local Separation/DeviceN names, never file paths."""
    spots = M.fz_page_separations(pdf._as_fz_page(page))
    count = M.fz_count_separations(spots) if spots.m_internal else 0
    names = []
    if 0 < count <= MAX_SPOTS:
        for index in range(count):
            value = M.fz_separation_name(spots, index) or ''
            label = clean(value, 100)
            if (len(value) > 100 or prompt(label) or any(sensitive(label)) or
                    re.search(r'[<>\x00-\x1f\u200b-\u200f\u202a-\u202e\u2060-\u206f]', value)):
                label = ''
            names.append(label)
    return spots, count, names


def ink_planes(page, matrix, colorspace, spots, count):
    # MuPDF packs process components first, then enabled spot planes.
    # Keeping every spot separate here also keeps spot-only artwork out
    # of the four-process-ink total, even for a page with several spots.
    for index in range(count):
        M.fz_set_separation_behavior(spots, index, M.FZ_SEPARATION_SPOT)
    if M.fz_count_active_separations(spots) != count:
        raise PlateRejected()
    raw = M.fz_new_pixmap_from_page_with_separations(
        pdf._as_fz_page(page), pdf.JM_matrix_from_py(matrix), colorspace.this, spots, 0)
    pix = pdf.Pixmap('raw', raw)
    if pix.n != 4 + count or pix.alpha or pix.stride != pix.n * pix.width:
        raise PlateRejected()
    return pix


def process_pixmap(page, matrix, colorspace, spots, count):
    if not 0 <= count <= MAX_SPOTS:
        raise PlateRejected()
    if not count:
        return page.get_pixmap(matrix=matrix, colorspace=colorspace, annots=True, alpha=False)
    try:
        return ink_planes(page, matrix, colorspace, spots, count)
    except (MemoryError, RecursionError):
        raise
    except Exception as exc:
        raise PlateRejected() from exc


def ink_readings(ink):
    return dict(averageInk=round(100 * sum(ink) / (255 * len(ink)), 2),
                peakCoverage=round(100 * max(ink) / 255, 2),
                inkArea=round(100 * (len(ink) - ink.count(0)) / len(ink), 2))


def measure_inks(session, number):
    """Return numbers only, for one page in its default layer state."""
    if (session.pdf is None or not session.readable() or not session.security.get('copy')
            or type(number) is not int or not 0 <= number < min(session.pages, MAX_UNITS)):
        raise ValueError('Invalid ink survey')
    row = dict(page=number, limit=session.ink_limit)
    try:
        page = session.pdf[number]
        w, h = page.rect.width, page.rect.height
        if not 0 < max(w, h) < 1e7 or min(w, h) <= 0:
            raise PlateRejected()
        factor = min(8, 640 / max(w, h))
        spots, count, _ = page_inks(page)
        profile = session.preview_icc or session.output_icc
        space = profile['space'] if profile else pdf.csCMYK
        pix = process_pixmap(page, pdf.Matrix(factor, factor), space, spots, count)
        if (not 0 < pix.width <= 642 or not 0 < pix.height <= 642 or
                pix.n != 4 + count or pix.stride != pix.n * pix.width):
            raise PlateRejected()
        data = pix.samples
        channels = [data[i::pix.n] for i in range(pix.n)]
        peak = over = 0
        for pixel in zip(*channels[:4]):
            total = sum(pixel)
            peak = max(peak, total)
            over += total * 100 > session.ink_limit * 255
        row.update(measured=True, width=pix.width, height=pix.height, overPixels=over,
                   peakInk=round(100 * peak / 255, 2),
                   overLimit=round(100 * over / (pix.width * pix.height), 3),
                   plates=[ink_readings(ink) for ink in channels])
    except (MemoryError, RecursionError):
        raise
    except Exception:
        row.update(measured=False)
    return row


def raster(doc, index, edge, plate, inkspace, profile=None, intent=1, limit=300, allow_spots=True):
    """Only bounded, packed RGB pixels leave the worker. CMYK channels
    simulate process inks via MuPDF's device transform, not a press proof."""
    page = doc[index]
    w, h = page.rect.width, page.rect.height
    if not 0 < max(w, h) < 1e7 or min(w, h) <= 0:
        raise ValueError('Page dimensions')
    factor = min(8, max(300, min(1664, int(edge))) / max(w, h))
    spot = int(plate[1:]) if re.fullmatch(r'S(?:[0-9]|1[0-5])',plate) else -1
    if spot < 0 and plate not in ('', 'C', 'M', 'Y', 'K', 'TAC','Proof'):
        raise ValueError('Plate')
    try:
        spots, count, names = page_inks(page) if allow_spots else (None, 0, [])
    except (MemoryError, RecursionError):
        raise
    except Exception:
        spots, count, names = None, -1, []
    matrix = pdf.Matrix(factor, factor)
    colorspace = (inkspace or pdf.csCMYK) if plate else pdf.csRGB
    if spot >= 0 and spot >= len(names):
        raise PlateRejected()
    if plate and plate != 'Proof':
        pix = process_pixmap(page, matrix, colorspace, spots, count)
    else:
        pix = page.get_pixmap(matrix=matrix, colorspace=colorspace, annots=True, alpha=False)
    if not 0 < pix.width <= 1666 or not 0 < pix.height <= 1666:
        raise ValueError('Render size')
    data = pix.samples
    info = dict(spotNames=names, spotCount=count)
    for name in ('mediabox', 'cropbox', 'trimbox', 'bleedbox', 'artbox'):
        box = getattr(page, name)
        info[name] = [round(box.width * 25.4 / 72, 2), round(box.height * 25.4 / 72, 2)]
    info['explicitBoxes'] = [k.lower() for k in page_boxes(doc, page)]
    if plate == 'Proof':
        # Preview of the actual four-channel simulation in sRGB. The intent
        # affects conversion from process colours to display colours only.
        from PIL import Image, ImageCms
        if not profile or pix.n!=4:
            raise ProofRejected()
        inks=Image.frombytes('CMYK',(pix.width,pix.height),data)
        converted=ImageCms.profileToProfile(inks,ImageCms.ImageCmsProfile(BytesIO(profile)),
                ImageCms.createProfile('sRGB'),renderingIntent=intent,outputMode='RGB')
        data=converted.tobytes()
    elif plate == 'TAC':
        if count:
            process = bytearray(pix.width * pix.height * 4)
            for component in range(4):
                process[component::4] = data[component::pix.n]
            data = process
        data, metrics = total_ink(data,limit)
        info.update(metrics)
    elif plate:
        channel_index = 4 + spot if spot >= 0 else 'CMYK'.index(plate)
        ink = data[channel_index::pix.n]
        info.update(ink_readings(ink))
        channel = ink.translate(bytes(reversed(range(256))))
        rgb_bytes = bytearray(b'\xff' * (len(channel)*3))
        for offset in range(3):
            if spot >= 0 or plate == 'K' or offset == 'CMY'.index(plate):
                rgb_bytes[offset::3] = channel
        data = rgb_bytes
    return dict(width=pix.width, height=pix.height, rgb=b64encode(data).decode('ascii'),
                widthPt=round(w, 2), heightPt=round(h, 2), rotation=page.rotation, plate=plate, **info)



def output_intent(s, doc):
    """Inspect dictionaries even when the array or the intent is an indirect object.

    A profile is used for the plates only when the PDF renderer recognizes
    that same four-component output space. Other devices retain a clear label.
    """
    native = pdf._as_pdf_document(doc)
    get = M.pdf_dict_gets
    root = get(M.pdf_trailer(native), 'Root')
    intents = get(root, 'OutputIntents')
    n = M.pdf_array_len(intents)
    s.facts['outputIntents'] = n
    if not n:
        s.find('preflight', 'noOutputIntent', -1)
        return
    if n > 1:
        s.find('preflight', 'multipleIntents', -1, count=n)
    intent = M.pdf_array_get(intents, 0)
    condition = clean(M.pdf_to_text_string(get(intent, 'OutputConditionIdentifier')), 128)
    if prompt(condition) or any(sensitive(condition)):
        s.meta('OutputConditionIdentifier', condition)
        condition = '…'
    s.facts['outputProfile'] = condition
    s.facts['intent'] = clean(M.pdf_to_name(get(intent, 'S')), 40)
    profile = get(intent, 'DestOutputProfile')
    s.facts['icc'] = bool(M.pdf_is_stream(profile))
    if not s.facts['icc']:
        s.find('preflight', 'iccMissing', -1)
        return
    xref = M.pdf_to_num(profile)
    if not 0 < xref < doc.xref_length() or not 0 < int(key(doc, xref, 'Length')) <= (16 << 20):
        raise ValueError('Output profile size')
    data = doc.xref_stream_raw(xref)
    encoding = key(doc, xref, 'Filter').replace(' ', '')
    if encoding in ('/FlateDecode', '[/FlateDecode]', '/Fl', '[/Fl]'):
        import zlib
        reader = zlib.decompressobj()
        data = reader.decompress(data, (16 << 20)+1)
        if not reader.eof:
            raise ValueError('Output profile decoding')
    elif encoding:
        raise ValueError('Output profile filter')
    if not 128 <= len(data) <= (16 << 20) or data[36:40] != b'acsp' or int.from_bytes(data[:4]) != len(data):
        raise ValueError('ICC header')
    from PIL import ImageCms
    icc = ImageCms.ImageCmsProfile(BytesIO(data)).profile
    device = clean(icc.xcolor_space, 8)
    components = int(key(doc, xref, 'N'))
    if components != {'CMYK': 4, 'RGB': 3, 'GRAY': 1}.get(device):
        raise ValueError('ICC channel mismatch')
    s.facts.update(iccClass=clean(icc.device_class, 8), iccVersion=f'{data[8]}.{data[9]>>4}.{data[9]&15}',
                   iccSpace=device, iccPCS=clean(icc.connection_space, 8), iccChannels=components,
                   iccBytes=len(data), iccIntent=clean(('Perceptual', 'Relative', 'Saturation', 'Absolute')[icc.rendering_intent]))
    s.meta('ICC', icc.profile_description)
    if device == 'CMYK' and n == 1:
        space = M.pdf_document_output_intent(native)
        if not space or M.fz_colorspace_n(space) != 4 or not M.fz_colorspace_is_icc(space):
            raise ValueError('Renderer did not accept the output intent')
        s.inkspace = pdf.Colorspace(space)
        s.output_icc = proof_info(data,icc,s.inkspace)


def total_ink(data,limit=300):
    # Count the four raster channels before display conversion.
    if not data or len(data) % 4:
        raise ValueError('Invalid CMYK plane')
    samples = memoryview(data)
    peak = over = high = 0
    count = len(data)//4
    red = bytearray(count)
    green = bytearray(count)
    blue = bytearray(count)
    for i, pixel in enumerate(zip(*(samples[k::4] for k in range(4)))):
        total = sum(pixel)
        if total > peak:
            peak = total
        if total > 765:
            high += 1
        if total*100 > limit*255:
            red[i], green[i], blue[i] = 211, 36, 38
            over += 1
        else:
            red[i] = green[i] = blue[i] = 255 - total//4
    out = bytearray(3 * count)
    out[::3], out[1::3], out[2::3] = red, green, blue
    return out, dict(peakInk=round(peak * 100 / 255, 1), over300=round(100 * high/count, 3),
                     inkLimit=limit, overLimit=round(100 * over/count, 3))
