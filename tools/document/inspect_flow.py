"""Bounded, offline inspection of WordprocessingML, EPUB, HTML and text.

Read only named package parts in memory. There is no resource resolver for
external URLs, embedded code, remote styles, fonts, images or templates.
"""
from io import BytesIO
import math
import posixpath
import re
from urllib.parse import unquote, urlsplit
from zipfile import ZipFile

from lxml import etree

from inspector import MAX_UNITS, clean, color_reason, rgb_hex, prompt, sensitive

PART_LIMIT = 16 << 20
READ_LIMIT = 96 << 20
XML_LIMIT = 300000
OLE = b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1'


def local(tag):
    return tag.rsplit('}', 1)[-1] if isinstance(tag, str) else ''


def attr(node, name, fallback=''):
    if node is not None:
        for k, value in node.attrib.items():
            if local(k) == name:
                return value
    return fallback


def child(node, name):
    if node is not None:
        return next((item for item in node if local(item.tag) == name), None)


def tagged(node, name):
    return (item for item in node.iter() if local(item.tag) == name)


def xml(data):
    tree = etree.fromstring(data, etree.XMLParser(load_dtd=False, resolve_entities=False,
                                                  no_network=True, huge_tree=False))
    if tree is None or any(isinstance(x, etree._Entity) for x in tree.iter()):
        raise ValueError('Unresolved entities')
    if sum(1 for _ in tree.iter()) > XML_LIMIT:
        raise ValueError('Node limit')
    return tree


def package_path(base, uri):
    url = urlsplit(uri)
    if url.scheme or url.netloc:
        return ''
    path = unquote(url.path)
    if not path or path.startswith('/') or '\\' in path or '\0' in path:
        return ''
    path = posixpath.normpath(posixpath.join(posixpath.dirname(base), path))
    return '' if path == '..' or path.startswith('../') else path


class Package:
    def __init__(self, z):
        self.archive = z
        members = z.infolist()
        if len(members) > 30000:
            raise ValueError('Too many members')
        self.parts = {}
        self.total = 0
        for item in members:
            name = item.filename
            if item.is_dir():
                continue
            if (name in self.parts or name.startswith('/') or '\\' in name
                    or posixpath.normpath(name) != name or name.startswith('../')):
                raise ValueError('Ambiguous member name')
            self.parts[name] = item

    def read(self, name, limit=PART_LIMIT):
        info = self.parts[name]
        if (info.file_size > limit or self.total + info.file_size > READ_LIMIT
                or info.file_size > max(2 << 20, 500*info.compress_size) or info.flag_bits & 1):
            raise ValueError('Restricted or oversized member')
        with self.archive.open(info) as part:
            data = part.read(limit+1)
        if len(data) != info.file_size:
            raise ValueError('Member size')
        self.total += len(data)
        return data

    def tree(self, name):
        return xml(self.read(name))


def word_container(s, stream, password):
    from msoffcrypto.format.ooxml import OOXMLFile
    s.fmt = 'DOCX'
    try:
        word = OOXMLFile(stream)
    except Exception:
        s.security['access'] = 'unsupported'
        return None
    info = word.info
    if word.type == 'agile':
        if not 0 < info['spinValue'] <= 2_000_000 or info['passwordKeyBits'] not in (128, 192, 256):
            s.security['access'] = 'unsupported'
            return None
        cipher = 'Agile · AES-' + str(info['passwordKeyBits'])
    elif word.type == 'standard':
        cipher = 'Standard · ' + {0x660e: 'AES-128', 0x660f: 'AES-192', 0x6610: 'AES-256'}.get(
            info['header']['algId'], 'OOXML')
    else:
        s.security['access'] = 'unsupported'
        return None
    s.security.update(access='passwordRequired', encryption='password', algorithm=cipher)
    if not password:
        return None
    result = BytesIO()
    try:
        word.load_key(password=password)
        word.decrypt(result)
    except Exception:
        s.security['access'] = 'badPassword'
        return None
    result.seek(0)
    s.security['access'] = 'password'
    return result


def word_color(value):
    if re.fullmatch(r'[A-Fa-f0-9]{6}', value):
        return tuple(int(value[i:i+2], 16)/255 for i in (0, 2, 4))
    return None


def on(value):
    return value.lower() not in ('0', 'false', 'off', 'no', 'none')


def run_properties(node):
    result = {}
    if node is not None:
        for item in node:
            tag = local(item.tag)
            val = attr(item, 'val')
            if tag in ('vanish', 'webHidden', 'specVanish'):
                result[tag] = on(val)
            elif tag == 'color' and val:
                result['color'] = word_color(val)
            elif tag == 'sz' and val.isdecimal() and len(val) <= 5:
                result['size'] = int(val)/2
            elif tag == 'shd':
                result['background'] = word_color(attr(item, 'fill'))
            elif tag == 'highlight' and val in ('white', 'black', 'yellow', 'red', 'blue', 'green'):
                result['background'] = {'white': (1, 1, 1), 'black': (0, 0, 0), 'yellow': (1, 1, 0),
                                        'red': (1, 0, 0), 'blue': (0, 0, 1), 'green': (0, 1, 0)}[val]
            elif tag == 'rFonts':
                result['font'] = clean(attr(item, 'ascii') or attr(item, 'eastAsia'), 96)
    return result


