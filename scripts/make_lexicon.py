"""Build the bundled offline English lexicon from ECDICT's UTF-8 CSV.

Usage: python scripts/make_lexicon.py path/to/ecdict.csv
Upstream license and attribution: docs/licenses/ECDICT.txt.
Only written translations and phonetics are used. No network access.
"""
from pathlib import Path
import argparse
import csv
import re
import struct
import unicodedata


def key(text):
    return " ".join(unicodedata.normalize("NFKC", text).casefold().split()).replace("’", "'")


def compile_lexicon(source, destination):
    words = {}
    derived = {}
    valid = re.compile(r"[a-z][a-z'. -]{0,62}[a-z]$|[a-z]$")
    with source.open(encoding="utf-8-sig", newline="") as stream:
        for record in csv.DictReader(stream):
            word = key(record["word"])
            if not valid.fullmatch(word):
                continue
            rank = min(int(record[f] or 0) or 1000000 for f in ("bnc", "frq"))
            if rank > 100000 and not (record["tag"] or record["collins"] or record["oxford"]):
                continue
            definition = record["translation"].replace("\\n", "\n").replace("\t", " ").strip()
            if not definition or not re.search("[\u3400-\u9fff]", definition):
                continue
            sound = record["phonetic"].strip()
            entry = (word + ("  /" + sound + "/" if sound else "") + "\n" + definition)[:4096]
            if word not in words or record["word"] == word:
                words[word] = entry
            for field in record["exchange"].split("/"):
                kind, _, variant = field.partition(":")
                variant = key(variant)
                if kind in {"p", "d", "i", "3", "r", "t", "s"} and variant != word and valid.fullmatch(variant):
                    if variant not in derived or rank < derived[variant][0]:
                        derived[variant] = (rank, word)
    count = len(words)
    for variant, (_, lemma) in derived.items():
        words.setdefault(variant, "@" + lemma)
    if not count:
        raise ValueError("No matching translations")
    # Sorted ASCII keys and an absolute offset table support direct binary
    # search. Inflections point to a complete headword and never chain.
    position = 16 + (len(words) + 1) * 4
    records = bytearray()
    with destination.open("wb") as target:
        target.write(struct.pack("<8sII", b"MRLEX1\r\n", count, len(words)))
        for term in sorted(words):
            target.write(struct.pack("<I", position + len(records)))
            records.extend((term + "\t" + words[term]).encode("utf-8"))
        target.write(struct.pack("<I", position + len(records)))
        target.write(records)
    print(f"{count} headwords, {len(words) - count} additional inflections")


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("source", type=Path)
    args.add_argument("destination", type=Path, nargs="?", default=Path(__file__).resolve().parents[1] / "assets" / "English.lex")
    cli = args.parse_args()
    compile_lexicon(cli.source, cli.destination)
