"""StarNote translation catalog.

StarNote's strings are written in Chinese and English in the source (T("zh", "en"), L("zh", "en"), the activity
table). Chinese and English are built in; every other language is a file other modders can ship:

    Data\\SFSE\\Plugins\\StarNote\\lang\\<code>.tsv      <code> = the phone's language code: ru, ja, de, fr, ...

one line per string:

    <Chinese source text> TAB <translation> TAB <English, for reference only>

Lines starting with '#' are comments. \\n, \\t and \\\\ are escapes. An empty translation falls back to English.
Calendar keys: "@date" ({y} {m} {d}), "@monthtitle" ({y} {month}), "@month1".."@month12" (month names).
"星记" is also the tile's name on the home screen.

Usage:
    py -I tools/lang_strings.py src lang/TRANSLATE_starnote.txt --template   write the template (every string)
    py -I tools/lang_strings.py src lang/ru.tsv                              update a translation: add new strings
    py -I tools/lang_strings.py src lang/ru.tsv --check                      only report (exit 1 if one is missing)
"""

import pathlib
import re
import sys

HAN = re.compile(r"[\u3400-\u9fff\uff00-\uffef\u3000-\u303f]")
C_STR = r'"((?:[^"\\\n]|\\.)*)"'
PAIR = re.compile(C_STR + r"\s*,\s*" + C_STR)

WEEKDAYS = list(zip(["周日", "周一", "周二", "周三", "周四", "周五", "周六"], ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"]))
MONTHS = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
          "November", "December"]
CALENDAR = [("@date", "{y}-{m}-{d}"), ("@monthtitle", "{month} {y}")] + [(f"@month{i}", m) for i, m in enumerate(MONTHS, 1)]

HEADER = """# StarNote translation. Save as <code>.tsv (the phone's language code: ru, ja, de, fr, ...) in
# Data\\SFSE\\Plugins\\StarNote\\lang\\ of your mod, UTF-8.
# Columns: Chinese source (do not change) TAB your translation TAB English (for reference).
# Leave a translation empty to show the English. \\n, \\t and \\\\ are escapes. Lines starting with # are comments.
# Calendar: @date with {y} {m} {d}; @monthtitle with {y} {month}; @month1..@month12 are the month names.
# 星记 is also the tile name on the phone's home screen.
"""


def c_unescape(s):
    out, i = [], 0
    simple = {"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'"}
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            n = s[i + 1]
            if n == "x":
                j = i + 2
                while j < len(s) and j < i + 4 and s[j] in "0123456789abcdefABCDEF":
                    j += 1
                out.append(chr(int(s[i + 2:j], 16)))
                i = j
                continue
            out.append(simple.get(n, n))
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def tsv_escape(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")


def tsv_unescape(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            n = s[i + 1]
            out.append("\n" if n == "n" else "\t" if n == "t" else n)
            i += 2
        else:
            out.append(s[i])
            i += 1
    return "".join(out)


def strings(src):
    """(zh, en) pairs in source order, no repeats"""
    seen, out = set(), []

    def add(zh, en):
        if zh not in seen:
            seen.add(zh)
            out.append((zh, en))

    add("星记", "StarNote")
    for path in sorted(pathlib.Path(src).rglob("*.cpp")):
        text = path.read_text(encoding="utf-8")
        # neighbouring string literals with only a comma between: ("key", "zh", "en", ...) rows give ("zh", "en")
        lits = list(re.finditer(C_STR, text))
        for a, b in zip(lits, lits[1:]):
            if text[a.end():b.start()].strip() != ",":
                continue
            zh, en = c_unescape(a.group(1)), c_unescape(b.group(1))
            if HAN.search(zh) and not HAN.search(en):
                add(zh, en)
    for zh, en in WEEKDAYS:
        add(zh, en)
    for key, en in CALENDAR:
        add(key, en)
    return out


def read_tsv(path):
    rows = {}
    if path.exists():
        for line in path.read_text(encoding="utf-8-sig").splitlines():
            if not line or line.startswith("#"):
                continue
            cols = line.split("\t")
            if len(cols) >= 2:
                rows[tsv_unescape(cols[0])] = cols[1]
    return rows


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    src, out = sys.argv[1], pathlib.Path(sys.argv[2])
    flags = sys.argv[3:]
    pairs = strings(src)
    if "--template" in flags:
        lines = [HEADER] + [f"{tsv_escape(zh)}\t\t{tsv_escape(en)}" for zh, en in pairs]
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text("\n".join(lines) + "\n", encoding="utf-8")
        print(f"{len(pairs)} strings -> {out}")
        return 0
    have = read_tsv(out)
    missing = [p for p in pairs if p[0] not in have]
    if "--check" in flags:
        print(f"{len(pairs) - len(missing)} of {len(pairs)} translated")
        for zh, en in missing:
            print(f"  missing: {en or zh}".encode("ascii", "backslashreplace").decode())
        return 1 if missing else 0
    lines = [HEADER] + [f"{tsv_escape(zh)}\t{have.get(zh, '')}\t{tsv_escape(en)}" for zh, en in pairs]
    extra = [zh for zh in have if zh not in {p[0] for p in pairs}]
    if extra:
        lines.append("# no longer used:")
        lines += [f"# {tsv_escape(zh)}\t{have[zh]}" for zh in extra]
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{len(pairs)} strings, {len(missing)} new -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