def word_styles(pkg):
    styles, defaults, normal = {}, {}, ''
    if 'word/styles.xml' in pkg.parts:
        tree = pkg.tree('word/styles.xml')
        defaults = run_properties(child(child(child(tree, 'docDefaults'), 'rPrDefault'), 'rPr'))
        for item in tagged(tree, 'style'):
            name = attr(item, 'styleId')
            if name:
                styles[name] = attr(child(item, 'basedOn'), 'val'), run_properties(child(item, 'rPr'))
                if attr(item, 'type') == 'paragraph' and on(attr(item, 'default', '0')):
                    normal = name

    cache = {}
    def resolve(name):
        if name not in cache:
            chain, done = [], set()
            while name in styles and name not in done and len(chain) < 48:
                done.add(name)
                parent, values = styles[name]
                chain.append((name, values))
                name = parent
            inherited = {}
            for key, values in reversed(chain):
                inherited = {**inherited, **values}
                cache[key] = inherited
            return inherited
        return cache[name]
    return defaults, normal, resolve


def nonbody(s, value, origin, **props):
    if value and (prompt(value) or any(sensitive(value))):
        s.auxiliary(s.obj('annotation', **props), value, origin)


def word_signatures(s, pkg):
    # A package part named sig1.xml alone is no evidence that a signature
    # was populated. Also account for non-standard signature part names.
    signatures = {p for p in pkg.parts if re.fullmatch(r'_xmlsignatures/sig\d+\.xml', p, re.I)}
    if '[Content_Types].xml' in pkg.parts:
        for override in tagged(pkg.tree('[Content_Types].xml'), 'Override'):
            if attr(override, 'ContentType') == 'application/vnd.openxmlformats-package.digital-signature-xmlsignature+xml':
                signatures.add(unquote(attr(override, 'PartName')).lstrip('/'))
    if len(signatures) > 64:
        s.warn('signaturesPartial')
        return
    count = 0
    for path in sorted(signatures):
        if path not in pkg.parts:
            s.warn('signaturesPartial')
            continue
        try:
            root = xml(pkg.read(path, 2 << 20))
            if local(root.tag) != 'Signature' or child(root, 'SignedInfo') is None:
                s.warn('signaturesPartial')
                continue
            value = child(root, 'SignatureValue')
            if value is not None and (value.text or '').strip():
                count += 1
        except (etree.XMLSyntaxError, ValueError):
            s.warn('signaturesPartial')
    if count or 'signaturesPartial' not in s.warnings:
        s.security.update(signatures=count, signatureFields=len(signatures))


def word_relationships(s, pkg):
    """Record external relationships without resolving their target names."""
    actions = {'attachedtemplate': 'linkedTemplate', 'image': 'linkedImage',
               'hyperlink': 'uriActions', 'oleobject': 'linkedObject',
               'afchunk': 'linkedObject', 'package': 'linkedObject'}
    paths = [p for p in pkg.parts if p == '_rels/.rels' or
             (p.startswith('word/') and '/_rels/' in p and p.lower().endswith('.rels'))]
    if len(paths) > 512:
        s.warn('partsLimit')
    totals = {}
    for name in paths[:512]:
        try:
            relationships = xml(pkg.read(name, 2 << 20))
        except (ValueError, etree.XMLSyntaxError, KeyError):
            s.warn('inventoryPartial')
            continue
        for rel in tagged(relationships, 'Relationship'):
            if attr(rel, 'TargetMode').lower() != 'external':
                continue
            key = actions.get(attr(rel, 'Type').split('/')[-1].lower(), 'externalReferences')
            totals[key] = totals.get(key, 0) + 1
            value = attr(rel, 'Target')
            if prompt(value) or any(sensitive(value)):
                s.meta('Relationship', value)
    for code, count in totals.items():
        s.facts[code] = count
        s.find('object', code, -1, count=count)
    custom = [p for p in pkg.parts if re.fullmatch(r'customXml/item\d+\.xml', p, re.I)]
    if custom:
        s.facts['customData'] = len(custom)
        s.find('object', 'customData', -1, count=len(custom))
    if len(custom) > 32:
        s.warn('partsLimit')
    for name in custom[:32]:
        try:
            tree = xml(pkg.read(name, 2 << 20))
        except (ValueError, etree.XMLSyntaxError):
            s.warn('inventoryPartial')
            continue
        value = ' '.join(tree.itertext())
        if prompt(value) or any(sensitive(value)):
            s.meta('customXml', value)


