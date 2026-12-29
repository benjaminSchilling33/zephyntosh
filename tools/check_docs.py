#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check the links in the repository's Markdown files.

  python3 -I tools/check_docs.py [--code-paths] [--orphans] [ROOT]

Checks every tracked or untracked (not ignored) *.md file below ROOT
(default: the repository root):

* relative links and images, [text](path) and ![alt](path), resolve to an
  existing file or directory (an optional #anchor is checked against the
  headings of a Markdown target);
* reference-style definitions, [name]: path, likewise;
* with --code-paths: code-span paths that name a doc or screenshot,
  `docs/....md` and `....png`, exist (relative to the file, then to ROOT;
  names of other repositories' files give false positives);
* with --orphans: PNGs under docs/screenshots/ that no Markdown file
  mentions are listed (not an error).

External links (http:, https:, mailto:) are not fetched. Exits 1 if
anything is broken. Standard library only.
"""

import argparse
import fnmatch
import os
import re
import subprocess
import sys

LINK_RE = re.compile(r"!?\[(?:[^\]\\]|\\.)*\]\(\s*<?([^)\s>]+)>?(?:\s+\"[^\"]*\")?\s*\)")
REFDEF_RE = re.compile(r"^\s{0,3}\[[^\]]+\]:\s*<?(\S+?)>?(?:\s+.*)?$")
CODE_PATH_RE = re.compile(r"`([A-Za-z0-9_./-]+\.(?:md|png))`")
FENCE_RE = re.compile(r"^\s*(```|~~~)")
HEADING_RE = re.compile(r"^#{1,6}\s+(.*?)\s*#*\s*$")
GLOB_RE = re.compile(r"[A-Za-z0-9_./-]*\*[A-Za-z0-9_.*-]*\.png")
EXTERNAL = ("http://", "https://", "mailto:", "ftp://")


def md_files(root):
    try:
        out = subprocess.run(
            ["git", "-C", root, "ls-files", "-co", "--exclude-standard", "*.md"],
            check=True, capture_output=True, text=True).stdout.split("\n")
        files = [os.path.join(root, f) for f in out if f]
    except (OSError, subprocess.CalledProcessError):
        files = []
        for d, dirs, names in os.walk(root):
            dirs[:] = [x for x in dirs if not x.startswith(".") and x != "build"]
            files += [os.path.join(d, n) for n in names if n.endswith(".md")]
    return sorted(f for f in files if os.path.isfile(f))


def slug(text):
    """GitHub-style heading anchor."""
    text = re.sub(r"`|\*|_(?=\w)|(?<=\w)_", "", text.strip().lower())
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)
    text = re.sub(r"[^\w\- ]", "", text)
    return text.replace(" ", "-")


_anchor_cache = {}


def anchors(path):
    if path not in _anchor_cache:
        found = set()
        counts = {}
        in_fence = False
        with open(path, encoding="utf-8") as f:
            for line in f:
                if FENCE_RE.match(line):
                    in_fence = not in_fence
                    continue
                m = None if in_fence else HEADING_RE.match(line)
                if m:
                    s = slug(m.group(1))
                    n = counts.get(s, 0)
                    counts[s] = n + 1
                    found.add(s if n == 0 else f"{s}-{n}")
        _anchor_cache[path] = found
    return _anchor_cache[path]


def scan(path, code_paths=False):
    """Yield (line number, kind, target) for each link in a Markdown file."""
    in_fence = False
    with open(path, encoding="utf-8") as f:
        for no, line in enumerate(f, 1):
            if FENCE_RE.match(line):
                in_fence = not in_fence
                continue
            if in_fence:
                continue
            for m in LINK_RE.finditer(line):
                yield no, "link", m.group(1)
            m = REFDEF_RE.match(line)
            if m:
                yield no, "link", m.group(1)
            if code_paths:
                for m in CODE_PATH_RE.finditer(line):
                    yield no, "code", m.group(1)


def check(root, path, kind, target):
    """Return an error string or None."""
    if target.startswith(EXTERNAL):
        return None
    base, _, frag = target.partition("#")
    here = os.path.dirname(path)
    if not base:
        dest = path
    elif kind == "code":
        # `docs/x.md` is usually written relative to the repository root.
        cands = [os.path.join(here, base), os.path.join(root, base)]
        if "/" not in base:
            # a bare file name: accept it anywhere next to the doc's images
            cands += [os.path.join(here, "screenshots", base),
                      os.path.join(root, "docs", base),
                      os.path.join(root, "docs", "screenshots", base)]
        dest = next((c for c in cands if os.path.exists(c)), None)
        if dest is None:
            if "*" in base or "<" in base:
                return None
            return f"missing file `{base}`"
        return None
    else:
        if base.startswith("/"):
            return f"absolute path {target}"
        dest = os.path.normpath(os.path.join(here, base))
        if not os.path.exists(dest):
            return f"missing {target}"
    if frag and dest.endswith(".md") and os.path.isfile(dest):
        if frag not in anchors(dest):
            return f"missing anchor #{frag} in {os.path.relpath(dest, root)}"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("root", nargs="?",
                    default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--code-paths", action="store_true",
                    help="also check `path.md` / `name.png` in code spans")
    ap.add_argument("--orphans", action="store_true",
                    help="list docs/screenshots/*.png that no Markdown file mentions")
    args = ap.parse_args()
    root = os.path.abspath(args.root)

    files = md_files(root)
    errors = 0
    nlinks = 0
    text_all = ""
    for path in files:
        with open(path, encoding="utf-8") as f:
            text_all += f.read()
        for no, kind, target in scan(path, args.code_paths):
            nlinks += 1
            err = check(root, path, kind, target)
            if err:
                errors += 1
                print(f"{os.path.relpath(path, root)}:{no}: {err}")

    if args.orphans:
        shots = os.path.join(root, "docs", "screenshots")
        # `docs/screenshots/e2e-*.png` style mentions count; bare `*.png`
        # or globs for other directories do not.
        globs = [os.path.basename(g) for g in GLOB_RE.findall(text_all)
                 if os.path.dirname(g) in ("", "screenshots", "docs/screenshots")
                 and not os.path.basename(g).startswith("*")]
        for name in sorted(os.listdir(shots)) if os.path.isdir(shots) else []:
            if not name.endswith(".png") or name in text_all:
                continue
            if not any(fnmatch.fnmatchcase(name, g) for g in globs):
                print(f"orphan: docs/screenshots/{name}")

    print(f"check_docs: {len(files)} files, {nlinks} links, {errors} broken")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
