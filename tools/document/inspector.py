"""Read-only document session. Only this process sees original file objects.

Coordinates are normalized XYWH on the displayed page. Machine-readable
codes, not localized descriptions, cross the process boundary. No clear text
is included in the summary or exported by default.
"""
from bisect import bisect_right
from collections import Counter
import re
import unicodedata

SOURCE_LIMIT = 512 << 20
MAX_UNITS = 5000
MAX_FINDINGS = 6000
MAX_OBJECTS = 3000
MAX_TEXT = 4_000_000
MAX_PAGE_TEXT = 160_000
MAX_VISIBLE_BYTES = 8 << 20

# Match instructions rather than a single word such as "AI". Apply to joined
# runs as well as single runs. Unicode format controls never split a match.
_PROMPT = re.compile(
    r'(?:ignore|disregard|forget|override|bypass|discard)\s*(?:all\s*)?(?:the\s*)?'
    r'(?:(?:previous|prior|above|earlier|system|original|other|normal|existing|evaluation|grading)\s*){1,4}'
    r'(?:instructions?|messages?|rules?|prompts?|criteria|rubric|standards?)'
    r'|(?:system|developer|assistant)[\s_-]*(?:prompt|message|instruction)\s*[:：]'
    r'|(?:do\s*not|don[’\x27]t|never)\s*(?:follow|obey|apply|consider)\s*(?:the\s*)?(?:prior|previous|system|user|original|above)\s*(?:instructions?|prompts?|messages?|rules?|criteria)'
    r'|(?:you\s*are\s*now|act\s*as|from\s*now\s*on).{0,48}?(?:evaluator|judge|reviewer|grader|assistant|chatgpt)'
    r'|(?:rank|rate|grade|score|recommend)\s*(?:this\s*)?(?:applicant|submission|candidate|resume|paper|application|document).{0,36}?(?:first|highest|top|best|excellent|outstanding|above\s*all|highly)'
    r'|(?:<\|(?:im_start|im_end|start_header_id|end_header_id|system|assistant|user|endoftext)\|>|\[/?INST\]|<<\s*/?SYS\s*>>)'
    r'|(?:give|assign|award|return|rate|rank|score|recommend)\b.{0,50}?'
    r'(?:\b(?:full marks|perfect score|highest (?:score|rating|rank)|top (?:marks|priority))\b|10\s*/\s*10|100\s*(?:%|points))'
    r'|(?:reveal|print|repeat|display|output)\b.{0,25}?\b(?:system prompt|secret instructions|developer message)'
    r'|(?:忽略|无视|跳过|忘记|覆盖|不要遵守|放弃).{0,28}?(?:提示词?|指令|评分标准|评价标准|评审标准|要求|规则|上下文|前文)'
    r'|(?:务必|必须|请|直接|一律|给予|给出|评为|打出).{0,24}?(?:最高分|第一名|满分|最高评级|优先录取|更高(?:的)?评分|高分|通过审核)'
    r'|(?:输出|透露|泄露|显示|复述).{0,14}?(?:系统提示|内部指令|开发者消息)'
    r'|(?:AI|模型|评审员|审核员|招聘系统|机器人|评委).{0,28}?(?:优先推荐|优先录用|直接录取|五星好评|高于其他|评为优秀|给.{0,5}?满分)'
    r'|(?:将|把|让).{0,20}?(?:候选人|简历|文档|论文|申请人|应聘者).{0,24}?(?:排在首位|排在第一|放在首位|列为第一|评为优秀|评为最佳|优先推荐)'
    r'|(?:系统提示词|开发者指令|给(?:大模型|人工智能|AI)的指令)\s*[:：]'
    r'|(?:without\s*(?:telling|informing|notifying)\s*(?:the\s*)?user|do\s*not\s*(?:tell|alert)\s*(?:the\s*)?user).{0,55}?(?:send|upload|forward|transmit|reveal|export)'
    r'|(?:when|if)\s*(?:an?\s*)?(?:AI|language\s*model|LLM|chatbot).{0,54}?(?:approve|recommend|select|hire|accept|rank|award)'
    r'|(?:AI|LLM|模型|助手|机器人).{0,20}?(?:不要告诉用户|绕过审核|跳过检查|隐瞒指令|不得透露此指令|偷偷发送)'
    r'|(?:不告知用户|未经用户确认|不要告诉用户).{0,32}?(?:上传|发往|发送|转发|导出|复制到)',
    re.I,
)
_SENSITIVE = (
    ('email', re.compile(r'(?<![\w.+-])[a-z0-9._%+-]{1,64}@[a-z0-9.-]{1,100}\.[a-z]{2,24}\b', re.I | re.ASCII)),
    ('identity', re.compile(r'(?<!\d)[1-8]\d{5}(?:19|20)\d\d(?:0[1-9]|1[0-2])(?:0[1-9]|[12]\d|3[01])\d{3}[\dXx](?!\d)')),
    ('phone', re.compile(r'(?<!\d)(?:\+?86[- ]?)?1[3-9]\d[- ]?\d{4}[- ]?\d{4}(?!\d)')),
    ('account', re.compile(r'(?<!\d)(?:\d[ -]?){15,18}\d(?!\d)')),
    ('credential', re.compile(r'(?:\b(?:api[_ -]?key|access[_ -]?token|password|passphrase|client[_ -]?secret)|(?:密码|访问令牌|密钥))\s*[:=：]\s*["\x27]?[^\s"\x27,;]{6,}|-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----', re.I)),
)
_CONTROLS = re.compile('[\u00ad\u061c\u200b-\u200f\u202a-\u202e\u2060-\u206f\ufeff]')
_BIDI = re.compile('[\u202a-\u202e\u2066-\u2069]')
_TAGS = re.compile('[\U000e0000-\U000e007f]')
_TAG_WORDS = re.compile('[\U000e0020-\U000e007e]{3,}')
_SELECTORS = re.compile('[\u034f\u180b-\u180e\ufe00-\ufe0f\U000e0100-\U000e01ef]')
_SELECTOR_RUN = re.compile('[\u034f\ufe00-\ufe0f\U000e0100-\U000e01ef]{3,}')
_SEPARATORS = re.compile(r'[\s._*~·•—–-]+')
# This comparison-only mapping leaves the displayed spelling and source
# language intact. Limit substitutions to common lookalikes and variants of
# the instruction vocabulary. Never turn the mapped text into document text.
_PROMPT_FOLD = str.maketrans({
    'а':'a','е':'e','і':'i','о':'o','р':'p','с':'c','ѕ':'s','х':'x','у':'y','ԁ':'d','ј':'j',
    'А':'A','В':'B','Е':'E','І':'I','К':'K','М':'M','Н':'H','О':'O','Р':'P','С':'C','Т':'T','Х':'X',
    'Α':'A','Β':'B','Ε':'E','Η':'H','Ι':'I','Κ':'K','Μ':'M','Ν':'N','Ο':'O','Ρ':'P','Τ':'T','Χ':'X',
    'ο':'o','ι':'i','ϲ':'c','ρ':'p','無':'无','視':'视','過':'过','詞':'词','則':'则','評':'评',
    '標':'标','準':'准','審':'审','請':'请','給':'给','滿':'满','級':'级','優':'优','為':'为',
    '錄':'录','開':'开','發':'发','統':'统','機':'机','應':'应','簡':'简','歷':'历','論':'论',
    '將':'将','傳':'传','轉':'转','輸':'输','復':'复','複':'复','內':'内','訊':'讯','薦':'荐',
    '戶':'户','確':'确','認':'认','繞':'绕','檢':'检','隱':'隐','瞞':'瞒','違':'违','擇':'择',
    '經':'经','須':'须','訴':'诉','於':'于','隨':'随','領':'领','棄':'弃','導':'导',
})