def inspect_word(s, pkg):
    s.fmt = 'DOCX'
    s.security.update(copy=True)
    word_signatures(s, pkg)
    word_relationships(s, pkg)
    for part in ('docProps/core.xml', 'docProps/app.xml', 'docProps/custom.xml'):
        if part not in pkg.parts:
            continue
        for node in pkg.tree(part):
            name = attr(node, 'name') or local(node.tag)
            if name:
                s.meta(name, ' '.join(node.itertext()))
    if 'word/settings.xml' in pkg.parts:
        settings = pkg.tree('word/settings.xml')
        policy = child(settings, 'documentProtection')
        if policy is not None:
            limited = on(attr(policy, 'enforcement', '0'))
            s.security.update(edit=not limited, editPolicy=clean(attr(policy, 'edit'), 48))
        revision=child(settings, 'trackRevisions')
        s.facts['trackChanges'] = revision is not None and on(attr(revision, 'val'))
        if child(settings, 'writeProtection') is not None:
            s.facts['writeProtection'] = True
        if on(attr(child(settings, 'updateFields'), 'val', 'off')):
            s.find('object', 'updateFields', -1)
    if any(n.lower().endswith('/vbaproject.bin') for n in pkg.parts):
        s.find('object', 'macro', -1)
    attachments = [n for n in pkg.parts if n.lower().startswith('word/embeddings/') or
                   n.lower().endswith('/vbaproject.bin')]
    if attachments:
        s.facts['attachments'] = len(attachments)
        s.find('object', 'attachments', -1, count=len(attachments))
        for path in attachments:
            s.attachment(posixpath.basename(path),pkg.parts[path].file_size,origin='wordAttachment')
    defaults, normal, style = word_styles(pkg)
    # Headers, comments, footnotes and tracked deletions are separate review
    # surfaces. Section numbers do not imply Word's printer-dependent pages.
    parts = ['word/document.xml'] + sorted(n for n in pkg.parts if re.fullmatch(
        r'word/(?:header\d+|footer\d+|footnotes|endnotes|comments)\.xml', n))
    if len(parts) > 256:
        s.warn('partsLimit')
    s.viewable = True
    s.pages = min(256, len(parts))
    s.facts.update(paragraphs=0, comments=0)
    for part in parts[:256]:
        tree = pkg.tree(part)
        page_bg = word_color(attr(child(tree, 'background'), 'color')) or (1, 1, 1)
        s.begin(s.checked, part)
        start = 1
        s.facts['comments'] += sum(1 for _ in tagged(tree, 'comment'))
        for item in tagged(tree, 'docPr'):
            for name in ('descr', 'title'):
                nonbody(s, attr(item, name), 'altText', line=item.sourceline or 0)
        for item in tagged(tree, 'fldSimple'):
            nonbody(s, attr(item, 'instr'), 'fieldCode', line=item.sourceline or 0)
        for item in tree.iter():
            code = local(item.tag)
            if code in ('instrText', 'fldSimple') and re.search(
                    r'(?i)\b(?:DDEAUTO|DDE|INCLUDEPICTURE|INCLUDETEXT|LINK|DATABASE)\b',
                    attr(item, 'instr') if code == 'fldSimple' else item.text or ''):
                s.find('object', 'linkedField', s._page, line=item.sourceline or 0)
            if item.tag is etree.Comment:
                nonbody(s, item.text, 'reviewComment', line=item.sourceline or 0)
        for paragraph, p in enumerate(tagged(tree, 'p'), 1):
            s.facts['paragraphs'] += 1
            props = child(p, 'pPr')
            pstyle = attr(child(props, 'pStyle'), 'val') or normal
            inherited = {**defaults, **style(pstyle), **run_properties(child(props, 'rPr'))}
            cell = next((a for a in p.iterancestors() if local(a.tag) == 'tc'), None)
            shade = (word_color(attr(child(props, 'shd'), 'fill')) or
                     word_color(attr(child(child(cell, 'tcPr'), 'shd'), 'fill')) or page_bg)
            for r in tagged(p, 'r'):
                parent = next((a for a in r.iterancestors() if local(a.tag) == 'p'), None)
                if parent is not p:
                    continue
                direct = child(r, 'rPr')
                rstyle = attr(child(direct, 'rStyle'), 'val')
                attrs = {**inherited, **style(rstyle), **run_properties(direct)}
                fg = attrs.get('color') or (0, 0, 0)
                bg = attrs.get('background') or shade
                size = attrs.get('size', 11)
                reasons = [k for k in ('vanish', 'webHidden', 'specVanish') if attrs.get(k)]
                if any(local(a.tag) in ('del', 'moveFrom') for a in r.iterancestors()):
                    reasons.append('deletedRun')
                if any(local(a.tag) in ('Fallback', 'Choice') for a in r.iterancestors()):
                    reasons.append('alternateContent')
                if any(local(a.tag) in ('txbxContent', 'textbox') for a in r.iterancestors()):
                    # Floating text boxes are outside normal paragraph flow.
                    reasons.append('textBox')
                if any(local(a.tag) in ('sdt', 'customXml') and
                       child(child(a, 'sdtPr'), 'showingPlcHdr') is not None for a in r.iterancestors()):
                    reasons.append('placeholder')
                if size < 3:
                    reasons.append('tiny')
                color, ratio = color_reason(fg, bg)
                if color:
                    reasons.append(color)
                for element in r:
                    tag = local(element.tag)
                    if tag not in ('t', 'delText', 'instrText', 'delInstrText'):
                        continue
                    # Keep the Word paragraph ordinal stable even if a long
                    # part is divided into several navigable review units.
                    if (paragraph-start >= 180 or s.needs_section()) and s.has_content():
                        if s.pages >= MAX_UNITS:
                            s.warn('pagesLimit')
                            s.end()
                            return
                        s.pages += 1
                        s.end()
                        start = paragraph
                        s.begin(s.checked, f'{part} · ¶{start}')
                    extra = ['fieldCode'] if tag in ('instrText', 'delInstrText') else []
                    if part == 'word/comments.xml':
                        extra.append('reviewComment')
                    if tag == 'delText' and 'deletedRun' not in reasons:
                        extra.append('deletedRun')
                    s.text(element.text or '', reasons+extra, paragraph=paragraph, size=size,
                           font=attrs.get('font', ''), style=clean(rstyle or pstyle, 64),
                           color=rgb_hex(fg), background=rgb_hex(bg), contrast=ratio)
        s.end()


