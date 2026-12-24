"""Build the offline English-Chinese lexicon from ECDICT's UTF-8 CSV.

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
from collections import defaultdict


def key(text):
    return " ".join(unicodedata.normalize("NFKC", text).casefold().split()).replace("’", "'")


def compile_lexicon(source, destination):
    words, derived, ranks = {}, {}, {}
    inverse = defaultdict(list)
    valid = re.compile(r"(?=.{1,96}$)(?=.*[a-z])[a-z0-9][a-z0-9'+./&() -]*$")
    chinese = re.compile(r"[\u3400-\u9fff]{1,12}$")
    prefix = re.compile(r"^(?:\[[^]]+\]\s*|[a-z.& ]{1,16}\.\s*)+")
    with source.open(encoding="utf-8-sig", newline="") as stream:
        for record in csv.DictReader(stream):
            word = key(record["word"])
            if not valid.fullmatch(word):
                continue
            rank = min(int(record[f] or 0) or 1000000 for f in ("bnc", "frq"))
            if rank == 1000000 and (record["tag"] or record["collins"] or record["oxford"]):
                rank = 100001
            definition = record["translation"].replace("\\n", "\n").replace("\t", " ").strip()
            if not definition or not re.search("[\u3400-\u9fff]", definition):
                continue
            sound = record["phonetic"].strip()
            entry = (record["word"].strip() + ("  /" + sound + "/" if sound else "") + "\n" + definition)[:4096]
            if word not in words or record["word"] == word:
                words[word] = entry
            ranks[word] = min(ranks.get(word, rank), rank)
            for field in record["exchange"].split("/"):
                kind, _, variant = field.partition(":")
                variant = key(variant)
                if kind in {"p", "d", "i", "3", "r", "t", "s"} and variant != word and valid.fullmatch(variant):
                    if variant not in derived or rank < derived[variant][0]:
                        derived[variant] = (rank, word)

    # Match complete Chinese glosses, never arbitrary substrings of a longer
    # definition. Prefer a lemma with a high corpus frequency over a rare name.
    for word, entry in words.items():
        for line in entry.split("\n")[1:]:
            for item in re.split("[,，;；、]", prefix.sub("", line.strip())):
                item = item.strip().rstrip("。")
                if chinese.fullmatch(item):
                    inverse[item].append(word)
    count = len(words)
    for variant, (_, lemma) in derived.items():
        if variant in words:
            if "的复数" in words[variant] or "分词" in words[variant] or "过去式" in words[variant]:
                words[variant] += "\n\n" + words[lemma].split("\n\n")[0]
        else:
            words[variant] = "@" + lemma
    variants = len(words) - count
    for term, candidates in inverse.items():
        best = sorted(set(candidates), key=lambda w: (ranks[w], len(w), w))[:6]
        words[term] = " · ".join(best)
    if not count:
        raise ValueError("No matching translations")
    # UTF-8 byte order and Unicode scalar order coincide. Absolute offsets
    # allow direct lookups with no import or in-memory index on first launch.
    position = 24 + (len(words) + 1) * 4
    records = bytearray()
    with destination.open("wb") as target:
        target.write(struct.pack("<8sIIII", b"MRLEX2\r\n", count, len(words), variants, len(inverse)))
        for term in sorted(words):
            target.write(struct.pack("<I", position + len(records)))
            records.extend((term + "\t" + words[term]).encode("utf-8"))
        target.write(struct.pack("<I", position + len(records)))
        target.write(records)
    print(f"{count:,} headwords, {variants:,} additional inflections, {len(inverse):,} reverse glosses, "
          f"{destination.stat().st_size:,} bytes")


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("source", type=Path)
    args.add_argument("destination", type=Path, nargs="?", default=Path(__file__).resolve().parents[1] / "assets" / "English.lex")
    cli = args.parse_args()
    compile_lexicon(cli.source, cli.destination)
