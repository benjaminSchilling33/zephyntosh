#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""zwebproxy - text-mode web proxy for the zweb browser on a Macintosh Classic.

The Mac (Zephyr, 68000 @ 7.83 MHz, 1-bit 512x342 screen) cannot do TLS or
lay out HTML in useful time. This proxy fetches http/https pages, renders
them to pre-wrapped 7-bit ASCII text with numbered links and form fields,
and sends the result over a small line protocol (see docs/zweb.md):

  client -> proxy (one line each, ASCII, '\\n' terminated)
    HELLO zweb/1 <cols> <rows> <maxbytes> <maxlines> <sid|->
    GET <url>                 open a URL (about:start, about:help, ...)
    SEARCH <words>            web search (DuckDuckGo lite)
    LINK <pid> <n>            follow link / activate form field n of page pid
    SET <pid> <n> <value>     set form field n (single text field: submits)
    PAGE <pid>                send a cached page again (history back)
    RELOAD <pid>              fetch the page's URL again
    QUIT
  proxy -> client
    OK <sid> zwebproxy/<version>             answer to HELLO
    P <pid> <nlines> <nlinks> <nbytes> <status>
    U <final url>
    T <title>
    <nlines lines, nbytes bytes in total including the '\\n's>
    A <pid> <n>  + 2 lines: prompt label, current value   (field input)
    M <message>                               (short note for the status line)
    X <error>                                 (protocol error, page expired)

Rendered lines are 0x20..0x7e only, at most <cols> characters, except that
a line may start with \\x01 = heading (the Mac draws it in inverse video).