def stylesheet_rules(s, pkg, source, base, matcher, budget, imports):
    import tinycss2 as css
    import cssselect2 as selectors
    rules = css.parse_stylesheet(source, skip_comments=True, skip_whitespace=True)
    for rule in rules:
        if budget[0] > 5000:
            s.warn('cssLimit')
            return
        if rule.type == 'at-rule':
            prelude = css.serialize(rule.prelude).strip()
            if rule.lower_at_keyword == 'media' and rule.content and len(imports) < 10:
                if prelude in ('screen', 'all'):
                    stylesheet_rules(s, pkg, css.serialize(rule.content), base, matcher, budget, imports+[''])
                elif prelude != 'print':
                    s.warn('cssPartial')
            elif rule.lower_at_keyword == 'import' and pkg and len(imports) < 10:
                match = re.fullmatch(r'(?:url\(\s*)?["\x27]?([^"\x27\s)]+)["\x27]?\s*\)?(?:\s+(?:all|screen))?', prelude)
                path = package_path(base, match[1]) if match else ''
                if path in pkg.parts and path not in imports:
                    stylesheet_rules(s, pkg, pkg.read(path, 1 << 20).decode('utf-8-sig', 'replace'), path,
                                     matcher, budget, imports+[path])
                else:
                    s.warn('cssPartial')
            elif rule.lower_at_keyword in ('import', 'media', 'supports', 'layer', 'container', 'scope'):
                s.warn('cssPartial')
            continue
        if rule.type != 'qualified-rule':
            s.warn('cssPartial')
            continue
        values = declarations(rule.content)
        if not values:
            continue
        try:
            for selector in selectors.compile_selector_list(rule.prelude):
                budget[0] += 1
                if selector.pseudo_element in (None, 'before', 'after'):
                    matcher.add_selector(selector, values)
        except (selectors.SelectorError, ValueError, NotImplementedError, SyntaxError, RecursionError):
            s.warn('cssPartial')


def declarations(tokens):
    import tinycss2 as css
    out = []
    for decl in css.parse_declaration_list(tokens, skip_comments=True, skip_whitespace=True):
        if decl.type != 'declaration':
            continue
        name = decl.lower_name
        if name not in ('display', 'visibility', 'opacity', 'font-size', 'color', 'background', 'background-color',
                        'position', 'left', 'top', 'text-indent', 'clip', 'clip-path', 'transform', 'overflow',
                        'height', 'width', 'font-family', '-webkit-text-fill-color', 'content-visibility',
                        'filter', 'content', 'fill', 'fill-opacity', 'scale', 'max-height',
                        'max-width', 'overflow-x', 'overflow-y', 'font', 'right', 'bottom',
                        'translate', 'zoom', 'text-transform') and not name.startswith('--'):
            continue
        if name.startswith('--'):
            name = decl.name  # CSS variable names are case-sensitive.
        value = css.serialize(decl.value).strip()
        if len(value) > 2048:
            continue
        if name == 'font':
            shorthand = re.search(r'(?<![\w.])((?:\d+(?:\.\d*)?|\.\d+)(?:px|pt|em|rem|%)|0)(?=[/\s])', value, re.I)
            if shorthand:
                out.append(('font-size', shorthand[1], decl.important))
        else:
            out.append(('background-color' if name == 'background' else name, value, decl.important))
    return out


