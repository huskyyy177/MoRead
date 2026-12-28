"""Generate a second edition for visual, text-only and inserted-page review."""
from pathlib import Path
import pymupdf as pdf

base = Path(__file__).resolve().parents[1] / 'examples'
doc = pdf.open(base / 'Inspection-Practice.pdf')
paper = (1, 1, 1)
ink = (23/255, 77/255, 66/255)
warm = (174/255, 96/255, 50/255)
page = doc[0]
for value in ('1.42 m', '17.3 C'):
    for area in page.search_for(value):
        page.add_redact_annot(area, fill=paper)
page.apply_redactions(images=0, graphics=0)
page.insert_text((428, 270), '1.54 m', fontsize=14, color=ink, fontname='hebo')
page.insert_text((428, 525), '18.5 C', fontsize=14, color=ink, fontname='hebo')
page.draw_rect((103, 310, 380, 314), color=None, fill=warm)
doc[1].insert_text((40, 700), 'New machine-readable comment.', fontsize=12, render_mode=3)
note = doc.new_page(pno=1, width=540, height=720)
note.draw_rect((0, 0, 540, 132), color=None, fill=ink)
note.insert_text((35, 42), 'H A R B O R   L A B     /     R E V I S I O N', fontsize=10, color=paper, fontname='hebo')
note.insert_text((33, 101), 'Correction sheet', fontsize=40, color=paper, fontname='tibo')
note.insert_text((35, 185), 'What changed?', fontsize=19, color=ink, fontname='hebo')
for i, (heading, description) in enumerate([
    ('01', 'Two measurements changed on the first page.'),
    ('02', 'This correction sheet is new.'),
    ('03', 'A text-only change accompanies the final scan.'),
]):
    y = 244 + i*74
    note.draw_line((35,y-25), (505,y-25), color=(.80,.86,.84))
    note.insert_text((35,y), heading, fontsize=12, color=warm, fontname='hebo')
    note.insert_text((85,y), description, fontsize=13, color=ink)
note.insert_text((35,659), 'MoRead   /   Fictional comparison exercise', fontsize=11, color=ink)
doc.set_metadata({'title': 'Harbor log | Comparison copy', 'author': 'MoRead examples'})
doc.save(base / 'Inspection-Revision.pdf', garbage=2, deflate=True)
doc.close()
