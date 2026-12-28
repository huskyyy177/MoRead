"""Bounded static PDF dictionary inspection. No action, attachment or URI is opened."""
from collections import Counter
from urllib.parse import urlsplit
import re

import pymupdf as pdf

from inspector import clean, prompt, sensitive

M = pdf.mupdf
GET = M.pdf_dict_gets
MAX_NODES = 450000
MAX_DIRECT = 20000
MAX_DEPTH = 100
MAX_DETAILS = 256
ACTION_TYPES = {
    'JavaScript': 'scriptActions', 'Launch': 'launchActions', 'URI': 'uriActions',
    'GoToR': 'remoteActions', 'GoToE': 'embeddedActions', 'SubmitForm': 'submitActions',
    'ImportData': 'importActions', 'Rendition': 'mediaActions', 'Movie': 'mediaActions',
    'Sound': 'mediaActions', 'GoTo3DView': 'mediaActions', 'SetOCGState': 'layerActions',
}


def nonempty(obj):
    return not M.pdf_is_null(obj)


def text(obj):
    if M.pdf_is_string(obj):
        return M.pdf_to_text_string(obj) or ''
    if M.pdf_is_name(obj):
        return M.pdf_to_name(obj) or ''
    return ''


def field(obj, name):
    return text(GET(obj, name))


def link_type(uri):
    try:
        scheme = urlsplit(uri.strip()).scheme.lower()
    except ValueError:
        return 'other'
    if scheme in ('http', 'https', 'mailto', 'ftp'):
        return scheme
    if scheme == 'file' or uri.startswith(('\\\\', '//')) or re.match(r'^[a-zA-Z]:[/\\]', uri):
        return 'file'
    return 'other' if scheme else 'relative'


def inventory(s, doc):
    native = pdf._as_pdf_document(doc)
    trailer = M.pdf_trailer(native)
    root = GET(trailer, 'Root')
    counters = Counter()
    pages = {}
    for i in range(min(5000, len(doc))):
        pages[M.pdf_to_num(M.pdf_lookup_page_obj(native, i))] = i
    s.facts['catalogLanguage'] = clean(field(root, 'Lang'), 36) if re.fullmatch(
        r'[A-Za-z]{2,8}(?:-[a-zA-Z0-9]{1,8})*', field(root, 'Lang')) else ''
    if not s.facts['catalogLanguage']:
        del s.facts['catalogLanguage']
    if doc.version_count > 1 and s.security['encryption'] != 'certificate':
        s.find('object', 'incrementalHistory', -1, count=doc.version_count)
    stack = [(root, 0, -1, 0)]
    visited = set()
    embedded = set()
    processed = details = 0

    def note(code, page, ref, **facts):
        nonlocal details
        counters[code] += 1
        if details < MAX_DETAILS:
            details += 1
            s.find('object', code, page, xref=ref, **facts)
        elif details == MAX_DETAILS:
            s.facts['inventoryTruncated'] = True

    def scan_property(value, name):
        if value and (prompt(value) or any(sensitive(value))):
            s.meta(f'PDF · {name} #{ref}', value)

    while stack:
        node, depth, page, ref = stack.pop()
        processed += 1
        if processed > MAX_NODES or len(visited) > 100000:
            s.warn('inventoryPartial')
            break
        if depth > MAX_DEPTH:
            s.warn('inventoryPartial')
            continue
        if M.pdf_is_indirect(node):
            ref = M.pdf_to_num(node)
            if ref in visited:
                continue
            visited.add(ref)
            page = pages.get(ref, page)
        if M.pdf_is_array(node):
            count = M.pdf_array_len(node)
            if count > MAX_DIRECT or processed + len(stack) + count > MAX_NODES:
                s.warn('inventoryPartial')
                continue
            for i in reversed(range(count)):
                stack.append((M.pdf_array_get(node, i), depth + 1, page, ref))
            continue
        if not M.pdf_is_dict(node):
            continue
        kind = field(node, 'Type')
        if kind == 'EmbeddedFile':
            size = M.pdf_to_int64(GET(GET(node, 'Params'), 'Size'))
            note('embeddedStreams', page, ref, **({'bytes': size} if 0 < size <= 2**53 else {}))
        if kind == 'Filespec' or nonempty(GET(node, 'EF')):
            ef = GET(node, 'EF')
            if nonempty(ef):
                for name in ('UF','F','DOS','Mac','Unix'):
                    stream = GET(ef,name)
                    number = M.pdf_to_num(stream)
                    if not number or number in embedded or not M.pdf_is_stream(stream):
                        continue
                    embedded.add(number)
                    size = M.pdf_to_int64(GET(GET(stream,'Params'),'Size'))
                    s.attachment(field(node,'UF') or field(node,'F') or field(node,name),size,number)
            for k in ('UF','F','Desc') if not nonempty(ef) else ('Desc',):
                scan_property(field(node, k), k)
        if kind in ('Annot', 'Outlines') or nonempty(GET(node, 'Dest')) or nonempty(GET(node, 'A')):
            scan_property(field(node, 'Title'), 'Title')
        if nonempty(GET(node, 'JS')) and field(node, 'S') != 'JavaScript':
            note('scriptActions', page, ref)
        action = field(node, 'S')
        if action in ACTION_TYPES and (kind in ('', 'Action') or nonempty(GET(node, 'JS'))):
            facts = {}
            if action == 'URI':
                uri = field(node, 'URI')
                facts['scheme'] = link_type(uri)
                scan_property(uri, 'URI')
            note(ACTION_TYPES[action], page, ref, **facts)
        if nonempty(GET(node, 'RichMediaContent')) or field(node, 'Subtype') in ('RichMedia', '3D', 'Movie', 'Sound'):
            note('mediaObjects', page, ref)
        if nonempty(GET(node, 'PieceInfo')):
            note('privateData', page, ref)
        if M.pdf_is_stream(node) and nonempty(GET(node, 'F')):
            note('externalStreams', page, ref)
        count = M.pdf_dict_len(node)
        if count > MAX_DIRECT or processed + len(stack) + count > MAX_NODES:
            s.warn('inventoryPartial')
            continue
        for i in reversed(range(count)):
            name = M.pdf_to_name(M.pdf_dict_get_key(node, i))
            # Back references would propagate a single page to unrelated
            # siblings. Visit the page tree before unrelated catalog entries.
            if name in ('Parent', 'Prev', 'P', 'Pg'):
                continue
            child = M.pdf_dict_get_val(node, i)
            if M.pdf_is_indirect(child) or M.pdf_is_array(child) or M.pdf_is_dict(child):
                stack.append((child, depth + 1, page, ref))
    s.facts.update(counters)
    s.facts['catalogObjects'] = len(visited)


