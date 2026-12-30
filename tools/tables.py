"""Makes h3/tables.bx: QPACK's static table, from the text of RFC 9204 (rfc9204.txt, from
rfc-editor.org), and what's needed to write and read the Huffman code of RFC 7541.

    python3 -I tools/tables.py rfc9204.txt > h3/tables.bx && binx fmt h3/tables.bx
"""

import re
import sys

# How long the code of each byte is, and of the end (RFC 7541, appendix B). The code is
# canonical: the codes follow from their lengths.
LENGTHS = [int(n) for n in """
13 23 28 28 28 28 28 28 28 24 30 28 28 30 28 28 28 28 28 28 28 28 30 28 28 28 28 28 28 28 28 28
6 10 10 12 13 6 8 11 10 10 8 11 8 6 6 6 5 5 5 6 6 6 6 6 6 6 7 8 15 6 12 10
13 6 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 7 8 7 8 13 19 13 14 6
15 5 6 5 6 5 6 6 6 5 7 7 6 6 6 5 6 7 6 5 5 6 7 7 7 7 7 15 11 14 13 28
20 22 20 20 22 22 22 23 22 23 23 23 23 23 24 23 24 24 22 23 24 23 23 23 23 21 22 23 22 23 23 24
22 21 20 22 22 23 23 21 23 22 22 24 21 22 23 23 21 21 22 21 23 22 23 23 20 22 22 22 23 22 22 23
26 26 20 19 22 23 22 25 26 26 26 27 27 26 24 25 19 21 26 27 27 26 27 24 21 21 26 26 28 27 27 27
20 24 20 21 22 21 21 23 22 22 25 25 24 24 26 23 26 27 26 26 27 27 27 27 27 28 27 27 27 27 27 26
30""".split()]
assert len(LENGTHS) == 257


def static_table(text):
    text = text[text.rindex("Appendix A.  Static Table"):text.rindex("Appendix B.")]
    rows = []
    for line in text.split("\n"):
        m = re.match(r"^   \| (.{5}) \| (.{32}) \| (.{21}) \|$", line)
        if not m or m.group(1).strip() == "Index":
            continue
        index, name, value = (part.strip() for part in m.groups())
        if index:
            assert int(index) == len(rows)
            rows.append([name, value])
        else:
            rows[-1][0] += name
            rows[-1][1] += (" " if rows[-1][1] else "") + value
    assert len(rows) == 99, len(rows)
    return rows


rows = static_table(open(sys.argv[1]).read())
quoted = lambda s: '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

order = sorted(range(257), key=lambda s: (LENGTHS[s], s))
codes = [0] * 257
code, size = 0, 0
for s in order:
    code <<= LENGTHS[s] - size
    size = LENGTHS[s]
    codes[s] = code
    code += 1
assert code == 1 << 30

# For the first 8 bits: the byte that they say and how many of them it took, or 0.
fast = [0] * 256
for s in range(256):
    if LENGTHS[s] <= 8:
        free = 8 - LENGTHS[s]
        for rest in range(1 << free):
            fast[(codes[s] << free) | rest] = s << 4 | LENGTHS[s]

firsts = [0] * 31
places = [0] * 31
counts = [0] * 31
for i, s in enumerate(order):
    if counts[LENGTHS[s]] == 0:
        firsts[LENGTHS[s]] = codes[s]
        places[LENGTHS[s]] = i
    counts[LENGTHS[s]] += 1

print("""/*
  h3/tables.bx: made by tools/tables.py, not by hand. The static table of QPACK (RFC 9204,
  appendix A), and the Huffman code of RFC 7541, appendix B.
*/
""")


def table(name, items, what):
    print(f"// {what}\nlet {name} = [{', '.join(str(i) for i in items)}]\n")


table("NAMES", [quoted(n) for n, _ in rows], "The names of the static table.")
table("VALUES", [quoted(v) for _, v in rows], "Their values.")
table("CODES", codes[:256], "The code of each byte.")
table("SIZES", LENGTHS[:256], "How many bits it takes.")
table("FAST", fast, "The byte that 8 bits begin with, times 16, and how many bits it takes; 0 for a longer one.")
table("SYMBOLS", order, "The bytes in the order of their codes; 256 is the end, which is never written.")
table("FIRSTS", firsts, "For each size: the first code, where its byte is in SYMBOLS, and how many there are.")
table("PLACES", places, "")
table("COUNTS", counts, "")

names = {}
for i, (n, v) in enumerate(rows):
    names.setdefault(n, []).append((v, i))
print("// The place of a name in the static table, or -1.\nfn place_of(name: String) -> Int {\n  match name {")
for n, all in names.items():
    print(f"    {quoted(n)} -> {all[0][1]}")
print("    _ -> -1\n  }\n}\n")
print("// The place of a name with this value, or -1.\nfn place_with(name: String, value: String) -> Int {\n  match name {")
for n, all in names.items():
    if len(all) == 1:
        print(f"    {quoted(n)} -> value == {quoted(all[0][0])} ? {all[0][1]} : -1")
    else:
        print(f"    {quoted(n)} -> match value {{")
        for v, i in all:
            print(f"      {quoted(v)} -> {i}")
        print("      _ -> -1\n    }")
print("    _ -> -1\n  }\n}")
