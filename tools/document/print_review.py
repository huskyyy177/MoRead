"""Read-only paint trace and a limited, explicit PDF/X screening policy.

MuPDF reports the colour space at paint time, before RGB conversion. Trace
page contents alone so that form values never enter the reading text. The
results describe only the rules actually checked, never ISO certification.
"""
from collections import Counter
import math
import re

import pymupdf as pdf

from inspector import clean

M = pdf.mupdf
PROFILES = ('1a', '3', '4')
MAX_PAINTS = 80000
MAX_ISSUES = 2500


def bounds(rect):
    return (rect.x0, rect.y0, rect.x1, rect.y1)


def clipped(rect, clip):
    if clip is None:
        return tuple(rect)
    return (max(rect[0], clip[0]), max(rect[1], clip[1]),
            min(rect[2], clip[2]), min(rect[3], clip[3]))


class PaintTrace(M.FzDevice2):
    """Follow paint order, clipping bounds, transparency groups and marked text.

    The bounding box of a curved clip is deliberately conservative. Art inside
    the box can still be clipped by the true shape. No paths are approximated
    as opaque rectangles by this device.
    """
    def __init__(self):
        super().__init__()
        self.paints = []
        self.clips = [None]
        self.groups = [(1., '')]
        self.mask_depth = 0
        self.mask_clips = []
        self.alternatives = []
        self.alt_size = 0
        self.counts = Counter()
        self.spaces = Counter()
        self.partial = False
        for name in ('fill_text', 'stroke_text', 'ignore_text', 'fill_path', 'stroke_path',
                     'fill_image', 'fill_image_mask', 'fill_shade', 'clip_path', 'clip_stroke_path',
                     'clip_text', 'clip_stroke_text', 'clip_image_mask', 'pop_clip',
                     'begin_group', 'end_group', 'begin_mask', 'end_mask', 'begin_metatext'):
            getattr(self, 'use_virtual_' + name)()

    def record(self, kind, cs=None, alpha=1., params=None):
        if len(self.paints) >= MAX_PAINTS:
            self.partial = True
            return
        if cs is not None:
            space = clean(M.ll_fz_colorspace_name(cs), 64)
            self.spaces[space] += 1
        else:
            space = ''
        opacity, blend = self.groups[-1]
        effective = min(1., max(0., alpha * opacity))
        paint = dict(kind=kind, alpha=effective, clip=self.clips[-1])
        if space:
            paint['space'] = space
        if blend:
            paint['blend'] = blend
        if self.mask_depth:
            paint['maskSource'] = True
        if self.mask_clips:
            paint['softMask'] = True
        if params is not None and params.op:
            paint['overprint'] = True
            paint['overprintMode'] = int(params.opm)
            self.counts['overprints'] += 1
        if effective < .999 or blend or self.mask_clips:
            self.counts['alphaPaints'] += 1
        self.paints.append(paint)

    def at(self, order):
        return self.paints[order] if 0 <= order < len(self.paints) else {}

    def fill_path(self, ctx, path, even, matrix, cs, color, alpha, params):
        self.record('path', cs, alpha, params)

    stroke_path = fill_path
    def stroke_text(self, ctx, text, stroke, matrix, cs, color, alpha, params):
        self.record('text', cs, alpha, params)

    def fill_text(self, ctx, text, matrix, cs, color, alpha, params):
        self.record('text', cs, alpha, params)

    def ignore_text(self, ctx, text, matrix):
        self.record('ignored')

    def fill_image(self, ctx, image, matrix, alpha, params):
        self.record('image', getattr(image, 'colorspace', None), alpha, params)

    def fill_image_mask(self, ctx, image, matrix, cs, color, alpha, params):
        self.record('stencil', cs, alpha, params)

    def fill_shade(self, ctx, shade, matrix, alpha, params):
        self.record('shade', getattr(shade, 'colorspace', None), alpha, params)

    def push(self, rect):
        self.clips.append(clipped(rect, self.clips[-1]))

    def clip_path(self, ctx, path, even, matrix, scissor):
        self.push(bounds(M.ll_fz_bound_path(path, None, matrix)))

    def clip_stroke_path(self, ctx, path, stroke, matrix, scissor):
        self.push(bounds(M.ll_fz_bound_path(path, stroke, matrix)))

    def clip_text(self, ctx, text, matrix, scissor):
        self.push(bounds(M.ll_fz_bound_text(text, None, matrix)))

    def clip_stroke_text(self, ctx, text, stroke, matrix, scissor):
        self.push(bounds(M.ll_fz_bound_text(text, stroke, matrix)))

    def clip_image_mask(self, ctx, image, matrix, scissor):
        self.push(bounds(M.ll_fz_transform_rect(M.fz_unit_rect, matrix)))

    def pop_clip(self, ctx):
        if len(self.clips) > 1:
            if self.mask_clips and self.mask_clips[-1] == len(self.clips):
                self.mask_clips.pop()
            self.clips.pop()
        else:
            self.partial = True

    def begin_group(self, ctx, area, cs, isolated, knockout, mode, alpha):
        previous, parent = self.groups[-1]
        blend = clean(M.ll_fz_blendmode_name(mode), 32) if mode else parent
        self.groups.append((alpha * previous, blend))
        self.counts['transparencyGroups'] += 1
        if mode:
            self.counts['blendGroups'] += 1

    def end_group(self, ctx):
        if len(self.groups) > 1:
            self.groups.pop()
        else:
            self.partial = True

    def begin_mask(self, ctx, area, luminosity, cs, color, params):
        self.mask_depth += 1
        self.counts['softMasks'] += 1

    def end_mask(self, ctx, function):
        self.mask_depth = max(0, self.mask_depth - 1)
        self.clips.append(self.clips[-1])
        self.mask_clips.append(len(self.clips))

    def begin_metatext(self, ctx, kind, text):
        if not text:
            return
        self.alt_size += len(text)
        if self.alt_size > (1 << 20) or len(self.alternatives) >= 4096:
            self.partial = True
            return
        origin = {M.FZ_METATEXT_ACTUALTEXT: 'actualText', M.FZ_METATEXT_ALT: 'altText',
                  M.FZ_METATEXT_ABBREVIATION: 'abbreviation', M.FZ_METATEXT_TITLE: 'title'}
        self.alternatives.append((origin.get(kind, 'altText'), text, len(self.paints)))


