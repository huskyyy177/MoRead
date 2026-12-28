"""Create text-only reading copies from filtered units without importing source
files, links, metadata, images, form fields or executable content.
"""
from datetime import datetime, timezone
from html import escape
from io import BytesIO
import re
from statistics import median
from uuid import uuid4
from zipfile import ZipFile, ZIP_DEFLATED, ZIP_STORED
from inspector import (Session, EditRejected, MAX_VISIBLE_BYTES, MAX_UNITS, prompt, sensitive,
                       _CONTROLS, _TAGS, _SELECTOR_RUN)

XML = '<?xml version="1.0" encoding="UTF-8"?>'
WORD = 'http://schemas.openxmlformats.org/wordprocessingml/2006/main'
REL = 'http://schemas.openxmlformats.org/package/2006/relationships'
OFFICE = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/'
INVALID = re.compile(r'[\x00-\x08\x0b\x0c\x0e-\x1f\ud800-\udfff\ufffe\uffff]')


def arranged(session, confirmed=None, excluded=None):
    """Reconstruct only from accepted run IDs. Never fetch the source text again."""
    units = session.passages(confirmed, excluded)
    pdf = session.fmt == 'PDF'
    if pdf:
        from structure import sort_columns
    result = []
    for page, rows in units:
        entries = []
        for i, value, heading in rows:
            obj = session.units[page][i]
            entries.append(dict(index=i, text=value, heading=heading, box=obj.get('box'),
                                size=obj.get('size',0), paragraph=obj.get('paragraph',0),
                                before=obj.get('leadingSpace'), after=obj.get('trailingSpace')))
        if pdf:
            ordinary = median([v['size'] for v in entries if v['size']>0] or [12])
            if len(entries)>3:
                entries = sort_columns(entries)
            for run in entries:
                if run['size'] >= 1.24*ordinary and len(run['text'])<140:
                    run['heading'] = 1
        body = []
        previous = None
        for run in entries:
            join = False
            if previous and len(body[-1][1])+len(run['text']) < 8192:
                if pdf and previous['box'] and run['box'] and previous['heading']==run['heading']:
                    x,y,w,h = previous['box']
                    left,top,width,height = run['box']
                    same_line = (abs(y+h/2-top-height/2) <= min(h,height)*.32 and
                                 -.004 <= left-x-w <= min(.036,w*.18))
                    continued = (not run['heading'] and w>.23 and abs(x-left)<.018
                                 and .78*h < top-y < 1.62*h and abs(h-height)<.28*h
                                 and previous.get('column')==run.get('column')
                                 and not re.search(r'[.。!?！？:：]$',previous['text']))
                    join = same_line or continued
                    space = not (re.search(r'[\u3400-\u9fff\-]$',previous['text']) or
                                 re.match(r'[，。；？！、,.!?;:]',run['text']))
                elif not pdf and run['paragraph'] and run['paragraph']==previous['paragraph']:
                    join = True
                    space = (previous['after'] or run['before'] or run['index'] != previous['index']+1)
            if join:
                body[-1][1] += (' ' if space else '') + run['text']
                body[-1][2] = int(bool(body[-1][2] or run['heading']))
            else:
                body.append([run['index'],run['text'],run['heading']])
            previous = run
        result.append([page,body])
    return result


def verified_text(values):
    # Reordering and removing runs can create new cross-boundary instructions.
    # Fail before writing any file. A user can amend the draft in place.
    if len(values)>110000 or sum(len(v.encode())+2 for v in values)>MAX_VISIBLE_BYTES + (256<<10):
        raise EditRejected()
    rows = []
    for value in values:
        if (_CONTROLS.search(value) or _TAGS.search(value) or _SELECTOR_RUN.search(value) or INVALID.search(value)
                or prompt(value) or any(sensitive(value))):
            raise EditRejected()
        if value:
            rows.append(dict(text=value,_unit=0,index=len(rows)))
    Session('TXT',lambda *_:None).joined_matches(rows)
    if any(v.get('suspect') or v.get('sensitive') for v in rows):
        raise EditRejected()


def edited(units, options):
    def valid(condition):
        if not condition:
            raise EditRejected()

    def field(value, size=200):
        valid(isinstance(value,str) and len(value)<=size and '\n' not in value and '\r' not in value)
        return value.strip()

    valid(isinstance(options,dict))
    sections = options.get('sections')
    valid(isinstance(sections,list) and 0<len(sections)<=MAX_UNITS)
    title = field(options.get('title',''))
    author = field(options.get('author',''))
    language = field(options.get('language',''),32)
    valid(not language or re.fullmatch(r'[A-Za-z]{2,3}(?:-[A-Za-z0-9]{2,8})*',language))
    originals = dict(units)
    arranged_units, captions = [], {}
    for position, entry in enumerate(sections):
        valid(isinstance(entry,dict))
        n = entry.get('page')
        valid(type(n) is int and (n in originals or n == -1 and 'body' in entry))
        rows = originals.pop(n, [])
        if 'body' in entry:
            text = entry['body']
            valid(isinstance(text,str) and len(text)<=240000)
            rows = []
            for line in text.splitlines():
                line = line.strip()
                if not line:
                    continue
                sub = line.startswith('## ')
                value = field(line[3:] if sub else line,8192)
                valid(value and len(rows)<6000)
                rows.append([len(rows),value,int(sub)])
        valid(rows)
        captions[position+1] = field(entry.get('caption',''))
        if len(rows)>1 and rows[0][2] and rows[0][1]==captions[position+1]:
            rows = rows[1:]
        arranged_units.append([position,rows])
    return arranged_units,captions,title,author,language