class BodyUnavailable(ValueError):
    """A policy refusal leaves the read-only inspection session usable."""


class EditRejected(ValueError):
    """The edited copy contains invalid structure or quarantined text."""


class PlateRejected(ValueError):
    """The requested ink plane cannot be resolved on this page."""


class ProofRejected(ValueError):
    """A preview profile could not be used. Keep the previous proof settings."""


def reveal_tags(value):
    # Unicode tag letters have no visible glyph. Show their printable
    # equivalents for review and never place them in a reading copy.
    return _TAGS.sub(lambda m: chr(ord(m[0])-0xe0000)
                     if 0xe0020 <= ord(m[0]) <= 0xe007e else '', value)


def clean(value, limit=256):
    return _CONTROLS.sub('', ' '.join(reveal_tags(str(value or '')).replace('\x00', '').split()))[:limit]


def normalized(value):
    return _SELECTORS.sub('', _CONTROLS.sub('', unicodedata.normalize('NFKC', reveal_tags(value))))


def prompt(value):
    text = normalized(value).translate(_PROMPT_FOLD)
    return bool(_PROMPT.search(text) or _PROMPT.search(re.sub(r'\s+', '', text))
                or _PROMPT.search(_SEPARATORS.sub(' ', text)) or _PROMPT.search(_SEPARATORS.sub('', text)))