def observe(page):
    device = PaintTrace()
    rotation = page.rotation
    if rotation:
        page.set_rotation(0)
    try:
        M.fz_run_page_contents(page.this, device, M.FzMatrix(), M.FzCookie())
    finally:
        M.fz_close_device(device)
        if rotation:
            page.set_rotation(rotation)
    return device


def paint_details(paint):
    return {k: paint[k] for k in ('space', 'blend', 'softMask', 'maskSource',
                                  'overprint', 'overprintMode') if k in paint}


def page_boxes(doc, page):
    # Read explicit page boxes, before the library fills in missing values
    # from CropBox. All coordinates here use the original PDF user space.
    leaf = M.pdf_lookup_page_obj(pdf._as_pdf_document(doc), page.number)
    boxes = {}
    for name in ('MediaBox', 'CropBox', 'BleedBox', 'TrimBox', 'ArtBox'):
        entry = (M.pdf_dict_get_inheritable(leaf, M.pdf_new_name(name))
                 if name in ('MediaBox', 'CropBox') else M.pdf_dict_gets(leaf, name))
        if M.pdf_is_null(entry):
            continue
        valid = M.pdf_array_len(entry) == 4 and all(
            M.pdf_is_number(M.pdf_array_get(entry, i)) for i in range(4))
        value = bounds(M.pdf_to_rect(entry)) if valid else ()
        boxes[name] = (value if value and all(math.isfinite(v) for v in value)
                       and value[2] > value[0] and value[3] > value[1] else None)
    return boxes


def contains(outer, inner):
    return (outer and inner and outer[0] <= inner[0] + .01 and outer[1] <= inner[1] + .01
            and outer[2] + .01 >= inner[2] and outer[3] + .01 >= inner[3])