def length(value, em=16):
    m = re.fullmatch(r'([+-]?(?:\d+(?:\.\d*)?|\.\d+))(pt|px|rem|em|%|in|cm|mm)?', value.strip().lower())
    if not m:
        return None
    return max(-100000, min(100000, float(m[1]) * {'in': 96, 'cm': 96/2.54, 'mm': 96/25.4,
        'pt': 4/3, 'em': em, 'rem': 16, '%': em/100}.get(m[2], 1)))


def css_color(value):
    import tinycss2 as css
    from tinycss2.color4 import parse_color
    # Parse the colour component without ever loading a background image.
    for token in css.parse_component_value_list(value.strip(), skip_comments=True):
        if token.type not in ('ident', 'hash', 'function'):
            continue
        try:
            parsed = parse_color(token)
            if not parsed or isinstance(parsed, str):
                continue
            converted = parsed.to('srgb')
            color = (*converted.coordinates, converted.alpha)
            if all(c is not None and math.isfinite(c) for c in color):
                return tuple(max(0, min(1, c)) for c in color)
        except (ValueError, NotImplementedError, ArithmeticError, TypeError):
            continue
    return None


def alpha_value(value):
    try:
        number = float(value.rstrip('%')) / (100 if value.endswith('%') else 1)
        return min(1, max(0, number)) if math.isfinite(number) else 1
    except ValueError:
        return 1


def generated_text(value, node):
    import tinycss2 as css
    pieces = []
    for token in css.parse_component_value_list(value, skip_comments=True)[:128]:
        if token.type == 'string':
            pieces.append(token.value)
        elif token.type == 'function' and token.lower_name == 'attr':
            name = css.serialize(token.arguments).strip()
            if re.fullmatch(r'(?:data-[\w-]+|title|aria-label|alt|lang)', name):
                pieces.append(node.get(name, '')[:8192])
    return ''.join(pieces)


def cascade(s, element, matches, parent, pseudo=None):
    node = element.etree_element
    winners = {}
    def apply(values, priority):
        for name, value, important in values:
            rank = (important, *priority)
            if name not in winners or rank >= winners[name][0]:
                winners[name] = rank, value
    for spec, order, target, values in matches:
        if target == pseudo:
            apply(values, (0, *spec, order))
    if not pseudo:
        apply(declarations(node.get('style', '')), (1, 0, 0, 0, 0))
    variables = dict(parent.get('variables', {}))
    variables.update({name: value for name, (_, value) in winners.items() if name.startswith('--')})

    def get(name, default=''):
        value = winners.get(name, (0, default))[1]
        for _ in range(5):
            if 'var(' not in value:
                break
            value = re.sub(r'var\(\s*(--[\w-]+)\s*(?:,\s*([^()]*)\s*)?\)',
                           lambda m: variables.get(m[1], m[2] or ''), value)[:2048]
        return value.strip() if name == 'content' else value.lower().strip()

    blocked = list(parent.get('blocked', []))
    display = get('display')
    if display == 'none' or get('content-visibility') == 'hidden':
        blocked.append('displayNone')
    elif not pseudo and 'hidden' in node.attrib and not display:
        blocked.append('hiddenAttribute')
    visibility = get('visibility') or parent.get('visibility', 'visible')
    if visibility in ('inherit', 'unset'):
        visibility = parent.get('visibility', 'visible')
    svg = local(node.tag).lower() in ('svg','g','text','tspan','textpath','a') and (
        parent.get('svg') or local(node.tag).lower() == 'svg')
    opacity = alpha_value(get('opacity', node.get('opacity','1') if svg else '1'))
    for item in re.finditer(r'opacity\(\s*([+.\d]+%?)\s*\)', get('filter')):
        opacity *= alpha_value(item[1])
    opacity *= parent.get('opacity', 1)
    prev_size = parent.get('size', 16)
    size = length(get('font-size', node.get('font-size','') if svg else ''), prev_size)
    if size is None:
        size = prev_size
    if get('position') in ('absolute', 'fixed', 'relative') and any(
            (length(get(k), size) or 0) < -500 or (length(get(k), size) or 0) > 5000
            for k in ('left', 'top', 'right', 'bottom')):
        blocked.append('outside')
    if (abs(length(get('text-indent'), size) or 0) > 500 or
            re.search(r'translate(?:[xy]|3d)?\([^)]*(?:-\d{3,}|\d{4,})', get('transform')) or
            re.search(r'(?:-\d{3,}|\d{4,})', get('translate'))):
        blocked.append('outside')
    if (re.search(r'scale(?:[xy]|3d)?\(\s*(?:[-+.\d%]+\s*,\s*)?0(?:\.0*)?%?\s*[,)]', get('transform')) or
            re.search(r'(?:^|\s)0(?:\.0+)?%?(?:\s|$)', get('scale')) or
            length(get('zoom')) == 0 or
            any((get('overflow-'+axis) or get('overflow')) in ('hidden', 'clip') and
                any(length(get(k)) == 0 for k in (dimension, 'max-'+dimension))
                for axis, dimension in (('y','height'),('x','width')))
            or re.search(r'rect\([\s,0px]+\)', get('clip'))
            or re.search(r'(?:inset\(\s*(?:50|100)%|circle\(\s*0)', get('clip-path'))):
        blocked.append('cssClip')
    fill_color = get('fill', node.get('fill', '')) if svg else ''
    fill_alpha = alpha_value(get('fill-opacity',node.get('fill-opacity',''))) if svg and (
        get('fill-opacity') or 'fill-opacity' in node.attrib) else parent.get('fill_alpha',1)
    if fill_color == 'none':
        fill_color = 'transparent'
    fg = (css_color(get('-webkit-text-fill-color') or fill_color or get('color') or node.get('color', ''))
          or parent.get('fg', (0, 0, 0, 1)))
    base = parent.get('bg', (1, 1, 1))
    fill = css_color(get('background-color') or node.get('bgcolor', ''))
    bg = tuple(v*fill[3]+u*(1-fill[3]) for v, u in zip(fill, base)) if fill else base
    return dict(blocked=blocked, visibility=visibility, opacity=opacity, size=size, svg=svg,
                fill_alpha=fill_alpha, generated=generated_text(get('content'),node) if pseudo else '',
                fg=fg, bg=bg, font=clean(get('font-family') or parent.get('font', ''), 80), variables=variables)