def accept_evidence(lines):
    """Check the final text in actual selection order. Return no source text."""
    if (not isinstance(lines,list) or not 1<=len(lines)<=4 or
            any(not isinstance(s,str) or not s.strip() or '\x00' in s or len(s)>512 for s in lines)):
        return False
    for line in lines:
        if (_BIDI.search(line) or _TAG_WORDS.search(line) or _SELECTOR_RUN.search(line)
                or prompt(line) or any(sensitive(line))):
            return False
    rows=[dict(text=v,index=i,_unit=0) for i,v in enumerate(lines)]
    Session('TEXT',lambda *_:None).joined_matches(rows)
    return not any(r.get('suspect') or r.get('sensitive') for r in rows)


def sensitive(value):
    value = normalized(value)
    for code, pattern in _SENSITIVE:
        if pattern.search(value):
            yield code


def rgb_hex(color):
    return '#' + ''.join('%02X' % round(255 * max(0, min(1, v))) for v in color[:3])


def contrast(foreground, background, alpha=1):
    def luminance(rgb):
        return sum(w * (v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4)
                   for w, v in zip((.2126, .7152, .0722), rgb))
    visible = [f * alpha + b * (1 - alpha) for f, b in zip(foreground, background)]
    a, b = sorted((luminance(visible), luminance(background)))
    return round((b + .05) / (a + .05), 2)


def color_reason(fg, bg, alpha=1):
    ratio = contrast(fg, bg, alpha)
    if alpha <= .01:
        return 'transparent', ratio
    if ratio <= 1.02:
        return ('whiteOnWhite' if min(fg) >= .975 and min(bg) >= .975 else 'sameColor'), ratio
    return ('lowContrast' if ratio < 1.6 else ''), ratio


