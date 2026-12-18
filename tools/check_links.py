#!/usr/bin/env python3
"""Fails if a relative link or in-page anchor in any Markdown file points at something that doesn't exist."""
import os, re, sys

root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
link = re.compile(r"\]\(([^)\s]+)\)")
bad = 0

def slug(h):
    h = re.sub(r"[`*_]", "", h.strip().lower())
    h = re.sub(r"[^\w\- ]", "", h)
    return h.replace(" ", "-")

for dp, dn, fn in os.walk(root):
    dn[:] = [d for d in dn if d not in (".git", "build", "node_modules")]
    for f in fn:
        if not f.endswith(".md"):
            continue
        path = os.path.join(dp, f)
        text = open(path, encoding="utf-8").read()
        anchors = {slug(m.group(1)) for m in re.finditer(r"^#+\s+(.*)$", text, re.M)}
        for m in link.finditer(text):
            target = m.group(1)
            if target.startswith(("http://", "https://", "mailto:")):
                continue
            where = os.path.relpath(path, root)
            if target.startswith("#"):
                if target[1:] not in anchors:
                    print("%s: missing anchor %s" % (where, target)); bad += 1
                continue
            rel = target.split("#")[0]
            if not os.path.exists(os.path.normpath(os.path.join(dp, rel))):
                print("%s: broken link %s" % (where, target)); bad += 1
print("links ok" if not bad else "%d broken link(s)" % bad)
sys.exit(1 if bad else 0)