def inspect_markup(s, pkg, path, data):
    import cssselect2 as selectors
    try:
        tree = xml(data)
    except (etree.XMLSyntaxError, ValueError):
        # Valid HTML permits unclosed void elements. A clean HTML parse is
        # sufficient for standalone HTML, not for a malformed EPUB chapter.
        enc = 'utf-8' if data[:3] == b'\xef\xbb\xbf' or pkg else None
        if not enc and not re.search(br'(?:charset|encoding)\s*=', data[:4096], re.I):
            try:
                data.decode('utf-8')
                enc = 'utf-8'
            except UnicodeError:
                s.warn('encoding')
        parser = etree.HTMLParser(no_network=True, huge_tree=False, encoding=enc)
        tree = etree.fromstring(data, parser)
        if tree is None or sum(1 for _ in tree.iter()) > XML_LIMIT:
            raise ValueError('HTML limit')
        # libxml's HTML4 vocabulary flags standard HTML5 and SVG tags as
        # unknown even when it preserved the complete element and its text.
        if pkg or any(entry.level_name in ('ERROR','FATAL') and entry.type_name!='HTML_UNKNOWN_TAG'
                      for entry in parser.error_log):
            s.warn('markupFallback')
    matcher = selectors.Matcher()
    budget = [0]
    for node in tree.iter():
        tag = local(node.tag).lower()
        if node.tag is etree.Comment:
            nonbody(s, node.text, 'reviewComment', line=node.sourceline or 0)
        elif tag:
            for attribute in ('alt', 'aria-label', 'title'):
                nonbody(s, node.get(attribute), 'altText', line=node.sourceline or 0)
        if tag in ('link','style') and node.get('media', '').strip().lower() == 'print':
            continue
        if tag in ('link','style') and node.get('media', '').strip().lower() not in ('', 'screen', 'all'):
            s.warn('cssPartial')
        if any(local(k).lower().startswith('on') and len(k)>3 for k in node.attrib):
            s.find('object', 'javascript', s._page, line=node.sourceline or 0)
        if tag in ('iframe', 'object', 'embed') or (tag == 'meta' and node.get('http-equiv','').lower() == 'refresh'):
            s.find('object', 'embeddedContent', s._page, line=node.sourceline or 0)
        if tag in ('a','area') and re.match(r'(?i)^\s*javascript\s*:', node.get('href', '')):
            s.find('object', 'javascript', s._page, line=node.sourceline or 0)
        if tag == 'style':
            stylesheet_rules(s, pkg, node.text or '', path, matcher, budget, [])
        elif tag == 'link' and 'stylesheet' in node.get('rel', '').lower().split():
            part = package_path(path, node.get('href', ''))
            if pkg and part in pkg.parts:
                stylesheet_rules(s, pkg, pkg.read(part, 1 << 20).decode('utf-8-sig', 'replace'),
                                 part, matcher, budget, [part])
            else:
                s.warn('cssPartial')
        elif tag == 'script':
            s.find('object', 'javascript', s._page)
        elif tag == 'input' and node.get('type', '').lower() == 'hidden':
            row = s.obj('field', line=node.sourceline or 0, subtype='hidden')
            s.find('object', 'hiddenField', s._page, row)
            s.auxiliary(row, node.get('value'), 'fieldValue', reveal=False)
        elif tag == 'title':
            if not pkg:
                s.meta('title', node.text)
            else:
                nonbody(s, node.text, 'title', line=node.sourceline or 0)
        elif tag == 'meta' and (node.get('name') or node.get('property')):
            if not pkg:
                s.meta(node.get('name') or node.get('property'), node.get('content'))
            else:
                nonbody(s, node.get('content'), 'metadata', line=node.sourceline or 0)

    def emit(text, state, node, pseudo=''):
        if not text or not text.strip():
            return
        reasons = list(state['blocked'])
        alpha = state['opacity'] * state['fg'][3] * state['fill_alpha']
        if pseudo:
            reasons.append('generatedText')
        if state['visibility'] in ('hidden', 'collapse'):
            reasons.append('visibility')
        if state['size'] < 4:
            reasons.append('tiny')
        fg, bg = state['fg'][:3], state['bg']
        color, ratio = color_reason(fg, bg, alpha)
        if color:
            reasons.append(color)
        ident = '#' + node.get('id') if node.get('id') else ''
        classes = ''.join('.'+c for c in node.get('class', '').split()[:4])
        s.text(text, reasons, style=clean(local(node.tag)+ident+classes+('::'+pseudo if pseudo else ''), 100),
               paragraph=state.get('paragraph',0),heading=state.get('heading',False),
               line=node.sourceline or 0, size=round(state['size']*.75, 2), font=state['font'],
               opacity=round(alpha, 3), color=rgb_hex(fg), background=rgb_hex(bg), contrast=ratio)

    block = 0
    def visit(element, parent, depth):
        nonlocal block
        node = element.etree_element
        tag = local(node.tag).lower()
        if tag in ('script', 'style', 'head', 'title', 'link', 'meta'):
            return
        if depth > 160:
            s.warn('partsLimit')
            return
        matches = matcher.match(element)
        state = cascade(s, element, matches, parent)
        if tag in ('p','div','article','li','td','th','blockquote','section','pre','figcaption',
                   'header','footer','dt','dd','address','h1','h2','h3','h4','h5','h6'):
            block += 1
            state['paragraph'] = block
            state['heading'] = bool(re.fullmatch(r'h[1-6]',tag))
        else:
            state['paragraph'] = parent.get('paragraph',0)
            state['heading'] = parent.get('heading',False)
        if tag in ('template','noscript','defs','symbol','desc','metadata'):
            state['blocked'].append('displayNone')
        if tag in ('iframe','object','canvas'):
            state['blocked'].append('alternateContent')
        if tag == 'dialog' and 'open' not in node.attrib or 'popover' in node.attrib:
            state['blocked'].append('closedDisclosure')
        def generated(at):
            if any(target==at for _, _, target, _ in matches):
                style = cascade(s, element, matches, state, at)
                emit(style['generated'], style, node, at)
        generated('before')
        folded = tag == 'details' and 'open' not in node.attrib
        body = dict(state, blocked=[*state['blocked'], 'closedDisclosure']) if folded else state
        emit(node.text, body, node)
        wrapped = iter(element.iter_children())
        summary_seen = False
        for item in node:
            # cssselect2 deliberately excludes comments. Their following text
            # still belongs to the parent, including in mixed inline content.
            if isinstance(item.tag, str):
                summary = folded and not summary_seen and local(item.tag).lower() == 'summary'
                summary_seen |= summary
                visit(next(wrapped), state if summary else body, depth+1)
                if local(item.tag).lower() in ('br','hr'):
                    block += 1
                    body['paragraph'] = block
            emit(item.tail, body, node)
        generated('after')
    visit(selectors.ElementWrapper.from_html_root(tree), {}, 0)