Sessions (history cache, form state, cookies) survive reconnects: the Mac
passes its session id in HELLO. Only private/LAN/loopback clients may
connect; destinations on loopback/private/link-local addresses are refused
unless allowed with --allow-dest (no SSRF into the PC's local services).
Standard library only.
"""

import argparse
import asyncio
import codecs
import collections
import gzip
import http.client
import http.cookiejar
import ipaddress
import itertools
import logging
import os
import re
import secrets
import socket
import sys
import threading
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
import zlib
from html.parser import HTMLParser

VERSION = "0.1"
DEFAULT_PORT = 8023
DEFAULT_UA = ("Mozilla/5.0 (compatible; zweb/%s; text browser proxy for a Macintosh Classic) "
              "Lynx/2.9.0" % VERSION)
SEARCH_URL = "https://lite.duckduckgo.com/lite/?q="

DEFAULT_ALLOW_CLIENTS = [
    "127.0.0.0/8", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16",
    "169.254.0.0/16", "::1/128", "fe80::/10", "fc00::/7",
]

log = logging.getLogger("zwebproxy")

# ------------------------------------------------------------- to ASCII ---
# Same idea as macterm's table, extended for web text.
ASCII_MAP = {
    "‘": "'", "’": "'", "‚": "'", "‛": "'", "′": "'",
    "“": '"', "”": '"', "„": '"', "«": '"', "»": '"', "″": '"',
    "‹": "<", "›": ">",
    "‐": "-", "‑": "-", "‒": "-", "–": "-", "—": "--",
    "―": "--", "−": "-", "…": "...", "•": "*", "·": "*",
    "●": "*", "○": "o", "▪": "*", "‣": ">", "⁃": "-",
    "→": "->", "←": "<-", "↑": "^", "↓": "v", "⇒": "=>",
    "↔": "<->", "✓": "[x]", "✔": "[x]", "✗": "[ ]", "✘": "[ ]",
    "✅": "[x]", "❌": "[!]", "⚠": "(!)", "▲": "^", "▼": "v",
    "▶": ">", "◀": "<", "★": "*", "☆": "*",
    "​": "", "‌": "", "‍": "", "️": "", "­": "", "⁠": "",
    "﻿": "", "‎": "", "‏": "",
    "×": "x", "≤": "<=", "≥": ">=", "≠": "!=", "≈": "~=",
    "±": "+/-", "°": " deg", "©": "(c)", "®": "(R)", "™": "(TM)",
    "€": "EUR", "£": "GBP", "¥": "JPY", "¢": "c", "§": "S.",
    "¶": "P.", "ß": "ss", "æ": "ae", "Æ": "AE", "œ": "oe",
    "Œ": "OE", "ø": "o", "Ø": "O", "ł": "l", "Ł": "L",
    "ð": "d", "Ð": "D", "þ": "th", "Þ": "Th", "đ": "d",
    "¼": "1/4", "½": "1/2", "¾": "3/4", "¹": "1", "²": "2",
    "³": "3", "¿": "?", "¡": "!", "µ": "u", "÷": "/",
    " ": " ", " ": " ", " ": " ", " ": " ", " ": " ",
    "　": " ", "\t": " ", "\u2044": "/", "\u2215": "/",
}
NBSP = " "  # kept until wrapping (non-breaking), then becomes a space
NBSP_LIKE = "   "


def to_ascii(s):
    """Map text to printable 7-bit ASCII (NBSP is kept, see NBSP)."""
    if s.isascii() and s.isprintable():
        return s
    out = []
    unk = False  # collapse runs of unmappable letters (CJK, ...) into one '?'
    for ch in s:
        o = ord(ch)
        if 32 <= o < 127 or ch == "\n":
            out.append(ch)
        elif ch in NBSP_LIKE:
            out.append(NBSP)
        elif ch in ASCII_MAP:
            out.append(ASCII_MAP[ch])
        elif o < 32 or 127 <= o < 160:
            if ch in "\r\f\v":
                out.append(" ")
        elif 0x2500 <= o <= 0x257F:  # box drawing
            name = unicodedata.name(ch, "")
            out.append("|" if "VERTICAL" in name and "HORIZONTAL" not in name
                       else "-" if "HORIZONTAL" in name and "VERTICAL" not in name else "+")
        else:
            d = unicodedata.normalize("NFKD", ch).replace("\u2044", "/")
            d = d.encode("ascii", "ignore").decode()
            if d and d.isprintable():
                out.append(d)
                unk = False
            elif unicodedata.category(ch)[0] in "SM" or unicodedata.category(ch) in ("Cf", "Co"):
                continue  # emoji, symbols, combining marks: drop
            elif not unk:
                out.append("?")
                unk = True
            continue
        unk = False
    return "".join(out)


def wrap_words(text, width):
    """Greedy word wrap on spaces (NBSP does not break); long words are cut."""
    lines, cur = [], ""
    for w in text.split(" "):
        if not w:
            continue
        while len(w) > width:
            if cur:
                lines.append(cur)
                cur = ""
            lines.append(w[:width])
            w = w[width:]
        if not cur:
            cur = w
        elif len(cur) + 1 + len(w) <= width:
            cur += " " + w
        else:
            lines.append(cur)
            cur = w
    if cur:
        lines.append(cur)
    return lines


# ------------------------------------------------------------------ DOM ---
VOID = {"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta",
        "param", "source", "track", "wbr", "keygen"}
RAW_SKIP = {"script", "style", "template", "head", "svg", "math", "object", "embed",
            "canvas", "map", "datalist", "noembed", "noframes", "dialog", "button-template"}
# start tags that close an open <p>
P_CLOSERS = {"address", "article", "aside", "blockquote", "center", "details", "dialog",
             "dir", "div", "dl", "fieldset", "figcaption", "figure", "footer", "form",
             "h1", "h2", "h3", "h4", "h5", "h6", "header", "hgroup", "hr", "main",
             "menu", "nav", "ol", "p", "pre", "section", "summary", "table", "ul", "li",
             "dd", "dt", "listing", "plaintext", "xmp"}
SCOPE = {"table", "td", "th", "caption", "html", "body", "button", "object", "marquee",
         "template"}
LIST_SCOPE = SCOPE | {"ol", "ul", "menu", "dir"}
HEADINGS = {"h1", "h2", "h3", "h4", "h5", "h6"}
BLOCK = {"address", "article", "aside", "blockquote", "center", "details", "div", "dl",
         "dt", "dd", "fieldset", "figcaption", "figure", "footer", "form", "header",
         "hgroup", "hr", "li", "main", "menu", "dir", "nav", "ol", "p", "pre", "section",
         "summary", "table", "ul", "body", "html", "legend", "caption", "listing", "xmp",
         "plaintext", "tr", "td", "th", "tbody", "thead", "tfoot", "option", "optgroup",
         "frameset", "frame", "noscript", "search"} | HEADINGS
# class names of noise (edit links, navigation boxes, skip links)
NOISE_CLASSES = {"mw-editsection", "navbox", "navbox-styles", "mw-jump-link", "noprint",
                 "vector-header-container", "vector-main-menu-landmark", "vector-page-toolbar",
                 "vector-column-start", "vector-sticky-header", "mw-portlet", "catlinks",
                 "vector-dropdown", "printfooter", "mw-indicators", "sr-only",
                 "visually-hidden", "screen-reader-text", "skip-link", "visuallyhidden",
                 "hidden", "d-none", "mw-hidden-catlinks", "vector-toc-landmark",
                 "vector-settings", "mw-cite-backlink", "metadata", "sistersitebox",
                 "vector-body-before-content", "vector-menu-content"}


class El:
    __slots__ = ("tag", "attrs", "children", "parent", "num")

    def __init__(self, tag, attrs=None, parent=None):
        self.tag = tag
        self.attrs = attrs or {}
        self.children = []
        self.parent = parent
        self.num = 0

    def get(self, k, d=""):
        v = self.attrs.get(k)
        return d if v is None else v

    def text(self):
        out = []

        def rec(n):
            for c in n.children:
                if isinstance(c, str):
                    out.append(c)
                elif c.tag not in RAW_SKIP:
                    rec(c)
        rec(self)
        return "".join(out)

    def iter(self):
        yield self
        for c in self.children:
            if isinstance(c, El):
                yield from c.iter()

    def __repr__(self):
        return f"<{self.tag} {len(self.children)}>"


class TreeBuilder(HTMLParser):
    """Tolerant HTML -> El tree (implicit end tags, misnesting ignored)."""

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.root = El("#root")
        self.stack = [self.root]

    @property
    def top(self):
        return self.stack[-1]

    def _find(self, tag, boundary):
        for i in range(len(self.stack) - 1, 0, -1):
            t = self.stack[i].tag
            if t == tag:
                return i
            if t in boundary:
                return None
        return None

    def _close_to(self, i):
        del self.stack[i:]

    def handle_starttag(self, tag, attrs):
        a = {}
        for k, v in attrs:
            if k not in a:
                a[k] = v if v is not None else ""
        if self.top.tag in ("title", "textarea"):
            return
        if tag in P_CLOSERS:
            i = self._find("p", SCOPE)
            if i is not None:
                self._close_to(i)
        if tag == "li":
            i = self._find("li", LIST_SCOPE)
            if i is not None:
                self._close_to(i)
        elif tag in ("dt", "dd"):
            for t in ("dt", "dd"):
                i = self._find(t, SCOPE | {"dl"})
                if i is not None:
                    self._close_to(i)
        elif tag in ("td", "th"):
            i = self._find("td", {"tr", "table"})
            if i is None:
                i = self._find("th", {"tr", "table"})
            if i is not None:
                self._close_to(i)
            if self.top.tag in ("table", "tbody", "thead", "tfoot"):
                self._push("tr", {})
        elif tag == "tr":
            i = self._find("tr", {"table"})
            if i is not None:
                self._close_to(i)
        elif tag in ("thead", "tbody", "tfoot"):
            for t in ("thead", "tbody", "tfoot"):
                i = self._find(t, {"table"})
                if i is not None:
                    self._close_to(i)
        elif tag in ("option", "optgroup"):
            i = self._find("option", {"select", "datalist"})
            if i is not None:
                self._close_to(i)
        elif tag in HEADINGS and self.top.tag in HEADINGS:
            self.stack.pop()
        elif tag == "a":
            i = self._find("a", SCOPE)
            if i is not None:
                self._close_to(i)
        elif tag == "form" and self._find("form", set()) is not None:
            return  # nested forms are ignored, like browsers do
        if tag in VOID:
            self.top.children.append(El(tag, a, self.top))
            return
        self._push(tag, a)

    def _push(self, tag, a):
        el = El(tag, a, self.top)
        self.top.children.append(el)
        self.stack.append(el)

    def handle_startendtag(self, tag, attrs):
        self.handle_starttag(tag, attrs)
        if tag not in VOID and self.top.tag == tag:
            self.stack.pop()

    def handle_endtag(self, tag):
        if tag == "br":
            self.top.children.append(El("br", {}, self.top))
            return
        if tag == "p" and self._find("p", SCOPE) is None:
            return
        boundary = set() if tag in SCOPE else SCOPE
        if tag in ("li",):
            boundary = LIST_SCOPE
        i = self._find(tag, boundary)
        if i is not None:
            self._close_to(i)

    def handle_data(self, data):
        t = self.top
        if t.children and isinstance(t.children[-1], str):
            t.children[-1] += data
        else:
            t.children.append(data)


def parse_html(text):
    tb = TreeBuilder()
    try:
        tb.feed(text)
        tb.close()
    except Exception as e:  # html.parser is tolerant; be safe anyway
        log.warning("parse error: %s", e)
    return tb.root


# ------------------------------------------------------------- renderer ---
class Form:
    def __init__(self, action, method, enctype):
        self.action = action
        self.method = method
        self.enctype = enctype
        self.fields = []


class Field:
    """A form control. kind: text password hidden checkbox radio submit select textarea."""

    def __init__(self, form, kind, name, value, label=""):
        self.form = form
        self.kind = kind
        self.name = name
        self.value = value
        self.checked = False
        self.options = []  # (value, text, selected) for select
        self.label = label
        self.size = 20


class Link:
    def __init__(self, url, text=""):
        self.url = url
        self.text = text


def is_hidden(el):
    a = el.attrs
    if "hidden" in a:
        return True
    if a.get("aria-hidden") == "true" and el.tag not in ("body", "html"):
        return True
    st = a.get("style")
    if st:
        s = st.replace(" ", "").lower()
        if "display:none" in s or "visibility:hidden" in s:
            return True
    c = a.get("class")
    if c and NOISE_CLASSES.intersection(c.split()):
        return True
    if el.tag == "input" and (a.get("type") or "").lower() == "hidden":
        return True
    return False


TEXT_INPUTS = {"text", "search", "email", "url", "tel", "number", "password", "",
               "date", "time", "datetime-local", "month", "week", "color", "range"}


class Renderer:
    """Renders an El tree to lines of at most `width` columns."""

    def __init__(self, root, base_url, width, headings=True):
        self.root = root
        self.base = base_url
        self.width = max(20, width)
        self.headings = headings
        self.links = []     # index n-1 -> Link or Field
        self.forms = []
        self.title = ""
        self.refresh = None

    # --- pre-pass: base URL, title, numbering of links and fields ---
    def prepare(self):
        based = False
        for el in self.root.iter():
            if el.tag == "base" and el.get("href") and not based:
                based = True
                self.base = urllib.parse.urljoin(self.base, el.get("href").strip())
            elif el.tag == "title" and not self.title:
                self.title = " ".join(to_ascii(el.text()).split())
            elif el.tag == "meta" and el.get("http-equiv").lower() == "refresh":
                m = re.search(r"url\s*=\s*['\"]?([^'\";]+)", el.get("content"), re.I)
                if m:
                    self.refresh = urllib.parse.urljoin(self.base, m.group(1).strip())
        self._number(self.root, None)
        if not self.title:
            for el in self.root.iter():
                if el.tag in ("h1", "h2"):
                    self.title = " ".join(to_ascii(el.text()).split())
                    break

    def abs_url(self, href):
        href = href.strip().replace("\n", "").replace("\r", "").replace("\t", "")
        try:
            return urllib.parse.urljoin(self.base, href)
        except ValueError:
            return None

    def _number(self, el, form):
        for c in el.children:
            if not isinstance(c, El):
                continue
            t = c.tag
            if t in RAW_SKIP and t != "head":
                continue
            if t == "head":
                continue
            if t == "form":
                f = Form(self.abs_url(c.get("action")) or self.base,
                         (c.get("method") or "get").lower(),
                         (c.get("enctype") or "").lower())
                self.forms.append(f)
                self._collect_hidden(c, f)
                self._number(c, f)
                continue
            if is_hidden(c):
                continue
            if t == "a" and c.get("href"):
                href = c.get("href").strip()
                url = self.abs_url(href)
                if (url and not href.startswith("#") and
                        urllib.parse.urlsplit(url).scheme in ("http", "https", "about")):
                    if urllib.parse.urldefrag(url)[0] == urllib.parse.urldefrag(self.base)[0] \
                            and "#" in href and not href.split("#")[0].strip():
                        pass
                    else:
                        url = unwrap_redirector(url)
                        self.links.append(Link(url))
                        c.num = len(self.links)
            elif t in ("iframe", "frame") and c.get("src"):
                url = self.abs_url(c.get("src"))
                if url and urllib.parse.urlsplit(url).scheme in ("http", "https"):
                    self.links.append(Link(url))
                    c.num = len(self.links)
            elif t in ("input", "select", "textarea", "button"):
                fld = self._field(c, form)
                if fld:
                    self.links.append(fld)
                    c.num = len(self.links)
            self._number(c, form)

    def _collect_hidden(self, form_el, f):
        for el in form_el.iter():
            if el.tag == "input" and (el.get("type") or "").lower() == "hidden" and el.get("name"):
                f.fields.append(Field(f, "hidden", el.get("name"), el.get("value")))

    def _orphan_form(self):
        f = Form(self.base, "get", "")
        self.forms.append(f)
        return f

    def _field(self, el, form):
        t = el.tag
        if form is None:
            form = self._orphan_form()
        name = el.get("name")
        if t == "input":
            typ = (el.get("type") or "text").lower()
            if typ == "hidden":
                return None
            if typ in ("submit", "image", "button", "reset"):
                if typ in ("button", "reset"):
                    return None
                f = Field(form, "submit", name, el.get("value") or el.get("alt") or "Submit")
            elif typ in ("checkbox", "radio"):
                f = Field(form, typ, name, el.get("value") or "on")
                f.checked = "checked" in el.attrs
            elif typ == "file":
                return None
            else:
                f = Field(form, "password" if typ == "password" else "text", name, el.get("value"))
                try:
                    f.size = max(4, min(30, int(el.get("size") or 20)))
                except ValueError:
                    pass
            f.label = el.get("placeholder") or el.get("aria-label") or el.get("title") or name or ""
        elif t == "textarea":
            f = Field(form, "textarea", name, el.text())
            f.label = el.get("placeholder") or name or ""
        elif t == "select":
            f = Field(form, "select", name, "")
            for o in el.iter():
                if o.tag == "option":
                    txt = " ".join(to_ascii(o.text()).split())
                    val = o.attrs.get("value")
                    f.options.append([txt if val is None else val, txt, "selected" in o.attrs])
            if f.options and not any(o[2] for o in f.options):
                f.options[0][2] = True
            f.label = el.get("aria-label") or name or ""
        else:  # button
            typ = (el.get("type") or "submit").lower()
            if typ != "submit":
                return None
            f = Field(form, "submit", name, el.get("value"))
            f.label = " ".join(to_ascii(el.text()).split()) or "Submit"
            if not f.value and not name:
                f.value = ""
        form.fields.append(f)
        return f

    # --- rendering ---
    def render(self):
        self.prepare()
        fl = Flow(self, self.width)
        if self.refresh:
            self.links.append(Link(self.refresh))
            fl.add_text("Refresh to: ")
            fl.add_raw("[%d]" % len(self.links))
            fl.add_text(self.refresh)
            fl.flush()
            fl.blank()
        fl.walk(self.root)
        fl.flush()
        return tidy(fl.out)

    def field_text(self, el, f):
        n = el.num
        if f.kind in ("text", "password"):
            v = f.value or ""
            if f.kind == "password":
                v = "*" * len(v)
            w = max(f.size, len(v[:30]))
            v = v[:30].ljust(w, "_")
            return "[%d:%s]" % (n, v)
        if f.kind == "textarea":
            v = " ".join(to_ascii(f.value or "").split())[:30]
            return "[%d:%s]" % (n, v.ljust(20, "_"))
        if f.kind == "checkbox":
            return "[%d:%s]" % (n, "X" if f.checked else " ")
        if f.kind == "radio":
            return "(%d:%s)" % (n, "*" if f.checked else " ")
        if f.kind == "select":
            sel = next((o[1] for o in f.options if o[2]), "")
            return "[%d:%s v]" % (n, sel[:30])
        if f.kind == "submit":
            return "[%d %s]" % (n, to_ascii(f.label or f.value or "Submit").strip()[:30])
        return "[%d]" % n


def tidy(lines):
    out = []
    for ln in lines:
        ln = ln.rstrip().replace(NBSP, " ")
        if not ln.strip() or ln == "\x01":
            if out and out[-1] != "":
                out.append("")
            continue
        out.append(ln)
    while out and out[-1] == "":
        out.pop()
    return out


class Flow:
    """Inline text collector + block output for one column of `width`."""

    def __init__(self, r, width):
        self.r = r
        self.width = max(8, width)
        self.out = []
        self.buf = []
        self.glue = False      # drop leading space of the next text (after "[12]")
        self.pre = 0
        self.need_blank = False

    # inline
    def add_text(self, s):
        if not s:
            return
        if self.pre:
            self.buf.append(to_ascii(s.expandtabs(8)))
            return
        s = to_ascii(s)
        s = re.sub(r"[ \n\r\t\f\v]+", " ", s)
        if self.glue or not self.buf or self.buf[-1].endswith((" ", "\n")):
            s = s.lstrip(" ")
            if not s:
                return
        self.glue = False
        self.buf.append(s)

    def add_raw(self, s, glue=True):
        self.buf.append(s)
        self.glue = glue

    def has_text(self):
        return any(b.strip() for b in self.buf)

    def blank(self):
        self.need_blank = True

    def emit(self, lines):
        lines = [ln for ln in lines]
        if not lines:
            return
        if self.need_blank and self.out and self.out[-1] != "":
            self.out.append("")
        self.need_blank = False
        self.out.extend(lines)

    def flush(self):
        if not self.buf:
            return
        text = "".join(self.buf)
        self.buf = []
        self.glue = False
        lines = []
        for seg in text.split("\n"):
            seg = seg.strip(" ")
            if seg:
                lines.extend(wrap_words(seg, self.width))
            elif lines:
                lines.append("")
        self.emit(lines)

    # walking
    def walk(self, el):
        for c in el.children:
            if isinstance(c, str):
                self.add_text(c)
            else:
                self.node(c)

    def sub(self, el, width):
        f = Flow(self.r, width)
        f.pre = self.pre
        f.walk(el)
        f.flush()
        return tidy(f.out)

    def node(self, el):
        t = el.tag
        if t in RAW_SKIP or t == "title":
            return
        if is_hidden(el):
            return
        if t == "br":
            self.buf.append("\n")
            return
        if t == "wbr":
            return
        if t == "a" and el.num:
            self.add_raw("[%d]" % el.num)
            n0 = len(self.buf)
            self.walk(el)
            if not any(b.strip() for b in self.buf[n0:]):
                link = self.r.links[el.num - 1]
                label = el.get("title") or el.get("aria-label") or _url_label(link.url)
                self.add_text(label)
            return
        if t == "img":
            alt = " ".join(to_ascii(el.get("alt")).split())
            inlink = _in_link(el)
            if inlink:
                if alt:
                    self.add_text(alt)
            elif alt:
                self.add_raw(" [IMG %s] " % alt[:60], glue=False)
            return
        if t in ("input", "select", "textarea", "button"):
            if el.num:
                f = self.r.links[el.num - 1]
                self.add_raw(" " + self.r.field_text(el, f) + " ", glue=False)
            return
        if t in ("iframe", "frame"):
            if el.num:
                self.add_raw(" [%d]IFRAME " % el.num, glue=False)
            return
        if t in ("video", "audio"):
            self.add_raw(" [%s] " % t.upper(), glue=False)
            return
        if t in ("sup",):
            self.walk(el)
            return
        if t == "hr":
            self.flush()
            self.blank()
            self.emit(["-" * min(self.width, 40)])
            self.blank()
            return
        if t not in BLOCK:
            self.walk(el)  # inline: span, b, i, em, code, font, label, ...
            return
        # ---- blocks ----
        self.flush()
        if t in HEADINGS:
            lines = self.sub(el, self.width - 1)
            if lines:
                self.blank()
                if self.r.headings:
                    lines = ["\x01" + ln for ln in lines if ln]
                elif t in ("h1", "h2"):
                    lines = lines + [("=" if t == "h1" else "-") * min(self.width, max(map(len, lines)))]
                self.emit(lines)
                self.blank()
            return
        if t in ("p", "blockquote", "pre", "listing", "xmp", "plaintext", "figure",
                 "fieldset", "details", "address") or t == "table":
            self.blank()
        if t == "pre" or t in ("listing", "xmp", "plaintext"):
            self.emit(self.pre_lines(el))
            self.blank()
            return
        if t == "table":
            self.emit(self.table(el))
            self.blank()
            return
        if t in ("ul", "ol", "menu", "dir"):
            if not _in_list(el):
                self.blank()
            self.list(el)
            if not _in_list(el):
                self.blank()
            return
        if t == "li":  # li outside a list
            lines = self.sub(el, self.width - 2)
            self.emit(_prefix(lines, "* ", "  "))
            return
        if t == "blockquote":
            lines = self.sub(el, self.width - 2)
            self.emit(_prefix(lines, "| ", "| "))
            self.blank()
            return
        if t == "dd":
            lines = self.sub(el, self.width - 4)
            self.emit(_prefix(lines, "    ", "    "))
            return
        if t == "dl":
            self.blank()
            self.walk(el)
            self.flush()
            self.blank()
            return
        if t in ("select",):
            return
        self.walk(el)
        self.flush()
        if t in ("p", "figure", "fieldset", "details", "address", "form"):
            self.blank()

    def list(self, el):
        ordered = el.tag == "ol"
        try:
            n = int(el.get("start") or 1)
        except ValueError:
            n = 1
        depth = _list_depth(el)
        bullet = "*-+o"[depth % 4]
        for c in el.children:
            if isinstance(c, str):
                if c.strip():
                    self.add_text(c)
                continue
            if c.tag != "li":
                self.node(c)
                continue
            if is_hidden(c):
                continue
            self.flush()
            mark = ("%d." % n if ordered else bullet) + " "
            if "value" in c.attrs:
                try:
                    n = int(c.get("value"))
                    mark = "%d. " % n
                except ValueError:
                    pass
            n += 1
            lines = self.sub(c, self.width - len(mark))
            if not lines:
                continue
            self.emit(_prefix(lines, mark, " " * len(mark)))

    def pre_lines(self, el):
        f = Flow(self.r, self.width)
        f.pre = 1
        f.walk(el)
        text = "".join(f.buf).expandtabs(8)
        text = text.lstrip("\n")
        lines = []
        for ln in text.split("\n"):
            ln = ln.rstrip()
            while len(ln) > self.width:
                lines.append(ln[:self.width])
                ln = ln[self.width:]
            lines.append(ln)
        while lines and not lines[-1]:
            lines.pop()
        return [ln if ln.strip() else " " for ln in lines]  # keep blank lines inside pre

    def table(self, el):
        rows = []
        caption = None

        def collect(n):
            for c in n.children:
                if isinstance(c, str) or is_hidden(c):
                    continue
                if c.tag == "tr":
                    cells = [x for x in c.children if isinstance(x, El) and x.tag in ("td", "th")
                             and not is_hidden(x)]
                    if cells:
                        rows.append(cells)
                elif c.tag in ("thead", "tbody", "tfoot"):
                    collect(c)
                elif c.tag == "caption":
                    nonlocal caption
                    caption = c
        collect(el)
        out = []
        if caption is not None:
            out.extend(self.sub(caption, self.width))
        if not rows:
            return out
        ncols = max(len(r) for r in rows)
        if ncols == 1:
            for r in rows:
                out.extend(self.sub(r[0], self.width))
            return out
        sep = 2
        big = 10000
        nat = [0] * ncols
        mins = [0] * ncols
        rendered = []
        for r in rows:
            rr = []
            for i, c in enumerate(r):
                lines = self.sub(c, big)
                rr.append(lines)
                w = max((len(x) for x in lines), default=0)
                nat[i] = max(nat[i], w)
                mw = max((len(wd) for x in lines for wd in x.split()), default=0)
                mins[i] = max(mins[i], min(mw, 30))
            rendered.append(rr)
        total = sum(nat) + sep * (ncols - 1)
        avail = self.width
        if total <= avail:
            widths = nat
        elif sum(mins) + sep * (ncols - 1) <= avail and ncols <= 6:
            spare = avail - sep * (ncols - 1) - sum(mins)
            extra = [max(0, nat[i] - mins[i]) for i in range(ncols)]
            te = sum(extra) or 1
            widths = [mins[i] + extra[i] * spare // te for i in range(ncols)]
        else:
            return out + self.linear_table(rows)
        has_th = any(c.tag == "th" for c in rows[0])
        for ri, r in enumerate(rows):
            cols = []
            for i, c in enumerate(r):
                w = widths[i]
                if c is None:
                    cols.append([])
                    continue
                lines = rendered[ri][i] if nat[i] <= w else self.sub(c, max(1, w))
                cols.append([ln[:w] for ln in lines])
            h = max((len(c) for c in cols), default=0)
            for k in range(h):
                parts = []
                for i in range(ncols):
                    w = widths[i]
                    cell = cols[i] if i < len(cols) else []
                    parts.append((cell[k] if k < len(cell) else "").ljust(w))
                out.append((" " * sep).join(parts).rstrip())
            if ri == 0 and has_th and len(rows) > 1:
                out.append((" " * sep).join("-" * w for w in widths).rstrip())
        return out

    def linear_table(self, rows):
        """Too wide for a grid: each row as 'a | b | c', long cells as blocks."""
        out = []
        for r in rows:
            cells = [self.sub(c, self.width) for c in r]
            cells = [c for c in cells if c]
            if not cells:
                continue
            if all(len(c) == 1 for c in cells):
                text = " | ".join(c[0] for c in cells)
                out.extend(wrap_words(text.replace("  ", " "), self.width)
                           if len(text) > self.width else [text])
            else:
                for c in cells:
                    out.extend(c)
            if any(len(c) > 1 for c in cells):
                out.append("")
        return out


def _prefix(lines, first, rest):
    out = []
    for i, ln in enumerate(lines):
        p = first if i == 0 else rest
        if ln.startswith("\x01"):
            out.append("\x01" + p + ln[1:])
        else:
            out.append(p + ln if ln else "")
    return out


def _in_link(el):
    p = el.parent
    while p is not None:
        if p.tag == "a" and p.num:
            return True
        p = p.parent
    return False


def _in_list(el):
    p = el.parent
    while p is not None:
        if p.tag == "li":
            return True
        p = p.parent
    return False


def _list_depth(el):
    d, p = 0, el.parent
    while p is not None:
        if p.tag in ("ul", "ol", "menu", "dir"):
            d += 1
        p = p.parent
    return d


def _url_label(url):
    p = urllib.parse.urlsplit(url)
    tail = p.path.rstrip("/").rsplit("/", 1)[-1]
    return urllib.parse.unquote(tail) or p.netloc or url


def unwrap_redirector(url):
    """DuckDuckGo result links go through //duckduckgo.com/l/?uddg=<url>."""
    p = urllib.parse.urlsplit(url)
    if p.netloc.endswith("duckduckgo.com") and p.path == "/l/":
        q = urllib.parse.parse_qs(p.query)
        if q.get("uddg"):
            return q["uddg"][0]
    return url


def render_html(html, base_url, width, headings=True):
    r = Renderer(parse_html(html), base_url, width, headings)
    lines = r.render()
    return r, lines


def render_text(text, width):
    lines = []
    for ln in to_ascii(text).expandtabs(8).split("\n"):
        ln = ln.rstrip().replace(NBSP, " ")
        while len(ln) > width:
            lines.append(ln[:width])
            ln = ln[width:]
        lines.append(ln)
    return lines


# --------------------------------------------------------------- fetch ---
class Blocked(Exception):
    pass


class FetchError(Exception):
    pass


class DestPolicy:
    """Which destination addresses the proxy may connect to."""

    def __init__(self, allow=()):
        self.allow = [ipaddress.ip_network(c, strict=False) for c in allow]

    def ok(self, ip):
        a = ipaddress.ip_address(ip.split("%")[0])
        if a.version == 6 and a.ipv4_mapped:
            a = a.ipv4_mapped
        if any(a in n for n in self.allow if n.version == a.version):
            return True
        return a.is_global and not a.is_multicast


def safe_create_connection(policy):
    def create(address, timeout=socket._GLOBAL_DEFAULT_TIMEOUT, source_address=None, **kw):
        host, port = address[0], address[1]
        infos = socket.getaddrinfo(host, port, 0, socket.SOCK_STREAM)
        err = None
        allowed = [i for i in infos if policy.ok(i[4][0])]
        if not allowed:
            raise Blocked("destination %s (%s) is a local/private address" %
                          (host, infos[0][4][0] if infos else "?"))
        for fam, typ, proto, _, sa in allowed:
            s = socket.socket(fam, typ, proto)
            try:
                if timeout is not socket._GLOBAL_DEFAULT_TIMEOUT:
                    s.settimeout(timeout)
                s.connect(sa)
                peer = s.getpeername()[0]
                if not policy.ok(peer):  # cannot happen, but check what we got
                    s.close()
                    raise Blocked("destination %s is a local/private address" % peer)
                return s
            except Blocked:
                raise
            except OSError as e:
                err = e
                s.close()
        raise err or OSError("cannot connect to %s" % host)
    return create


def make_handlers(policy):
    cc = safe_create_connection(policy)

    class SafeHTTPConnection(http.client.HTTPConnection):
        def __init__(self, *a, **kw):
            super().__init__(*a, **kw)
            self._create_connection = cc

    class SafeHTTPSConnection(http.client.HTTPSConnection):
        def __init__(self, *a, **kw):
            super().__init__(*a, **kw)
            self._create_connection = cc

    class SafeHTTPHandler(urllib.request.HTTPHandler):
        def http_open(self, req):
            return self.do_open(SafeHTTPConnection, req)

    class SafeHTTPSHandler(urllib.request.HTTPSHandler):
        def https_open(self, req):
            return self.do_open(SafeHTTPSConnection, req)

    class SafeRedirect(urllib.request.HTTPRedirectHandler):
        max_redirections = 8

        def redirect_request(self, req, fp, code, msg, headers, newurl):
            if urllib.parse.urlsplit(newurl).scheme not in ("http", "https"):
                raise Blocked("redirect to a non-http URL refused: %s" % newurl[:80])
            return super().redirect_request(req, fp, code, msg, headers, newurl)

    return [urllib.request.ProxyHandler({}), SafeHTTPHandler(), SafeHTTPSHandler(),
            SafeRedirect()]


class Response:
    def __init__(self, url, status, ctype, charset, body):
        self.url = url
        self.status = status
        self.ctype = ctype
        self.charset = charset
        self.body = body


class Fetcher:
    def __init__(self, policy, ua=DEFAULT_UA, timeout=20.0, max_bytes=2 * 1024 * 1024):
        self.policy = policy
        self.ua = ua
        self.timeout = timeout
        self.max_bytes = max_bytes

    def check_url(self, url):
        p = urllib.parse.urlsplit(url)
        if p.scheme not in ("http", "https"):
            raise Blocked("only http and https URLs are supported (not %r)" % (p.scheme or url[:20]))
        if not p.hostname:
            raise Blocked("no host in URL")
        return p

    def fetch(self, url, data=None, jar=None, referer=None):
        self.check_url(url)
        handlers = make_handlers(self.policy)
        if jar is not None:
            handlers.append(urllib.request.HTTPCookieProcessor(jar))
        opener = urllib.request.build_opener(*handlers)
        hdr = {"User-Agent": self.ua, "Accept": "text/html,text/plain;q=0.9,*/*;q=0.5",
               "Accept-Encoding": "gzip, deflate", "Accept-Language": "en,de;q=0.7,*;q=0.3"}
        if referer:
            hdr["Referer"] = referer
        req = urllib.request.Request(url, data=data, headers=hdr)
        if data is not None:
            req.add_header("Content-Type", "application/x-www-form-urlencoded")
        t0 = time.monotonic()
        try:
            resp = opener.open(req, timeout=self.timeout)
            status = resp.status
        except urllib.error.HTTPError as e:
            resp, status = e, e.code
        except Blocked:
            raise
        except urllib.error.URLError as e:
            if isinstance(e.reason, Blocked):
                raise e.reason
            raise FetchError(str(e.reason))
        except (OSError, http.client.HTTPException, ValueError) as e:
            raise FetchError(str(e) or e.__class__.__name__)
        try:
            raw = bytearray()
            while len(raw) <= self.max_bytes:
                if time.monotonic() - t0 > self.timeout * 2:
                    raise FetchError("timeout while reading")
                chunk = resp.read(65536)
                if not chunk:
                    break
                raw += chunk
            truncated = len(raw) > self.max_bytes
            raw = bytes(raw[:self.max_bytes])
            enc = (resp.headers.get("Content-Encoding") or "").lower().strip()
            body = decode_content(raw, enc, self.max_bytes, truncated)
            ctype = resp.headers.get_content_type() if resp.headers else "text/html"
            charset = resp.headers.get_content_charset() if resp.headers else None
            final = resp.geturl() if hasattr(resp, "geturl") else url
        except (OSError, http.client.HTTPException) as e:
            raise FetchError(str(e) or e.__class__.__name__)
        finally:
            resp.close()
        return Response(final, status, ctype, charset, body)


def decode_content(raw, enc, cap, truncated=False):
    if enc in ("gzip", "x-gzip", "deflate"):
        try:
            if enc == "deflate":
                try:
                    d = zlib.decompressobj()
                    out = d.decompress(raw, cap)
                except zlib.error:
                    d = zlib.decompressobj(-zlib.MAX_WBITS)
                    out = d.decompress(raw, cap)
            else:
                d = zlib.decompressobj(16 + zlib.MAX_WBITS)
                out = d.decompress(raw, cap)
            return out
        except zlib.error:
            if truncated:
                return b""
            raise FetchError("bad %s data" % enc)
    return raw


def sniff_charset(body, header_charset):
    if body.startswith(codecs.BOM_UTF8):
        return "utf-8-sig"
    if body.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE)):
        return "utf-16"
    cs = header_charset
    if not cs:
        head = body[:4096].decode("ascii", "replace")
        m = re.search(r"<meta[^>]+charset\s*=\s*['\"]?\s*([A-Za-z0-9_\-:.]+)", head, re.I)
        if m:
            cs = m.group(1)
    if cs:
        cs = cs.strip().lower()
        if cs in ("iso-8859-1", "latin1", "latin-1", "us-ascii", "ascii", "iso8859-1"):
            cs = "cp1252"  # what browsers do
        try:
            codecs.lookup(cs)
            return cs
        except LookupError:
            pass
    try:
        body.decode("utf-8")
        return "utf-8"
    except UnicodeDecodeError:
        return "cp1252"


