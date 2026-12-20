#!/usr/bin/env python3
"""Read a complete log and print only a compact summary:

  - the last 30..100 lines (default 80, --tail N)
  - grep hits for: PANIC | data abort | Failed | SWEET STAGE | SWEET HB |
    display on | backboardd | SpringBoard | SWEET KEYS | SWEET HID | swap

Usage: summarize_log.py [--tail N] [--grep-max M] [FILE|-]
"""
import re
import sys

KEYWORDS = [
    "PANIC", "data abort", "Failed", "SWEET STAGE", "SWEET HB", "display on",
    "backboardd", "SpringBoard", "SWEET KEYS", "SWEET HID", "swap",
]
PAT = re.compile("|".join(re.escape(k) for k in KEYWORDS))


def main():
    tail = 80
    grep_max = 60
    path = None
    a = sys.argv[1:]
    i = 0
    while i < len(a):
        if a[i] == "--tail" and i + 1 < len(a):
            tail = max(30, min(100, int(a[i + 1])))
            i += 2
            continue
        if a[i] == "--grep-max" and i + 1 < len(a):
            grep_max = int(a[i + 1])
            i += 2
            continue
        path = a[i]
        i += 1
    if path in (None, "-"):
        text = sys.stdin.read()
        name = "<stdin>"
    else:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        name = path
    lines = text.splitlines()
    hits = [l.strip()[:200] for l in lines if PAT.search(l)]
    print("=== log %s: lines=%d bytes=%d hits=%d ===" % (name, len(lines), len(text), len(hits)))
    print("--- grep (first %d) ---" % min(len(hits), grep_max))
    for l in hits[:grep_max]:
        print(l)
    if len(hits) > grep_max:
        print("... (%d more grep hits in tail below)" % (len(hits) - grep_max))
    print("--- last %d lines ---" % tail)
    for l in lines[-tail:]:
        print(l[:200])


if __name__ == "__main__":
    main()