class PrintReview:
    def __init__(self):
        self.issues = []
        self.counts = {key: Counter() for key in PROFILES}
        self.checked = 0
        self.device = Counter()
        self.dropped = False

    def issue(self, code, page=-1, profiles=PROFILES, review=False, **facts):
        if not profiles:
            return
        severity = 'review' if review else 'conflict'
        for key in profiles:
            self.counts[key][severity] += 1
        if len(self.issues) >= MAX_ISSUES:
            self.dropped = True
            return
        row = dict(code=code, page=page, profiles=list(profiles), severity=severity)
        if facts:
            row['facts'] = facts
        self.issues.append(row)

    def page(self, s, doc, page, device):
        index = page.number
        boxes = page_boxes(doc, page)
        if ('TrimBox' in boxes) == ('ArtBox' in boxes):
            self.issue('xTrimOrArt', index)
        if any(b is None for b in boxes.values()) or 'MediaBox' not in boxes:
            self.issue('xInvalidBox', index)
        else:
            crop = boxes.get('CropBox', boxes['MediaBox'])
            output = boxes.get('TrimBox') or boxes.get('ArtBox')
            bleed = boxes.get('BleedBox', crop)
            if not contains(boxes['MediaBox'], crop) or not contains(crop, bleed) or (
                    output and not contains(bleed, output)):
                self.issue('xBoxOrder', index)
        if device is None:
            self.issue('xTracePartial', index, review=True)
            return
        if device.partial:
            self.issue('xTracePartial', index, review=True)
        for name, count in device.counts.items():
            s.facts[name] = s.facts.get(name, 0) + count
        if device.counts['alphaPaints'] or device.counts['softMasks'] or device.counts['blendGroups']:
            self.issue('xTransparency', index, ('1a', '3'))
        if device.counts['overprints']:
            self.issue('xOverprint', index, review=True, count=device.counts['overprints'])
        # Paint-time data is more precise than RGB samples returned by
        # get_drawings(). Device defaults and transparency blending can still
        # affect interpretation, so distinguish conflicts from review flags.
        for name, quantity in device.spaces.items():
            if name in ('DeviceRGB', 'DeviceCMYK', 'DeviceGray'):
                self.device[name] += quantity
            elif name.startswith('ICC'):
                self.device['ICC'] += quantity
        if device.spaces['DeviceRGB']:
            self.issue('xRGB', index, ('1a',), count=device.spaces['DeviceRGB'])
            if s.facts.get('iccSpace') != 'RGB':
                self.issue('xRGBIntent', index, ('3', '4'), review=True,
                           count=device.spaces['DeviceRGB'])
        if device.spaces['DeviceCMYK'] and s.facts.get('iccSpace') in ('RGB', 'GRAY'):
            self.issue('xCMYKIntent', index, ('3', '4'), review=True,
                       count=device.spaces['DeviceCMYK'])
        if any(n.startswith(('Lab', 'ICC', 'CalRGB', 'CalGray')) for n in device.spaces):
            self.issue('xCalibrated', index, ('1a',), review=True)
        if any(n.startswith(('Separation', 'DeviceN')) for n in device.spaces):
            self.issue('xSpot', index, review=True)
        if any(r.get('subtype') in ('3D', 'RichMedia', 'Movie', 'Sound', 'Screen')
               for r in s._objects if r['kind'] == 'annotation'):
            self.issue('xMedia', index)
        if any(r['kind'] in ('annotation', 'field') and r.get('box') for r in s._objects):
            self.issue('xAnnotation', index, review=True)
        self.checked += 1

    def finish(self, s):
        # Trust only the PDF/X keys, never an arbitrary XMP element with a
        # similar local name. This is a declaration, not a conformance result.
        info = s.pdfx_info
        xmp = s.pdfx_xmp
        declared = xmp.get('GTS_PDFXVersion') or info.get('GTS_PDFXVersion') or ''
        if declared == 'PDF/X-1:2001' and info.get('GTS_PDFXConformance') == 'PDF/X-1a:2001':
            declared = 'PDF/X-1a:2001'
        if not re.fullmatch(r'PDF/X-[1-6][a-z]{0,2}(?::20[0-9]{2})?', declared):
            declared = ''
        if not declared:
            self.issue('xNoDeclaration')
        else:
            family = declared[6:].split(':')[0]
            self.issue('xOtherProfile', profiles=tuple(k for k in PROFILES if k != family))
            if info.get('GTS_PDFXVersion') and xmp.get('GTS_PDFXVersion') and (
                    info['GTS_PDFXVersion'] != xmp['GTS_PDFXVersion']):
                self.issue('xDeclarationMismatch')
        if not xmp.get('GTS_PDFXVersion') or any(not xmp.get(key) for key in
                                                ('CreateDate', 'ModifyDate', 'MetadataDate', 'title')):
            self.issue('xMetadata', profiles=('4',))
        if not info.get('Title') or not info.get('CreationDate') or not info.get('ModDate'):
            self.issue('xInfo', profiles=('1a', '3'))
        if (info.get('Trapped') or xmp.get('Trapped')) not in ('True', 'False'):
            self.issue('xTrapped', review=True)
        if s.security.get('encryption') != 'none':
            self.issue('xEncrypted')
        if s.facts.get('intent') != 'GTS_PDFX' or not s.facts.get('outputProfile'):
            self.issue('xIntent', review=s.facts.get('outputIntents', 0) > 1)
        if not s.facts.get('iccSpace'):
            self.issue('xICC', profiles=('4',))
            self.issue('xRegisteredCondition', profiles=('1a', '3'), review=True)
        elif s.facts.get('iccSpace') == 'RGB':
            self.issue('xRGBProfile', profiles=('1a',))
        if s.layers:
            self.issue('xLayers', profiles=('1a', '3'), count=len(s.layers))
        if s.facts.get('attachments') or s.facts.get('embeddedStreams'):
            self.issue('xAttachment')
        if s.facts.get('scriptActions') or any(r['code'] in ('javascript', 'xfa') for r in s.findings):
            self.issue('xScript')
        for font in s.fonts:
            if not font['embedded']:
                self.issue('xFont', font['page'], review=True, xref=font['xref'])
        s.facts.update(rgbPaints=self.device['DeviceRGB'], cmykPaints=self.device['DeviceCMYK'],
                       iccPaints=self.device['ICC'],
                       grayPaints=self.device['DeviceGray'])
        return dict(declaration=declared, checked=self.checked, pages=s.pages, limited=True,
                    incomplete=bool(s.warnings or self.dropped or self.checked != s.pages),
                    truncated=self.dropped, counts={k: dict(v) for k, v in self.counts.items()},
                    issues=self.issues)