def safe_markdown(text):
    safe = re.sub(r'([\\\x60*_\[\]<>|~&])', r'\\\1', text)
    safe = re.sub(r'^(\d{1,9})([.)])(?=\s)', r'\1\\\2', safe)
    safe = re.sub(r'^([#+=-])', r'\\\1', safe)
    safe = re.sub(r'(?i)\b([a-z][a-z0-9+.-]{1,31}):(?=//)', r'\1\\:', safe)
    return re.sub(r'(?i)\bwww\.', r'www\\.', safe)


def paragraphs(units):
    for number, rows in units:
        yield number + 1, [(INVALID.sub('', value), heading) for _, value, heading in rows]


def markdown(units, title, message, label, author):
    lines = ['# ' + safe_markdown(title), '']
    if author:
        lines.extend([safe_markdown(author),''])
    lines.extend(['> ' + message, ''])
    for n, body in paragraphs(units):
        lines.extend(['## ' + safe_markdown(label(n)), ''])
        for text, heading in body:
            # Prevent links, inline HTML and generated block syntax, without
            # littering prose, dates and decimal numbers with backslashes.
            safe = safe_markdown(text)
            lines.extend([('### ' if heading else '') + safe, ''])
    return '\n'.join(lines).encode('utf-8')


def relationship(kind, target):
    return (XML + f'<Relationships xmlns="{REL}"><Relationship Id="rId1" '
            f'Type="{OFFICE}{kind}" Target="{target}"/></Relationships>')


def docx(z, units, title, message, label, author, language):
    z.writestr('[Content_Types].xml', XML + '''
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="xml" ContentType="application/xml"/>
<Override PartName="/docProps/core.xml" ContentType="application/vnd.openxmlformats-package.core-properties+xml"/>
<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
<Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/>
</Types>''')
    rels = relationship('officeDocument', 'word/document.xml').replace('</Relationships>',
        f'<Relationship Id="rId2" Type="{REL}/metadata/core-properties" Target="docProps/core.xml"/></Relationships>')
    z.writestr('_rels/.rels', rels)
    z.writestr('docProps/core.xml', XML + '<cp:coreProperties '
        'xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" '
        'xmlns:dc="http://purl.org/dc/elements/1.1/">'
        f'<dc:title>{escape(title)}</dc:title><dc:creator>{escape(author)}</dc:creator>'
        f'<dc:language>{language}</dc:language></cp:coreProperties>')
    z.writestr('word/_rels/document.xml.rels', relationship('styles', 'styles.xml'))
    styles = [XML, f'<w:styles xmlns:w="{WORD}">']
    for name, size, color, level in (('Normal', 22, '202C28', -1), ('Title', 38, '194B3E', -1),
                                      ('Heading1', 30, '194B3E', 0), ('Heading2', 25, '7A4C22', 1)):
        base = ' w:default="1"' if name == 'Normal' else ''
        styles.append(f'<w:style w:type="paragraph" w:styleId="{name}"{base}><w:name w:val="{name}"/>')
        styles.append('<w:pPr>')
        if level >= 0:
            styles.append('<w:keepNext/>')
        styles.append('<w:spacing w:after="145" w:line="315" w:lineRule="auto"/>')
        if level >= 0:
            styles.append(f'<w:outlineLvl w:val="{level}"/>')
        styles.append('</w:pPr><w:rPr>')
        if name != 'Normal':
            styles.append('<w:b/>')
        styles.append(f'<w:color w:val="{color}"/><w:sz w:val="{size}"/>')
        styles.append('</w:rPr></w:style>')
    z.writestr('word/styles.xml', ''.join(styles) + '</w:styles>')
    with z.open('word/document.xml', 'w') as part:
        def emit(value, style, new_page=False):
            br = '<w:pageBreakBefore/>' if new_page else ''
            part.write((f'<w:p><w:pPr><w:pStyle w:val="{style}"/>{br}</w:pPr><w:r>'
                        f'<w:t xml:space="preserve">{escape(value)}</w:t></w:r></w:p>').encode())
        part.write((XML + f'<w:document xmlns:w="{WORD}"><w:body>').encode())
        emit(title, 'Title')
        if author:
            emit(author,'Normal')
        emit(message, 'Normal')
        for pos, (n, body) in enumerate(paragraphs(units)):
            emit(label(n), 'Heading1', pos > 0)
            for value, heading in body:
                emit(value, 'Heading2' if heading else 'Normal')
        part.write(b'<w:sectPr><w:pgSz w:w="11906" w:h="16838"/></w:sectPr></w:body></w:document>')


