"""Generate a sorted table of 16-bit xwchar strings for the C++98 engine."""
import json
from pathlib import Path
import sys


def units(text):
    if not text or any(not 0 < ord(ch) <= 0xffff for ch in text):
        raise ValueError("Expected nonempty BMP text without NULs")
    return ", ".join(str(ord(ch)) for ch in text) + ", 0"


def generate(source, output):
    strings = json.loads(source.read_text(encoding="utf-8"))
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w", encoding="ascii") as out:
        for i, key in enumerate(sorted(strings)):
            print(f"static const xwchar frKey{i}[] = {{ {units(key)} }};", file=out)
            print(f"static const xwchar frText{i}[] = {{ {units(strings[key])} }};", file=out)
        print("static const struct { const xwchar* key; const xwchar* text; } s_French[] = {", file=out)
        for i in range(len(strings)):
            print(f"    {{ frKey{i}, frText{i} }},", file=out)
        print("};", file=out)


if __name__ == "__main__":
    generate(Path(sys.argv[1]), Path(sys.argv[2]))