def decode_body(body, header_charset):
    cs = sniff_charset(body, header_charset)
    return body.decode(cs, "replace")


# ------------------------------------------------------- built-in pages ---
START_PAGE = """<html><head><title>zweb start page</title></head><body>
<h1>zweb - the web on a Macintosh Classic</h1>
<p>Type a link number and Return to follow it. <b>G</b> opens a URL, <b>S</b> searches
the web, <b>Space</b>/<b>B</b> page down/up, <b>H</b> or Backspace goes back,
<b>Q</b> quits. <a href="about:help">All keys</a>.</p>
<form action="about:search"><p>Search the web: <input name="q" size="30">
<input type="submit" value="Search"></p></form>
<h2>Text-friendly sites</h2>
<ul>
<li><a href="https://en.wikipedia.org/wiki/Macintosh_Classic">Wikipedia: Macintosh Classic</a></li>
<li><a href="https://en.m.wikipedia.org/wiki/Special:Random">Wikipedia: random article</a></li>
<li><a href="https://lite.cnn.com/">CNN lite</a> - news in plain text</li>
<li><a href="https://text.npr.org/">NPR text</a> - news in plain text</li>
<li><a href="https://news.ycombinator.com/">Hacker News</a></li>
<li><a href="https://lite.duckduckgo.com/lite/">DuckDuckGo lite</a></li>
<li><a href="http://frogfind.com/">FrogFind</a> - a search engine for vintage computers</li>
<li><a href="https://68kmla.org/bb/">68kMLA forums</a></li>
<li><a href="https://www.zephyrproject.org/">The Zephyr Project</a></li>
<li><a href="http://info.cern.ch/hypertext/WWW/TheProject.html">The first web page (CERN, 1991)</a></li>
<li><a href="https://example.com/">example.com</a></li>
</ul>
<p>zwebproxy %(version)s renders pages to plain ASCII on the PC; the Mac only shows text.</p>
</body></html>"""

