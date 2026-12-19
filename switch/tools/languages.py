#!/usr/bin/env python3
"""The translations of the menu, romfs/lang/*.txt.

  languages.py keys           every English text of the sources, the key of a translation
  languages.py check          are the files complete, with the same places for values?
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
FOLDER = ROOT / "romfs" / "lang"
STRING = r'"(?:[^"\\]|\\.)*"'
TEXT = r'((?:%s\s*)+)' % STRING
# Both languages stand side by side in the code: S("рус", "eng"), {"рус", "eng"}.
PAIR = re.compile(TEXT + r',\s*' + TEXT)
CALL = re.compile(r'\b(?:S|L|tr)\(\s*' + TEXT + r',\s*' + TEXT + r'\)')
FORMAT = re.compile(r'%%|%[-0-9.*]*(?:l|ll|z)?[a-z]|\{[a-z]+\}')


def joined(text):
    return "".join(part[1:-1] for part in re.findall(STRING, text))


def keys():
    found = {}
    for path in sorted((ROOT / "src").rglob("*.cpp")):
        if path.name == "artwork.cpp":
            continue
        text = re.sub(r'(?m)^\s*//.*$', '', path.read_text(encoding="utf-8"))
        for match in CALL.finditer(text):
            found.setdefault(joined(match[2]), joined(match[1]))
        at = 0
        while match := PAIR.search(text, at):
            at = match.start() + 1
            while text[at - 1] == '"' and at < match.end(1) and text[at] != '"':
                at += 1
            first, second = joined(match[1]), joined(match[2])
            if re.search("[А-Яа-яЁё]", first) and not re.search("[А-Яа-яЁё]", second):
                found.setdefault(second, first)
                at = match.end()
    return {k: v for k, v in found.items() if re.search("[A-Za-z]", k)}


def read(path):
    table = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("# "):
            key, _, value = line.partition("\t")
            table[key] = value
    return table


def edges(text):
    return text[:1] in " ,.)", text[-1:] == " "


def check():
    wanted = keys()
    bad = 0
    for path in sorted(FOLDER.glob("*.txt")):
        table = read(path)
        problems = ["no translation: " + k for k in wanted if not table.get(k)]
        problems += ["not used: " + k for k in table if k not in wanted]
        for key, value in table.items():
            if sorted(FORMAT.findall(key)) != sorted(FORMAT.findall(value)) or \
                    [f for f in FORMAT.findall(key) if f[0] == '%'] != [f for f in FORMAT.findall(value) if f[0] == '%']:
                problems.append("values differ: %s -> %s" % (key, value))
            if path.stem != "ja" and edges(key) != edges(value):
                problems.append("space at an edge: [%s] -> [%s]" % (key, value))
        for problem in problems[:40]:
            print("FAIL  %s: %s" % (path.stem, problem))
        if not problems:
            print("PASS  %s: %d texts" % (path.stem, len(table)))
        bad += len(problems)
    return 1 if bad else 0


if __name__ == "__main__":
    command = sys.argv[1] if len(sys.argv) > 1 else "check"
    if command == "keys":
        print("\n".join(keys()))
        sys.exit(0)
    sys.exit(check())
