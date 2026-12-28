"""A small vector exercise distinguishing occlusion, local contrast and empty frames."""
from make_ink_example import stream, save_example


def sheet():
    green = '0.05 0.26 0.23 rg'
    ink = '0.1 0.15 0.18 rg'
    rust = '0.62 0.23 0.08 rg'
    def label(x, y, size, text, font='F'):
        return f'BT /{font} {size} Tf {x} {y} Td ({text}) Tj ET'

    # Courier at 20 pt advances 12 pt per character. Each of two independent
    # paths paints half of each affected digit. Neither path suffices alone.
    def stripes(offset):
        return ' '.join(f'{x+offset} 352 6 27 re' for x in (92, 104, 224, 236))+' f'

    return stream([
        green, label(32, 512, 10, 'H A R B O R    /    R E C O R D S', 'B'),
        label(327, 512, 10, 'LAB   03', 'B'),
        '0.71 0.79 0.76 RG 0.7 w 32 496 m 368 496 l S',
        ink, label(32, 457, 30, 'What is still there?', 'B'),
        label(32, 433, 12, 'Three ways a document can show the same ink.'),
        rust, label(32, 396, 10, '01    /    TWO PAINT OPERATIONS', 'B'),
        green, label(32, 359, 20, 'PIER 37    ROOM 02', 'C'),
        ink, stripes(0), '0.14 0.19 0.22 rg', stripes(6),
        ink, label(32, 330, 11, 'The strips sit on top of the original text.'),
        '32 312 m 368 312 l S',
        rust, label(32, 287, 10, '02    /    MATCHING BACKGROUND', 'B'),
        green, '92 243 36 27 re f', label(32, 250, 20, 'TIDE 129 CM    09:00', 'C'),
        ink, label(32, 221, 11, 'Three characters match the ink beneath them.'),
        '32 203 m 368 203 l S',
        rust, label(32, 178, 10, '03    /    AN OPEN FRAME', 'B'),
        green, label(42, 141, 20, 'TIDE 148 CM    12:00', 'C'),
        '32 127 261 41 re 34 129 257 37 re f*',
        ink, label(32, 102, 11, 'The middle of the frame is empty. All digits are visible.'),
        '32 68 m 368 68 l S', green,
        label(32, 45, 10, 'MoRead   /   Document inspection', 'B'),
        label(32, 27, 9, 'Practice data only. No original records were used.'),
    ])


if __name__ == '__main__':
    save_example([
        b'<< /Type /Catalog /Pages 2 0 R >>',
        b'<< /Type /Pages /Count 1 /Kids [3 0 R] >>',
        b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 550] '
        b'/Resources << /Font << /F 4 0 R /B 5 0 R /C 6 0 R >> >> /Contents 7 0 R >>',
        b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>',
        b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>',
        b'<< /Type /Font /Subtype /Type1 /BaseFont /Courier-Bold >>',
        sheet()
    ], 'Painted-Masks.pdf')