HELP_PAGE = """<html><head><title>zweb keys</title></head><body>
<h1>zweb keys</h1>
<pre>
Space, PgDn, Return  next page        B, PgUp     previous page
Down / Up            scroll one line   Home / End  top / end of page
12 Return            follow link [12] or edit form field [12]
H, Backspace         back in history   R           reload
G                    open a URL        S           web search
/                    find text         N           find next
U                    show the page URL Q, Esc, Cmd-Q  quit
</pre>
<p>In prompts: Return accepts, Esc cancels, Left/Right/Backspace edit,
Up/Down recall earlier entries.</p>
<p>Form fields: <b>[n:____]</b> text input, <b>[n Search]</b> button,
<b>[n:X]</b> checkbox, <b>(n:*)</b> radio button, <b>[n:choice v]</b> menu.
Select a text field by its number to type its value; a form with a single
text field is sent right away.</p>
<p><a href="about:start">Start page</a></p>
</body></html>"""


def slow_page():
    """about:slow: 200 lines the server sends in small pieces over ~12 s
    (end-to-end test of a connection lost in the middle of a page)."""
    rows = "".join("<li>Slow line %d of 200</li>" % i for i in range(1, 201))
    return ("<html><head><title>zweb slow page</title></head><body>"
            "<h1>Slow page</h1><ul>%s</ul><p>END OF SLOW PAGE</p></body></html>" % rows)