def inspect_epub(s, pkg):
    s.fmt = 'EPUB'
    if 'META-INF/encryption.xml' in pkg.parts:
        encryption = pkg.tree('META-INF/encryption.xml')
        methods = [attr(item, 'Algorithm') for item in tagged(encryption, 'EncryptionMethod')]
        if not methods or any(method not in ('http://www.idpf.org/2008/embedding',
                                            'http://ns.adobe.com/pdf/enc#RC') for method in methods):
            s.security.update(access='unsupported', encryption='drm')
            return
        s.facts['obfuscatedFonts'] = len(methods)
    if 'META-INF/rights.xml' in pkg.parts or 'META-INF/license.lcpl' in pkg.parts:
        s.security.update(access='unsupported', encryption='drm')
        return
    container = pkg.tree('META-INF/container.xml')
    package = next((attr(n, 'full-path') for n in tagged(container, 'rootfile') if attr(n, 'full-path')), '')
    opf = pkg.tree(package)
    meta = child(opf, 'metadata')
    if meta is not None:
        for node in meta:
            if local(node.tag) in ('title', 'creator', 'description', 'publisher', 'language', 'date',
                                   'identifier', 'contributor', 'subject', 'rights', 'source'):
                s.meta(local(node.tag), ' '.join(node.itertext()))
            elif local(node.tag) == 'meta':
                name = attr(node, 'property') or attr(node, 'name') or 'meta'
                value = attr(node, 'content') or ' '.join(node.itertext())
                if name in ('dcterms:modified', 'rendition:layout', 'rendition:orientation',
                            'rendition:spread', 'cover', 'generator') or prompt(value) or any(sensitive(value)):
                    s.meta(name, value)
    manifest = {attr(n, 'id'): package_path(package, attr(n, 'href')) for n in tagged(opf, 'item')
                if attr(n, 'media-type') in ('application/xhtml+xml', 'text/html', 'image/svg+xml')}
    refs = list(tagged(opf, 'itemref'))
    spine = [manifest.get(attr(n, 'idref')) for n in refs]
    linear = {manifest.get(attr(n, 'idref')) for n in refs if attr(n, 'linear', 'yes').lower() != 'no'}
    if not all(spine) or not refs:
        s.warn('partsLimit')
    parts = list(dict.fromkeys(path for path in [*spine, *manifest.values()] if path))
    known = set(parts)
    unlisted = {p for p in pkg.parts if p not in known and p.lower().endswith(('.html','.xhtml','.htm','.svg'))}
    if unlisted:
        s.facts['unlistedMarkup'] = len(unlisted)
        parts.extend(sorted(unlisted))
    extras = [p for p in pkg.parts if p.lower().endswith(('.js','.jse','.vbs','.ps1','.exe','.bat','.dll',
              '.cmd','.jar','.zip','.pdf','.docx','.docm','.xlsm','.pptm','.epub'))]
    if extras:
        s.facts['attachments'] = len(extras)
        s.find('object','attachments',-1,count=len(extras))
        for path in extras:
            s.attachment(posixpath.basename(path),pkg.parts[path].file_size,origin='epubResource')
    if not parts:
        raise ValueError('Missing text documents')
    s.security.update(copy=True)
    if 'META-INF/signatures.xml' in pkg.parts:
        signatures = list(tagged(pkg.tree('META-INF/signatures.xml'), 'Signature'))
        s.security['signatureFields'] = len(signatures)
        s.security['signatures'] = sum(bool((v.text or '').strip()) for sig in signatures
                                        if (v := child(sig, 'SignatureValue')) is not None and child(sig, 'SignedInfo') is not None)
    s.pages = len(parts)
    s.facts['spine'] = len(spine)
    s.facts['nonLinear'] = sum(name not in linear for name in parts)
    s.viewable = True
    if len(parts) > MAX_UNITS:
        s.warn('pagesLimit')
    for i, name in enumerate(parts[:MAX_UNITS]):
        s.review_reason = 'unlistedMarkup' if name in unlisted else '' if name in linear else 'nonLinear'
        s.begin(i, name)
        if name not in pkg.parts:
            s.warn('partsLimit')
        else:
            inspect_markup(s, pkg, name, pkg.read(name))
        s.end()
    s.review_reason = ''


