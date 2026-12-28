"""Write the two-page, self-contained spot plate exercise shipped with MoRead."""
from pathlib import Path


def stream(operators):
    content = '\n'.join(operators).encode('ascii') + b'\n'
    return b'<< /Length %d >>\nstream\n' % len(content) + content + b'endstream'


def tint(name, cmyk):
    return ('[/Separation /%s /DeviceCMYK << /FunctionType 2 /Domain [0 1] '
            '/C0 [0 0 0 0] /C1 [%s] /N 1 >>]' % (name, cmyk)).encode('ascii')


def sheet(first):
    def label(x, y, size, title, bold=False):
        return 'BT /%s %s Tf %s %s Td (%s) Tj ET' % ('B' if bold else 'F', size, x, y, title)

    base = [
        '0 0 0 0.85 k', label(32, 511, 10, 'H A R B O R   /   P R I N T   L A B', True),
        label(323, 511, 10, 'SHEET  01' if first else 'SHEET  02'),
        '0 0 0 0.28 K 0.7 w 32 495 m 368 495 l S',
        label(32, 452, 31, 'Spot color study' if first else 'Process control', True),
        label(32, 427, 12, 'Select a plate to inspect its tint and coverage.'),
    ]
    names = ['Harbor Green', 'Burnt Orange'] if first else ['Cyan', 'Magenta']
    for i, name in enumerate(names):
        y = 306 - i * 130
        base.extend(['0 0 0 0.85 k', label(32, y+82, 13, name, True)])
        for j, value in enumerate((1, .75, .5, .25)):
            x = 32 + j * 84
            paint = ('/S%d cs %s scn' % (i, value) if first else
                     ('%s 0 0 0 k' if i == 0 else '0 %s 0 0 k') % value)
            base.extend(['q %s %d %d 80 68 re f Q' % (paint, x, y),
                         label(x, y-15, 10, '%d%%' % int(value*100))])
    base.extend(['0 0 0 0.28 K 0.7 w 32 128 m 368 128 l S',
                 label(32, 103, 11, 'Two separate spot inks' if first else 'Two process inks', True),
                 label(32, 81, 11, 'Lettering and rules use black ink on both sheets.'),
                 label(32, 60, 11, 'Alternate colors are for screen viewing only.'),
                 label(32, 28, 9, 'MoRead   /   Practice file')])
    return stream(base)


def main():
    objects = [
        b'<< /Type /Catalog /Pages 2 0 R >>',
        b'<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>',
    ]
    for i in range(2):
        inks = b' /ColorSpace << /S0 7 0 R /S1 8 0 R >>' if i == 0 else b''
        objects.append(b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 550] /TrimBox [10 10 390 540] '
                       b'/Resources << /Font << /F 5 0 R /B 6 0 R >>' + inks +
                       b' >> /Contents %d 0 R >>' % (9+i))
    objects.extend([b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>',
                    b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>',
                    tint('Harbor#20Green', '0.92 0.12 0.65 0.18'),
                    tint('Burnt#20Orange', '0 0.72 1 0'),
                    sheet(True), sheet(False)])
    save_example(objects, 'Spot-Colors.pdf')


def save_example(objects, filename):
    raw = bytearray(b'%PDF-1.7\n%\x80\x80\x80\x80\n')
    refs = [b'0000000000 65535 f \n']
    for number, obj in enumerate(objects, 1):
        refs.append(b'%010d 00000 n \n' % len(raw))
        raw.extend(b'%d 0 obj\n' % number + obj + b'\nendobj\n')
    pos = len(raw)
    raw.extend(b'xref\n0 %d\n' % len(refs) + b''.join(refs))
    raw.extend(b'trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n' % (len(refs), pos) + b'%%EOF\n')
    (Path(__file__).resolve().parents[1] / 'examples' / filename).write_bytes(raw)


if __name__ == '__main__':
    main()