def test_page(n):
    """Deterministic pages for the end-to-end tests (about:test, about:test2)."""
    if n == 2:
        return """<html><head><title>zweb test page 2</title></head><body>
<h1>Second test page</h1><p>You followed a link. Go back with H.</p>
<p><a href="about:test">Back to test page 1</a></p></body></html>"""
    items = "".join("<li>List item number %d with some words to wrap around the screen "
                    "when the line is long enough to need it.</li>" % i for i in range(1, 41))
    return """<html><head><title>zweb test page</title></head><body>
<h1>zweb test page</h1>
<p>This page is built into zwebproxy. It has <a href="about:test2">a link to page two</a>,
<a href="about:start">the start page</a> and enough text to page down.
Café “quotes” — dashes &amp; entities &lt;ok&gt;.</p>
<h2>A list</h2><ol>%s</ol>
<h2>A table</h2>
<table><tr><th>Model</th><th>CPU</th><th>RAM</th></tr>
<tr><td>Macintosh Classic</td><td>68000 @ 7.83 MHz</td><td>4 MB</td></tr>
<tr><td>Macintosh SE</td><td>68000 @ 7.83 MHz</td><td>4 MB</td></tr></table>
<h2>Preformatted</h2><pre>
  +---------+
  |  zweb   |
  +---------+</pre>
<p>END OF TEST PAGE</p>
</body></html>""" % items