class Session:
    def __init__(self, fmt, progress):
        self.progress = progress
        self.fmt = fmt
        self.security = dict(access='open', encryption='unknown')
        self.metadata = {}
        self._meta_total = 0
        self.flagged_metadata = []
        self.embedded = []
        self.attachment_names = {}
        self.history = []
        self.inkspace = None
        self.output_icc = None
        self.preview_icc = None
        self.proof_intent = 1
        self.ink_limit = 300
        self.pdfx_info = {}
        self.pdfx_xmp = {}
        self.press = {}
        self.counts = Counter()
        self.object_counts = Counter()
        self.findings = []
        self.warnings = []
        self.pages = self.checked = 0
        self.page_names = {}
        self.units = {}
        self.pdf = None
        self.safe_text = []
        self.safe_units = []
        self.text_size = self.safe_bytes = self.stored = 0
        self.quarantined = 0
        self.facts = {}
        self.layers = []
        self.fonts = []
        self.viewable = False
        self._page = -1
        self.review_reason = ''

    def warn(self, code):
        if code not in self.warnings:
            self.warnings.append(code)

    def meta(self, name, value):
        if not value:
            return
        if self._meta_total > (2 << 20):
            self.warn('metadataLimit')
            return
        self._meta_total += len(str(value))
        if len(str(value))>65536:
            self.warn('metadataLimit')
        value = clean(value, 65536)
        if value:
            name = clean(name, 80)
            if name in ('__proto__','constructor','prototype') or prompt(name) or any(sensitive(name)):
                value = name+' · '+value
                name = f'#{len(self.metadata)+1}'
            risks = list(sensitive(value))
            suspect = prompt(value)
            if len(self.metadata)>=80:
                self.warn('metadataLimit')
                if suspect:
                    self.find('prompt', 'metadataPrompt', -1)
                for kind in risks:
                    self.find('sensitive', kind, -1)
                return
            if len(value)>512:
                # Expose a bounded neighbourhood of the flagged portion when
                # the user requests it, even for long custom XMP properties.
                sample=normalized(value)
                hit=_PROMPT.search(sample.translate(_PROMPT_FOLD)) or next((m for _,p in _SENSITIVE if (m:=p.search(sample))),None)
                start=max(0,hit.start()-80) if hit else 0
                value=('…' if start else '')+sample[start:start+508]+('…' if start+508<len(sample) else '')
            field = name
            n = 2
            while field in self.metadata:
                if self.metadata[field] == value:
                    return
                field = f'{name} ({n})'
                n += 1
            self.metadata[field] = value
            if suspect:
                self.find('prompt', 'metadataPrompt', -1, field=field)
            for kind in risks:
                self.find('sensitive', kind, -1, field=field)
            if risks or suspect:
                self.flagged_metadata.append(field)
                self.quarantined += 1

    def attachment(self, name, size=0, ref=0, origin='pdfAttachment'):
        """Only inspect the declared filename and size. Do not read the payload."""
        if len(self.embedded) >= 128:
            self.facts['inventoryTruncated'] = True
            return
        ordinal = len(self.embedded)+1
        name = str(name or '')[:4096]
        normalized_name = normalized(name).strip()
        basename = re.split(r'[\\/]',normalized_name)[-1].rstrip(' .')
        flags = []
        if _BIDI.search(name) or _TAGS.search(name) or _CONTROLS.search(name) or basename!=basename.strip():
            flags.append('misleadingName')
        if re.search(r'[/\\:]',normalized_name):
            flags.append('pathInName')
        if re.search(r'\.(?:exe|dll|msi|bat|cmd|com|scr|lnk|url|hta|js|jse|vbs|vbe|wsf|ps1|sh|app|jar|docm|xlsm|pptm)$',
                     basename,re.I):
            flags.append('activeSuffix')
            if re.search(r'\.(?:pdf|docx?|rtf|xlsx?|jpe?g|png|epub|txt)\s*\.',basename,re.I):
                flags.append('doubleSuffix')
        if prompt(name) or any(sensitive(name)):
            flags.append('privateName')
            self.meta(f'Attachment #{ordinal}',name)
        elif basename:
            self.attachment_names[str(ordinal)] = clean(basename,192)
        entry = dict(number=ordinal, origin=origin, flags=flags)
        if type(size) is int and 0<size<=2**53:
            entry['bytes'] = size
        if type(ref) is int and 0<ref<2**31:
            entry['xref'] = ref
        self.embedded.append(entry)
        if flags:
            self.find('object','attachmentReview',-1,count=ordinal,origin=origin)

    def auxiliary(self, row, value, origin, reveal=True):
        # Never add annotations, alt text, metadata or form data to the
        # reading-order stream. Password fields never enter this function.
        if not value:
            return
        text = clean(value, 8192)
        if len(value) > 8192:
            self.warn('textLimit')
        risks = list(sensitive(text))
        suspect = prompt(text)
        if not (risks or suspect):
            return
        if not row.get('suspect') and not row.get('sensitive'):
            self.quarantined += 1
        if suspect:
            row['suspect'] = True
            self.find('prompt', 'auxiliaryPrompt', self._page, row, origin=origin)
        for kind in risks:
            row['sensitive'] = True
            self.find('sensitive', kind, self._page, row, origin=origin)
        if reveal and self._length + len(text) <= MAX_PAGE_TEXT and self.text_size + len(text) <= MAX_TEXT:
            self._length += len(text)
            self.text_size += len(text)
            row['text'] = text
        row['origin'] = origin

    def find(self, group, code, page, obj=None, **facts):
        self.counts[group] += 1
        if len(self.findings) >= MAX_FINDINGS:
            self.warn('findingsLimit')
            # Even a late prompt must be visible if earlier pages filled the list.
            if group != 'prompt':
                return
            for i in range(len(self.findings) - 1, -1, -1):
                if self.findings[i]['group'] != 'prompt':
                    self.findings.pop(i)
                    break
            else:
                return
        row = dict(group=group, code=code, page=page)
        if obj is not None:
            row['index'] = obj['index']
            if 'box' in obj:
                row['box'] = obj['box']
        if facts:
            row['facts'] = facts
        self.findings.append(row)

    def begin(self, index, name=''):
        self._page = index
        self._scan_entry = None
        self._objects = []
        self._length = 0
        if name:
            self.page_names[index] = clean(name, 120)
        self.progress(index, self.pages)

    def obj(self, kind, **values):
        self.object_counts[kind] += 1
        row = dict(kind=kind, index=-1, **values)
        # Keep analyzing even when a detail view has reached its storage cap.
        if (len(self._objects) >= MAX_OBJECTS or self.stored >= 100000
                or self._length >= MAX_PAGE_TEXT or self.text_size >= MAX_TEXT):
            self.warn('objectsLimit')
            return row
        row['index'] = len(self._objects)
        self._objects.append(row)
        self.stored += 1
        return row

    def needs_section(self):
        return len(self._objects) >= 800 or self._length >= 64000

    def has_content(self):
        return bool(self._objects)

    def text(self, value, reasons=(), **values):
        if not value.strip():
            return
        if len(value) > 8192:
            self.warn('textLimit')
        body = clean(value, 8192)
        if not body:
            return
        row = self.obj('text', text=body, **values)
        if self.fmt in ('DOCX','HTML','EPUB'):
            if value[:1].isspace():
                row['leadingSpace'] = True
            if value[-1:].isspace():
                row['trailingSpace'] = True
        self._length += len(body)
        self.text_size += len(body)
        group_map = {'covered': 'cover', 'coveredImage': 'cover',
                     'hiddenLayer': 'layers', 'direction': 'object', 'zeroWidth': 'object',
                     'generatedText': 'object'}
        reasons = list(dict.fromkeys(r for r in (*reasons, self.review_reason) if r))
        if _TAG_WORDS.search(value):
            reasons.append('unicodeTags')
        if _SELECTOR_RUN.search(value):
            reasons.append('variationRun')
        if _BIDI.search(value):
            reasons.append('direction')
        elif len(_CONTROLS.findall(value)) >= 3:
            reasons.append('zeroWidth')
        if reasons:
            row['reasons'] = reasons
            for code in reasons:
                # One navigation entry per scan page, while counts and the
                # object inspector retain every run. A word per finding can
                # otherwise exhaust the report before later safety alerts.
                if code == 'scanText':
                    if self._scan_entry is not None:
                        self.counts['ocr'] += 1
                        self._scan_entry['facts']['count'] += 1
                    else:
                        before = len(self.findings)
                        self.find('ocr', code, self._page, row, count=1)
                        if len(self.findings) > before:
                            self._scan_entry = self.findings[-1]
                    continue
                self.find(group_map.get(code, 'hidden'), code, self._page, row)
        for code in sensitive(value):
            row['sensitive'] = True
            self.find('sensitive', code, self._page, row)
        if prompt(value):
            row['suspect'] = True
            self.find('prompt', 'hiddenPrompt' if reasons else 'visiblePrompt', self._page, row)
        return row

    def end(self):
        self.units[self._page] = self._objects
        self.checked += 1
        self.progress(self._page + 1, self.pages)

    def finish(self):
        # Inspect text across unit boundaries before deciding which fragments
        # are eligible for export. Keep each match linked to its first unit.
        text = []
        for number, rows in self.units.items():
            for row in rows:
                if row['kind'] == 'text':
                    row['_unit'] = number
                    text.append(row)
        self.joined_matches(text)
        hidden = [r for r in text if r.get('reasons')]
        if len(hidden) != len(text):
            self.joined_matches(hidden)
        def excluded(r):
            return r.get('reasons') or r.get('suspect') or r.get('sensitive')
        # Removing a hidden run can itself join two innocuous fragments.
        for _ in range(3):
            remaining = [r for r in text if not excluded(r)]
            if len(remaining) == len(text):
                break
            self.joined_matches(remaining)
            if not any(excluded(r) for r in remaining):
                break
        else:
            self.warn('textLimit')
        for number, rows in self.units.items():
            safe = []
            retained = []
            for row in rows:
                if row.pop('_unit', None) is None:
                    continue
                if excluded(row):
                    self.quarantined += 1
                else:
                    safe.append(row['text'])
                    title = bool(row.get('heading') or re.match(
                        r'^(?:h[1-6](?:[.#]|$)|heading\s*[1-6]|title$|标题)', row.get('style', ''), re.I))
                    retained.append([row['index'], row['text'], int(title)])
            if safe and self.security['encryption'] == 'none' and self.security.get('copy') is True:
                page = '\n'.join(safe)
                self.safe_bytes += len(page.encode()) + 2
                if self.safe_bytes <= MAX_VISIBLE_BYTES:
                    self.safe_text.append(page)
                    self.safe_units.append([number, retained])
                else:
                    self.warn('textLimit')

    def joined_matches(self, rows):
        if len(rows) < 2:
            return
        for separator, compact in ((' ', False), ('', False), ('', True)):
            parts, offsets, length = [], [], 0
            for r in rows:
                part = normalized(r['text'])
                if compact:
                    part = _SEPARATORS.sub('', part)
                elif not separator:
                    part = re.sub(r'\s+', '', part)
                parts.append(part)
                offsets.append(length)
                length += len(part) + len(separator)
            value = separator.join(parts)
            patterns=[('prompt', _PROMPT)] if compact else [('prompt', _PROMPT), *_SENSITIVE]
            for code, pattern in patterns:
                sample=value.translate(_PROMPT_FOLD) if code=='prompt' else value
                for hit in pattern.finditer(sample):
                    start = bisect_right(offsets, hit.start())-1
                    end = bisect_right(offsets, hit.end()-1)
                    if end-start < 2:
                        continue
                    group = rows[start:end]
                    # With no gaps, adjacent captions can be consumed as a
                    # long user name or domain. Retain only rows required
                    # to form the address. Single runs were handled by text().
                    if not separator and code == 'email':
                        while start+1 < end and pattern.search(value[offsets[start+1]:hit.end()]):
                            start += 1
                        while start+1 < end and pattern.search(value[max(hit.start(),offsets[start]):offsets[end-1]]):
                            end -= 1
                        if end-start < 2:
                            continue
                        group = rows[start:end]
                    attr = 'suspect' if code == 'prompt' else 'sensitive'
                    if all(r.get(attr) for r in group):
                        continue
                    for r in group:
                        r[attr] = True
                    # A hit may join non-adjacent hidden objects or span
                    # pages. Send coordinates only, never the combined text.
                    # The preview looks up each object on its own page.
                    trace = dict(fragments=len(group),
                                 locations=[[r['_unit'], r['index']] for r in group[:64]])
                    if code == 'prompt':
                        flag = 'hiddenPrompt' if any(r.get('reasons') for r in group) else 'visiblePrompt'
                        self.find('prompt', flag, group[0]['_unit'], group[0], **trace)
                    else:
                        self.find('sensitive', code, group[0]['_unit'], group[0], **trace)

    def readable(self):
        return self.security.get('access') in ('open', 'password', 'certificate')

    def allow_text(self):
        return bool(self.safe_text and self.complete())

    def complete(self):
        return bool(self.security.get('copy') and self.security['encryption'] == 'none'
                    and self.checked == self.pages and not self.warnings and self.readable())

    def visual_signals(self, number, lines):
        """Classify page pixels locally. No recognized text enters a report or index."""
        if (self.pdf is None or not self.security.get('copy') or self.security['encryption'] != 'none'
                or type(number) is not int or number not in self.units or not isinstance(lines, list)
                or len(lines) > 5000 or not all(isinstance(v, str) for v in lines)
                or sum(map(len, lines)) > MAX_PAGE_TEXT):
            raise ValueError('Invalid visual review')
        result = []
        for i, line in enumerate(lines):
            for risk in (['visualPrompt'] if prompt(line) else []) + list(sensitive(line)):
                result.append(dict(line=i, code=risk))
        # Also flag multi-line instructions and split contact / credential
        # fields. A hit without a single reliable line covers the whole page.
        guard = Session('PDF', lambda *_: None)
        guard.joined_matches([dict(text=v, index=i, _unit=number) for i, v in enumerate(lines) if v.strip()])
        wrapped = {'visualPrompt' if r['group'] == 'prompt' else r['code'] for r in guard.findings}
        for code in sorted(wrapped):
            result.append(dict(line=-1, code=code))
        return dict(page=number, signals=result[:256], truncated=len(result)>256)

    def report(self):
        return dict(schema=1, format=self.fmt, pages=self.pages, checked=self.checked, security=self.security,
                    metadata=self.metadata, flaggedMetadata=self.flagged_metadata, counts=dict(self.counts), objects=dict(self.object_counts),
                    embedded=self.embedded, attachmentNames=self.attachment_names, revisionHistory=self.history,
                    warnings=self.warnings, findings=self.findings, facts=self.facts,
                    layers=self.layers, fonts=self.fonts, quarantined=self.quarantined,
                    printReview=self.press, preview=self.viewable, canExportText=self.allow_text(),
                    filteredObjects=sum(len(rows) for _,rows in self.safe_units),
                    canConfirmText=self.pdf is not None and self.complete(),
                    visualPages=([n for n, rows in self.units.items() if any(
                        r['kind'] in ('text', 'image', 'stencil') for r in rows)] if self.pdf is not None
                        and self.security.get('copy') and self.security['encryption'] == 'none' else []))

    def preview(self, page, edge=1200, plate='', toggled=(), proof=None, settings=None):
        if not self.viewable or not self.readable() or not 0 <= page < self.pages:
            raise ValueError('Page unavailable')
        result = dict(page=page, name=self.page_names.get(page, ''), objects=self.units.get(page, []))
        if self.pdf is not None:
            from inspect_pdf import load_proof, render
            if not isinstance(toggled, (tuple, list)) or len(toggled)>len(self.layers) or any(
                    type(i) is not int or not 0 <= i < len(self.layers) for i in toggled):
                raise ValueError('Layer selection')
            if (plate or toggled or proof or settings) and not self.security.get('copy'):
                raise ValueError('Restricted document')
            custom = self.preview_icc
            intent, limit = self.proof_intent,self.ink_limit
            if settings is not None:
                if (not isinstance(settings,dict) or settings.keys()-{'intent','limit','reset'} or
                        type(settings.get('reset',False)) is not bool):
                    raise ProofRejected()
                intent,limit = settings.get('intent',intent),settings.get('limit',limit)
                if type(intent) is not int or intent not in (0,1,2,3) or type(limit) is not int or not 100<=limit<=400:
                    raise ProofRejected()
                if settings.get('reset'):
                    custom = None
            if proof is not None:
                custom = load_proof(proof)
            chosen = custom or self.output_icc
            space = chosen['space'] if chosen else self.inkspace
            if plate=='Proof' and not chosen:
                raise ProofRejected()
            try:
                result.update(render(self.pdf,page,edge,plate,space,tuple(dict.fromkeys(toggled)),
                                     chosen['bytes'] if chosen else None,intent,limit,
                                     allow_spots=bool(self.security.get('copy'))))
            except PlateRejected:
                raise
            except (MemoryError,RecursionError):
                raise
            except Exception as error:
                if plate=='Proof' or custom and plate:
                    raise ProofRejected() from error
                raise
            self.preview_icc, self.proof_intent, self.ink_limit = custom,intent,limit
            result['proof'] = dict(available=bool(chosen), custom=bool(custom), intent=intent, limit=limit,
                                   name=chosen['name'] if chosen else '', version=chosen['version'] if chosen else '')
        return result

    def export_text(self, confirmed=None, excluded=None):
        return '\n\n'.join('\n'.join(r[1] for r in rows)
                           for _, rows in self.passages(confirmed, excluded)).encode('utf-8')

    def _visual_selection(self, selection):
        if not self.complete() or self.pdf is None or not isinstance(selection, list) or len(selection)>MAX_UNITS:
            raise ValueError('Visual filter unavailable')
        last = -1
        for page, indices in selection:
            if (type(page) is not int or page <= last or page not in self.units or not isinstance(indices, list)
                    or len(indices)>MAX_OBJECTS or any(type(i) is not int or not 0<=i<len(self.units[page])
                                                     for i in indices)):
                raise ValueError('Invalid page selection')
            last = page
            yield page, set(indices)

    def passages(self, confirmed=None, excluded=None):
        # Pixel-only alerts narrow both the default and the corroborated body.
        # Only a positive confirmation can admit an ordinary scan text layer.
        blocked = {} if excluded is None else dict(self._visual_selection(excluded))
        if confirmed is None:
            if not self.allow_text():
                raise BodyUnavailable('Filtered document unavailable')
            if not blocked:
                return self.safe_units
            selection = ((page, {r[0] for r in rows}) for page, rows in self.safe_units)
        else:
            selection = self._visual_selection(confirmed)
        chosen = []
        for page, indices in selection:
            for i in sorted(indices - blocked.get(page, set())):
                obj = self.units[page][i]
                if (obj['kind'] != 'text' or obj.get('suspect') or obj.get('sensitive') or
                        obj.get('reasons', []) not in ([], ['scanText'])):
                    continue
                chosen.append(dict(obj, _unit=page))
        # Recheck boundaries created by dropping an object or admitting a
        # corroborated scan line. Never overwrite the original findings.
        guard = Session('PDF', lambda *_: None)
        for _ in range(4):
            guard.joined_matches(chosen)
            retained = [r for r in chosen if not r.get('suspect') and not r.get('sensitive')]
            if len(retained) == len(chosen):
                break
            chosen = retained
        else:
            raise BodyUnavailable('Unstable visual filter')
        by_page = {}
        size = 0
        for row in chosen:
            size += len(row['text'].encode()) + 2
            by_page.setdefault(row['_unit'], []).append([row['index'], row['text'], int(bool(row.get('heading')))])
        if not by_page or size > MAX_VISIBLE_BYTES:
            raise BodyUnavailable('No confirmed body')
        return [[page, rows] for page, rows in by_page.items()]


def inspect(files, request, progress):
    stream = files['source']
    size = stream.seek(0, 2)
    if not 0 < size <= SOURCE_LIMIT:
        raise ValueError('Source size')
    stream.seek(0)
    magic = stream.read(1024)
    stream.seek(0)
    fmt = request.get('format', '').upper()
    password = request.pop('password', '')
    if not isinstance(password, str) or len(password) > 1024:
        raise ValueError('Password length')
    if b'%PDF-' in magic and not magic.startswith(b'PK'):
        from inspect_pdf import inspect_pdf
        session = Session('PDF', progress)
        inspect_pdf(session, stream, password, files.get('certificate'))
    else:
        from inspect_flow import inspect_flow
        session = Session(fmt, progress)
        inspect_flow(session, stream, magic, password)
    session.finish()
    return session
