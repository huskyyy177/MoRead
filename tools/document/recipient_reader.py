"""Page-only reader for an explicitly selected PKCS#12 recipient.

Only dimensions and opaque screen pixels cross this pipe. No file names,
link targets, PDF streams, text runs, attachments or tool commands.
"""
import contextlib
import json
import math
import os
import sys
from types import SimpleNamespace


def read_handle(stack, number, length, maximum):
    import msvcrt
    if type(number) is not int or number <= 0 or type(length) is not int or not 0 < length <= maximum:
        raise ValueError()
    stream = stack.enter_context(os.fdopen(msvcrt.open_osfhandle(number, os.O_RDONLY | os.O_BINARY), 'rb'))
    if os.fstat(stream.fileno()).st_size != length:
        raise ValueError()
    return stream


def open_source(request):
    from inspect_pdf import certificate_pdf
    session = SimpleNamespace(security={})
    with contextlib.ExitStack() as stack:
        source = read_handle(stack, request['handle'], request['length'], 512 << 20)
        data = source.read(request['length'])
        if len(data) != request['length']:
            raise ValueError()
        probe = request['cmd'] == 'recipientProbe'
        cert = None if probe else read_handle(stack, request['identity'], request['identityLength'], 16 << 20)
        password = request.pop('password', '')
        if not isinstance(password, str) or len(password) > 1024 or '\x00' in password:
            raise ValueError()
        document = certificate_pdf(session, data, cert, password)
    access = session.security.get('access')
    if probe:
        return None, {'recipient': access == 'certificateRequired'}
    if document is None or access != 'certificate' or not 1 <= len(document) <= 100000:
        return None, {'denied': True}
    return document, {'count': len(document), 'recipient': True}


def page_reply(document, request):
    import pymupdf as pdf
    from PIL import Image
    number = request['page']
    if type(number) is not int or not 0 <= number < len(document) or request['cmd'] not in ('size', 'render'):
        raise ValueError()
    page = document[number]
    rect = page.rect
    if not all(math.isfinite(v) and 0 < v <= 1e7 for v in (rect.width, rect.height)):
        raise ValueError()
    if request['cmd'] == 'size':
        return {'w': rect.width, 'h': rect.height}, b''
    fields = [request[k] for k in ('w', 'h', 'rotation', 'x', 'y', 'tw', 'th')]
    if not all(type(v) is int for v in fields):
        raise ValueError()
    width, height, turns, x, y, w, h = fields
    if (turns not in (0, 90, 180, 270) or w < 1 or h < 1 or w > 32768 or h > 32768
            or w*h > 16000000 or min(x, y) < 0 or not x+w <= width <= 131072 or not y+h <= height <= 131072):
        raise ValueError()
    # The viewport and tile are both in the final, rotated pixel coordinates.
    # Invert the transform before clipping, including for a page with /Rotate.
    turn = pdf.Matrix(turns)
    bounds = rect * turn
    transform = turn * pdf.Matrix(width / bounds.width, height / bounds.height)
    scaled = rect * transform
    transform.e -= scaled.x0
    transform.f -= scaled.y0
    clip = (pdf.Rect(x, y, x+w, y+h) * ~transform) & rect
    if clip.is_empty:
        raise ValueError()
    pix = page.get_pixmap(matrix=transform, clip=clip, colorspace=pdf.csRGB, alpha=False, annots=True)
    if (pix.n != 3 or not w <= pix.width <= w+2 or not h <= pix.height <= h+2 or
            not 0 <= x-pix.x <= pix.width-w or not 0 <= y-pix.y <= pix.height-h):
        raise ValueError()
    image = Image.frombytes('RGB', (pix.width, pix.height), pix.samples)
    if (pix.width, pix.height) != (w, h):
        image = image.crop((x-pix.x, y-pix.y, x-pix.x+w, y-pix.y+h))
    return {'w': w, 'h': h}, image.convert('RGBA').tobytes('raw', 'BGRA')


def main():
    inp, out = sys.stdin.buffer, sys.stdout.buffer
    sys.stdout = sys.stderr
    document = None
    seq = 0
    while True:
        raw = inp.readline(65537)
        if not raw:
            return
        seq += 1
        try:
            if len(raw) > 65536 or not raw.endswith(b'\n'):
                raise ValueError()
            request = json.loads(raw)
            if request['seq'] != seq:
                raise ValueError()
            if seq == 1:
                if request['cmd'] not in ('recipientProbe', 'recipientOpen'):
                    raise ValueError()
                document, reply = open_source(request)
                plane = b''
            elif document is None:
                raise ValueError()
            else:
                reply, plane = page_reply(document, request)
        except Exception:
            # Never forward exception details, credentials or document data.
            reply, plane = {'denied': True}, b''
        finally:
            request = raw = None
        reply.update(seq=seq, bytes=len(plane))
        out.write(json.dumps(reply, allow_nan=False, separators=(',', ':')).encode() + b'\n')
        if plane:
            out.write(plane)
        out.flush()
        plane = None


if __name__ == '__main__':
    main()