def revision_history(s, doc, source):
    """Inspect incremental reference tables only. Never recover old text or files."""
    if doc.version_count <= 1 or s.security.get('encryption') != 'none':
        return
    if (doc.version_count>128 or doc.xref_length()>150000 or s.original_length>128<<20
            or doc.is_repaired):
        s.facts['historyPartial'] = True
        return
    try:
        from pyhanko.pdf_utils.reader import PdfFileReader
        source.seek(0)
        reader = PdfFileReader(source,strict=True)
        table = reader.xrefs
        if table.total_revisions!=doc.version_count:
            raise ValueError('Inconsistent cross-reference history')
        entries = []
        seen = set()
        remaining = 300000
        for i in range(table.total_revisions):
            layout = table.get_xref_container_info(i)
            offset = layout.declared_startxref
            if not 0 <= offset < s.original_length:
                raise ValueError('Reference table bounds')
            refs = table.explicit_refs_in_revision(i)
            freed = table.refs_freed_in_revision(i)
            remaining -= len(refs)+len(freed)
            if remaining < 0:
                raise ValueError('Too many references')
            ids = {r.idnum for r in refs if r.idnum>0}
            freed_ids = {r.idnum for r in freed if r.idnum>0}
            ids.difference_update(freed_ids)
            repeated = ids & seen
            kind = {'STREAM':'xrefStream','STANDARD':'xrefTable'}.get(
                         layout.xref_section_type.name,'xrefHybrid')
            entries.append(dict(number=i+1, layout=kind, offset=offset, first=len(ids)-len(repeated),
                                repeated=len(repeated), freed=len(freed_ids)))
            seen.update(ids)
        s.history = entries
    except (MemoryError,RecursionError):
        raise
    except Exception:
        # A partial optional timeline must not replace the current document
        # inventory or present a guessed sequence of changes.
        s.facts['historyPartial'] = True


def collect_identity(s, doc):
    info = GET(M.pdf_trailer(pdf._as_pdf_document(doc)), 'Info')
    for k in ('Title', 'CreationDate', 'ModDate', 'Trapped', 'GTS_PDFXVersion', 'GTS_PDFXConformance'):
        value = field(info, k)
        if value:
            s.pdfx_info[k] = clean(value, 128)


def collect_xmp(s, name, value, owner):
    if owner and name.endswith('}li'):
        name = owner
    if not name.startswith('{') or not value.strip():
        return
    ns, _, local = name[1:].partition('}')
    allowed = {
        'http://ns.adobe.com/pdfx/1.3/': ('GTS_PDFXVersion', 'GTS_PDFXConformance'),
        'http://www.npes.org/pdfx/ns/id/': ('GTS_PDFXVersion', 'GTS_PDFXConformance'),
        'http://ns.adobe.com/xap/1.0/': ('CreateDate', 'ModifyDate', 'MetadataDate'),
        'http://purl.org/dc/elements/1.1/': ('title',),
        'http://ns.adobe.com/pdf/1.3/': ('Trapped',),
    }
    if local in allowed.get(ns, ()):
        s.pdfx_xmp[local] = clean(value, 128)
