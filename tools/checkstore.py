#!/usr/bin/env python3
"""checkstore.py – checks the texts in appstore/STORE.md against Apple's limits.

The number in a heading such as "### Subtitle (30)" is the limit; the text is the
code block below it. Also looks for ids that differ from the app's source code.
"""
import re
import sys

store = open("appstore/STORE.md", encoding="utf-8").read()
shop = open("ios/mC64/Shop.swift", encoding="utf-8").read()
bad = 0
for title, limit, text in re.findall(r"^### ([^\n]+?) \((\d+)\)\n+```\n(.*?)\n```", store, re.S | re.M):
    # Apple counts keywords in bytes, everything else in characters
    size = len(text.encode()) if limit == "100" else len(text)
    ok = size <= int(limit)
    bad += not ok
    print(f"{title:28} {size:5} of {limit:>4}  {'ok' if ok else 'TOO LONG'}")
notes = re.search(r"Notes:\n+```\n(.*?)\n```", store, re.S)[1]
print(f"{'Review notes':28} {len(notes):5} of 4000  {'ok' if len(notes) <= 4000 else 'TOO LONG'}")
bad += len(notes) > 4000
for row, limit in (("Name", 35), ("Description", 55)):
    for lang, a, b in re.findall(rf"^\| {row} \((\w+)\) \| (.+?) \| (.+?) \|$", store, re.M):
        for text in (a, b):
            ok = len(text) <= limit
            bad += not ok
            print(f"{'Purchase ' + row + ' ' + lang:28} {len(text):5} of {limit:>4}  {'ok' if ok else 'TOO LONG'}")
for ident in re.findall(r'static let \w+ID = "(.+?)"', shop):
    if f"`{ident}`" not in store:
        bad += 1
        print(f"{ident}: not in STORE.md")
sys.exit(bad != 0)