# ------------------------------------------------------------- sessions ---
class SlowLines(list):
    """A response the server sends slowly (about:slow, for the e2e test)."""


class Page:
    slow = False

    def __init__(self, pid, url, title, lines, links, status=200):
        self.pid = pid
        self.url = url
        self.title = title
        self.lines = lines
        self.links = links
        self.status = status
        self.at = time.time()


class Session:
    def __init__(self, sid, cols=84, rows=32, maxbytes=200000, maxlines=6000):
        self.sid = sid
        self.cols = cols
        self.rows = rows
        self.maxbytes = maxbytes
        self.maxlines = maxlines
        self.pages = collections.OrderedDict()
        self.jar = http.cookiejar.CookieJar()
        self.used = time.time()
        self.lock = threading.Lock()


class Proxy:
    """Protocol handling; network-free except for Fetcher (testable)."""

    MAX_SESSIONS = 32
    MAX_PAGES = 24

    def __init__(self, fetcher, cookies=True, headings=True):
        self.fetcher = fetcher
        self.sessions = collections.OrderedDict()
        self.cookies = cookies
        self.headings = headings
        self.pid_counter = itertools.count(1)
        self.lock = threading.Lock()

    def session(self, sid, cols, rows, maxbytes, maxlines):
        with self.lock:
            s = self.sessions.get(sid) if sid and sid != "-" else None
            if s is None:
                sid = secrets.token_hex(4)
                s = Session(sid)
                self.sessions[sid] = s
                while len(self.sessions) > self.MAX_SESSIONS:
                    self.sessions.popitem(last=False)
            self.sessions.move_to_end(s.sid)
            if s.cols != cols:
                s.pages.clear()  # rendered for another width
            s.cols, s.rows, s.maxbytes, s.maxlines = cols, rows, maxbytes, maxlines
            s.used = time.time()
            return s

    def new_session(self):
        return self.session(None, 84, 32, 200000, 6000)

    # --- page production ---
    def add_page(self, s, url, title, lines, links, status=200):
        pid = next(self.pid_counter)
        cap_lines = max(10, s.maxlines - 2)
        nbytes, keep = 0, 0
        for ln in lines:
            if keep >= cap_lines or nbytes + len(ln) + 1 > s.maxbytes - 200:
                break
            nbytes += len(ln) + 1
            keep += 1
        if keep < len(lines):
            lines = lines[:keep] + ["", "[page truncated: %d more lines not shown]" %
                                    (len(lines) - keep)]
        p = Page(pid, url, title, lines, links, status)
        s.pages[pid] = p
        while len(s.pages) > self.MAX_PAGES:
            s.pages.popitem(last=False)
        return p

    def error_page(self, s, url, msg, status=0):
        lines = ["\x01Cannot show this page" if self.headings else "Cannot show this page", ""]
        lines += wrap_words(to_ascii(msg), s.cols) + [""]
        lines += wrap_words("URL: " + to_ascii(url), s.cols)
        return self.add_page(s, url, "Error", lines, [], status)

    def builtin(self, s, url):
        name = url[6:].split("?")[0].strip("/").lower()
        if name == "search":
            q = urllib.parse.parse_qs(urllib.parse.urlsplit(url).query).get("q", [""])[0]
            return self.search(s, q)
        html = {"start": START_PAGE % {"version": VERSION}, "": START_PAGE % {"version": VERSION},
                "blank": "<title>blank</title>", "help": HELP_PAGE,
                "test": test_page(1), "test2": test_page(2), "slow": slow_page()}.get(name)
        if html is None:
            return self.error_page(s, url, "unknown about: page")
        r, lines = render_html(html, url, s.cols, self.headings)
        p = self.add_page(s, url, r.title or url, lines, r.links)
        p.slow = name == "slow"
        return p

    def open(self, s, url, data=None, referer=None):
        url = normalize_url(url)
        if url.startswith("about:"):
            return self.builtin(s, url)
        try:
            resp = self.fetcher.fetch(url, data=data, jar=s.jar if self.cookies else None,
                                      referer=referer)
        except Blocked as e:
            log.info("blocked %s: %s", url, e)
            return self.error_page(s, url, "Refused: %s" % e)
        except FetchError as e:
            log.info("error %s: %s", url, e)
            return self.error_page(s, url, "Could not fetch the page: %s" % e)
        return self.page_from_response(s, resp)

    def page_from_response(self, s, resp):
        ct = resp.ctype or "text/html"
        if ct in ("text/html", "application/xhtml+xml") or ct.endswith("+xml") and "html" in ct:
            text = decode_body(resp.body, resp.charset)
            r, lines = render_html(text, resp.url, s.cols, self.headings)
            title = r.title or resp.url
            links = r.links
        elif ct.startswith("text/") or ct in ("application/json", "application/xml",
                                               "application/javascript"):
            text = decode_body(resp.body, resp.charset)
            lines = render_text(text, s.cols)
            title, links = resp.url.rsplit("/", 1)[-1] or resp.url, []
        else:
            lines = wrap_words("This is a %s file (%d bytes). zweb shows text only." %
                               (ct, len(resp.body)), s.cols)
            title, links = resp.url, []
        if resp.status >= 400:
            lines = ["HTTP error %d" % resp.status, ""] + lines
        if not lines:
            lines = ["(empty page)"]
        return self.add_page(s, resp.url, to_ascii(title)[:200], lines, links, resp.status)

    def search(self, s, words):
        words = " ".join(words.split())
        if not words:
            return self.builtin(s, "about:start")
        return self.open(s, SEARCH_URL + urllib.parse.quote_plus(words))

    def submit(self, s, page, field, clicked=True):
        """Send field's form; field is the pressed button when clicked."""
        form = field.form
        pairs = []
        for f in form.fields:
            if not f.name:
                continue
            if f.kind in ("text", "password", "hidden", "textarea"):
                pairs.append((f.name, f.value or ""))
            elif f.kind in ("checkbox", "radio"):
                if f.checked:
                    pairs.append((f.name, f.value or "on"))
            elif f.kind == "select":
                sel = [o for o in f.options if o[2]]
                if sel:
                    pairs.append((f.name, sel[0][0]))
            elif f.kind == "submit" and clicked and f is field and f.value is not None:
                pairs.append((f.name, f.value))
        data = urllib.parse.urlencode(pairs)
        action = form.action or page.url
        if action.startswith("about:"):
            return self.builtin(s, action.split("?")[0] + "?" + data)
        if form.method == "post":
            return self.open(s, action, data=data.encode("ascii"), referer=page.url)
        u = urllib.parse.urlsplit(action)
        return self.open(s, urllib.parse.urlunsplit((u.scheme, u.netloc, u.path, data, "")),
                         referer=page.url)

    # --- commands; return list of output lines (without '\n') ---
    def handle(self, s, line):
        cmd, _, arg = line.strip().partition(" ")
        cmd = cmd.upper()
        arg = arg.strip()
        if cmd == "GET":
            return self.send_page(self.open(s, arg or "about:start"))
        if cmd == "SEARCH":
            return self.send_page(self.search(s, arg))
        if cmd in ("PAGE", "RELOAD", "LINK", "SET", "INFO"):
            parts = arg.split(" ", 2)
            try:
                pid = int(parts[0])
            except (ValueError, IndexError):
                return ["X bad page id"]
            page = s.pages.get(pid)
            if page is None:
                return ["X page expired - press R to reload"]
            s.pages.move_to_end(pid)
            if cmd == "PAGE":
                return self.send_page(page)
            if cmd == "RELOAD":
                return self.send_page(self.open(s, page.url))
            try:
                n = int(parts[1])
            except (ValueError, IndexError):
                return ["X bad link number"]
            if n < 1 or n > len(page.links):
                return ["M no link %d on this page (1-%d)" % (n, len(page.links))]
            target = page.links[n - 1]
            if cmd == "INFO":
                if isinstance(target, Link):
                    return ["M [%d] %s" % (n, to_ascii(target.url)[:200])]
                return ["M [%d] form field %s -> %s" % (n, target.name or "?",
                                                         to_ascii(target.form.action)[:150])]
            if cmd == "LINK":
                return self.activate(s, page, n, target)
            value = parts[2] if len(parts) > 2 else ""
            return self.set_field(s, page, n, target, value)
        if cmd == "QUIT":
            return None
        if cmd == "":
            return []
        return ["X unknown command %s" % to_ascii(cmd)[:20]]

    def activate(self, s, page, n, t):
        if isinstance(t, Link):
            return self.send_page(self.open(s, t.url, referer=page.url))
        if t.kind in ("text", "password", "textarea"):
            return ["A %d %d" % (page.pid, n),
                    to_ascii(t.label or t.name or "text")[:40] or "text",
                    to_ascii(t.value or "")[:200]]
        if t.kind == "select":
            opts = " ".join("%d=%s" % (i + 1, o[1][:20]) for i, o in enumerate(t.options[:12]))
            cur = next((str(i + 1) for i, o in enumerate(t.options) if o[2]), "")
            return ["A %d %d" % (page.pid, n), ("choose " + opts)[:s.cols - 10], cur]
        if t.kind == "checkbox":
            t.checked = not t.checked
            return ["M [%d] %s" % (n, "checked" if t.checked else "unchecked")]
        if t.kind == "radio":
            for f in t.form.fields:
                if f.kind == "radio" and f.name == t.name:
                    f.checked = False
            t.checked = True
            return ["M [%d] selected" % n]
        if t.kind == "submit":
            return self.send_page(self.submit(s, page, t))
        return ["M nothing to do"]

    def set_field(self, s, page, n, t, value):
        if isinstance(t, Link):
            return ["M [%d] is a link, not a field" % n]
        if t.kind == "select":
            v = value.strip()
            idx = None
            if v.isdigit() and 1 <= int(v) <= len(t.options):
                idx = int(v) - 1
            else:
                for i, o in enumerate(t.options):
                    if o[1].lower().startswith(v.lower()) and v:
                        idx = i
                        break
            if idx is None:
                return ["M no such choice"]
            for i, o in enumerate(t.options):
                o[2] = i == idx
            return ["M [%d] = %s" % (n, t.options[idx][1][:40])]
        if t.kind not in ("text", "password", "textarea"):
            return ["M [%d] is not a text field" % n]
        t.value = value
        texts = [f for f in t.form.fields if f.kind in ("text", "password", "textarea")]
        if len(texts) == 1:
            return self.send_page(self.submit(s, page, t, clicked=False))
        return ["M [%d] set - select the form's button to send it" % n]

    def send_page(self, p):
        body = SlowLines(p.lines) if p.slow else list(p.lines)
        nbytes = sum(len(ln) + 1 for ln in body)
        out = (["P %d %d %d %d %d" % (p.pid, len(body), len(p.links), nbytes, p.status),
                "U " + to_ascii(p.url).replace("\n", "")[:1000],
                "T " + to_ascii(p.title).replace("\n", " ")[:200]] + body)
        return SlowLines(out) if p.slow else out