def epub(z, units, title, message, label, language, author):
    z.writestr('mimetype', 'application/epub+zip', compress_type=ZIP_STORED)
    z.writestr('META-INF/container.xml', XML + '''
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
<rootfiles><rootfile full-path="EPUB/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>''')
    z.writestr('EPUB/book.css', 'body{margin:5%;line-height:1.65} h1,h2{color:#1c5044;line-height:1.3}'
               ' h1{font-size:1.5em} h2{font-size:1.15em} p{margin:.6em 0} nav a{color:#24594b}')
    items = ['<item id="toc" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>',
             '<item id="css" href="book.css" media-type="text/css"/>']
    spine = ['<itemref idref="toc"/>']
    links = []

    def page(caption, content):
        caption = escape(caption)
        return (XML + '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" '
                f'xml:lang="{language}"><head><title>{caption}</title><link rel="stylesheet" href="book.css" '
                f'type="text/css"/></head><body><h1>{caption}</h1>{content}</body></html>')

    for n, body in paragraphs(units):
        key = f'section{n}'
        name = key + '.xhtml'
        items.append(f'<item id="{key}" href="{name}" media-type="application/xhtml+xml"/>')
        spine.append(f'<itemref idref="{key}"/>')
        links.append(f'<li><a href="{name}">{escape(label(n))}</a></li>')
        contents = ''.join((f'<h2>{escape(v)}</h2>' if h else f'<p>{escape(v)}</p>') for v, h in body)
        z.writestr('EPUB/' + name, page(label(n), contents))
    creator = f'<dc:creator>{escape(author)}</dc:creator>' if author else ''
    credit = f'<p>{escape(author)}</p>' if author else ''
    z.writestr('EPUB/nav.xhtml', page(title, credit+f'<p>{escape(message)}</p><nav epub:type="toc"><ol>'
                                      + ''.join(links) + '</ol></nav>'))
    modified = datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
    z.writestr('EPUB/content.opf', XML + f'''
<package xmlns="http://www.idpf.org/2007/opf" unique-identifier="uid" version="3.0">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:identifier id="uid">urn:uuid:{uuid4()}</dc:identifier>
<dc:title>{escape(title)}</dc:title>{creator}<dc:language>{language}</dc:language>
<meta property="dcterms:modified">{modified}</meta></metadata>
<manifest>{''.join(items)}</manifest><spine>{''.join(spine)}</spine></package>''')


def build_copy(session, kind, language, confirmed=None, edits=None, excluded=None):
    units = arranged(session,confirmed,excluded)
    zh = language != 'en'
    title = '筛选阅读副本' if zh else 'Filtered reading copy'
    message = ('仅收录通过筛选的正文。疑似隐藏内容、敏感信息、指令及无可用正文的页节已省略。'
               if zh else 'Only filtered text is included. Suspected hidden content, sensitive passages, '
               'instructions and units with no eligible text are omitted.')
    is_pdf = session.fmt == 'PDF'
    author,lang,captions = '','',{}
    if edits is not None:
        units,captions,custom,author,lang = edited(units,edits)
        title = custom or title
        is_pdf = False
        message = ('根据筛选正文整理的编辑副本，含人工修订。' if zh else
                   'An edited reading copy based on filtered text, with manual revisions.')

    def label(n):
        if captions.get(n):
            return captions[n]
        if zh:
            return f'第 {n} 页' if is_pdf else f'第 {n} 节'
        return f'Page {n}' if is_pdf else f'Section {n}'

    values = [title,author]
    for page, rows in units:
        if captions.get(page+1):
            values.append(captions[page+1])
        values.extend(row[1] for row in rows)
    verified_text(values)
    if any(captions.values()):
        # A consumer may strip all section labels when importing the copy.
        verified_text([r[1] for _,rows in units for r in rows])
    if kind == 'md':
        return markdown(units, title, message, label, author)
    if not lang:
        sample = ''.join(r[1] for _, rows in units[:10] for r in rows[:20])[:4000]
        lang = 'zh' if len(re.findall(r'[\u3400-\u9fff]', sample)) > len(sample)*.15 else 'en'
    result = BytesIO()
    with ZipFile(result, 'w', compression=ZIP_DEFLATED, compresslevel=5) as package:
        if kind == 'docx':
            docx(package, units, title, message, label, author, lang)
        elif kind == 'epub':
            epub(package, units, title, message, label, lang, author)
        else:
            raise ValueError('Unsupported reading copy')
    return result.getvalue()