def inspect_flow(s, stream, magic, password):
    if magic.startswith(OLE):
        stream = word_container(s, stream, password)
        if stream is None:
            return
    elif s.fmt in ('AZW', 'AZW3', 'MOBI', 'KFX', 'CBR', 'CB7', 'DOC'):
        s.security['access'] = 'unsupported'
        return
    else:
        s.security['encryption'] = 'none'
    if magic.startswith((b'PK', OLE)):
        with ZipFile(stream) as z:
            pkg = Package(z)
            s.facts['entries'] = len(pkg.parts)
            if any(info.flag_bits & 1 for info in pkg.parts.values()):
                s.security.update(access='archiveLocked', encryption='password', algorithm='ZIP')
                return
            if 'word/document.xml' in pkg.parts:
                inspect_word(s, pkg)
            elif 'META-INF/container.xml' in pkg.parts:
                inspect_epub(s, pkg)
            elif s.fmt == 'CBZ':
                s.facts['images'] = sum(bool(re.search(r'\.(?:jpe?g|png|webp|gif|bmp|avif)$', name, re.I))
                                        for name in pkg.parts)
                s.warn('inventoryOnly')
            else:
                s.security['access'] = 'unsupported'
        return
    if s.fmt not in ('HTML', 'HTM', 'XHTML', 'TXT', 'MD', 'MARKDOWN'):
        s.security.update(access='unsupported', encryption='unknown')
        return
    data = stream.read(PART_LIMIT+1)
    if len(data) > PART_LIMIT:
        raise ValueError('Text limit')
    s.security['copy'] = True
    s.viewable = True
    if s.fmt in ('HTML', 'HTM', 'XHTML'):
        s.fmt = 'HTML'
        s.pages = 1
        s.begin(0)
        inspect_markup(s, None, '', data)
        s.end()
    else:
        try:
            text = data.decode('utf-16' if data.startswith((b'\xff\xfe', b'\xfe\xff')) else 'utf-8-sig')
        except UnicodeError:
            text = data.decode('gb18030', 'replace')
            s.warn('encoding')
        lines = text.splitlines()
        s.pages = max(1, (len(lines)+199)//200)
        if s.pages > MAX_UNITS:
            s.warn('pagesLimit')
        for i in range(min(s.pages, MAX_UNITS)):
            s.begin(i)
            for n, value in enumerate(lines[i*200:(i+1)*200], i*200+1):
                s.text(value, line=n)
            s.end()