def normalize_url(u):
    u = u.strip()
    if not u:
        return "about:start"
    low = u.lower()
    if low.startswith(("http://", "https://", "about:")):
        return u
    if re.match(r"^[a-z][a-z0-9+.-]*:", low) and not re.match(r"^[^/]+:\d+(/|$)", low):
        return u  # other scheme: refused later with a message
    if u.startswith("//"):
        return "https:" + u
    return "http://" + u if re.match(r"^[^/]+:\d+(/|$)", u) else "https://" + u


# ---------------------------------------------------------------- server ---
class Server:
    def __init__(self, proxy, allow_clients, reqlog=None, idle_timeout=1800, slow_delay=0.25):
        self.proxy = proxy
        self.slow_delay = slow_delay
        self.nets = [ipaddress.ip_network(c, strict=False) for c in allow_clients]
        self.reqlog = reqlog
        self.idle = idle_timeout

    def client_ok(self, ip):
        try:
            a = ipaddress.ip_address(ip.split("%")[0])
        except ValueError:
            return False
        if a.version == 6 and a.ipv4_mapped:
            a = a.ipv4_mapped
        return any(a in n for n in self.nets if n.version == a.version)

    def logreq(self, peer, sid, line, result, dt):
        if not self.reqlog:
            return
        try:
            with open(self.reqlog, "a") as f:
                f.write("%s %s %s %.2fs %s | %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), peer, sid,
                                                      dt, result, line[:300]))
        except OSError:
            pass

    async def handle(self, reader, writer):
        peer = (writer.get_extra_info("peername") or ("?",))[0]
        if not self.client_ok(peer):
            log.warning("rejected client %s", peer)
            writer.close()
            return
        log.info("connect %s", peer)
        s = None
        try:
            while True:
                try:
                    raw = await asyncio.wait_for(reader.readline(), self.idle)
                except (asyncio.TimeoutError, ConnectionError, asyncio.LimitOverrunError,
                        ValueError):
                    break
                if not raw:
                    break
                line = raw.decode("latin-1").replace("\r", "").rstrip("\n")
                line = "".join(ch for ch in line if ch >= " ")
                if not line.strip():
                    continue
                t0 = time.monotonic()
                if line.upper().startswith("HELLO"):
                    p = line.split()
                    try:
                        cols = max(20, min(200, int(p[2])))
                        rows = max(5, min(100, int(p[3])))
                        maxb = max(4096, min(4 << 20, int(p[4])))
                        maxl = max(50, min(100000, int(p[5])))
                    except (IndexError, ValueError):
                        cols, rows, maxb, maxl = 80, 24, 200000, 6000
                    sid = p[6] if len(p) > 6 else None
                    s = self.proxy.session(sid, cols, rows, maxb, maxl)
                    out = ["OK %s zwebproxy/%s" % (s.sid, VERSION)]
                else:
                    if s is None:  # plain telnet use without HELLO
                        s = self.proxy.session(None, 80, 24, 200000, 6000)
                    with_lock = s.lock
                    out = await asyncio.to_thread(self._locked, with_lock, s, line)
                    if out is None:
                        break
                    self.logreq(peer, s.sid, line, out[0][:60] if out else "-",
                                time.monotonic() - t0)
                data = ("\n".join(out) + "\n").encode("ascii", "replace") if out else b""
                if isinstance(out, SlowLines):
                    for i in range(0, len(data), 256):
                        writer.write(data[i:i + 256])
                        await writer.drain()
                        await asyncio.sleep(self.slow_delay)
                else:
                    writer.write(data)
                    await writer.drain()
        except (ConnectionError, OSError) as e:
            log.info("connection %s: %s", peer, e)
        except Exception:
            log.exception("error with client %s", peer)
        finally:
            log.info("disconnect %s", peer)
            try:
                writer.close()
            except Exception:
                pass

    def _locked(self, lock, s, line):
        with lock:
            try:
                return self.proxy.handle(s, line)
            except Exception as e:
                log.exception("request %r failed", line)
                return ["X internal error: %s" % to_ascii(str(e))[:100]]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--allow", action="append", metavar="CIDR",
                    help="allowed client network (repeatable; default: private/LAN/loopback)")
    ap.add_argument("--allow-dest", action="append", default=[], metavar="CIDR",
                    help="also allow fetching from this private/loopback network (repeatable)")
    ap.add_argument("--user-agent", default=DEFAULT_UA)
    ap.add_argument("--timeout", type=float, default=20.0, help="fetch timeout in seconds")
    ap.add_argument("--max-bytes", type=int, default=2 * 1024 * 1024, help="download size cap")
    ap.add_argument("--no-cookies", action="store_true")
    ap.add_argument("--plain-headings", action="store_true",
                    help="underline headings instead of the inverse-video marker")
    ap.add_argument("--log", default=os.path.expanduser("~/zwebproxy/requests.log"),
                    help="request log file ('' = none)")
    ap.add_argument("--render", metavar="URL", help="render URL to stdout and exit (debugging)")
    ap.add_argument("--cols", type=int, default=84, help="width for --render")
    args = ap.parse_args(argv)
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    fetcher = Fetcher(DestPolicy(args.allow_dest), args.user_agent, args.timeout, args.max_bytes)
    proxy = Proxy(fetcher, cookies=not args.no_cookies, headings=not args.plain_headings)
    if args.render:
        s = proxy.session(None, args.cols, 32, 1 << 22, 100000)
        out = proxy.handle(s, ("SEARCH " + args.render[7:]) if args.render.startswith("search:")
                           else "GET " + args.render)
        for ln in out:
            print(ln.replace("\x01", "#"))
        return 0
    if args.log:
        os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)
    server = Server(proxy, args.allow or DEFAULT_ALLOW_CLIENTS, args.log or None)

    async def serve():
        srv = await asyncio.start_server(server.handle, args.host, args.port, limit=8192)
        log.info("zwebproxy %s listening on %s:%d (log %s)", VERSION, args.host, args.port,
                 args.log or "-")
        async with srv:
            await srv.serve_forever()

    try:
        asyncio.run(serve())
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
