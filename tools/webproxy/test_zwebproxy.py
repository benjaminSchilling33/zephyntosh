#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Unit tests for zwebproxy (stdlib unittest; no network unless ZWEB_LIVE=1).

    python3 tools/webproxy/test_zwebproxy.py            # offline tests
    ZWEB_LIVE=1 python3 tools/webproxy/test_zwebproxy.py  # + real https pages
"""
import asyncio
import gzip
import os
import sys
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import zwebproxy as zw  # noqa: E402

LIVE = os.environ.get("ZWEB_LIVE") == "1"


def render(html, width=60, base="https://example.org/dir/page.html"):
    r, lines = zw.render_html(html, base, width)
    return r, lines


def text(lines):
    return "\n".join(ln.replace("\x01", "#") for ln in lines)


class FakeFetcher:
    """Returns canned responses and records requests."""

    def __init__(self, pages):
        self.pages = pages
        self.calls = []

    def fetch(self, url, data=None, jar=None, referer=None):
        self.calls.append((url, data))
        html = self.pages.get(url.split("?")[0], "<title>t</title><p>default</p>")
        return zw.Response(url, 200, "text/html", "utf-8", html.encode())


class Ascii(unittest.TestCase):
    def test_mapping(self):
        self.assertEqual(zw.to_ascii("Café “q” — … æ ß"),
                         'Cafe "q" -- ... ae ss')
        self.assertEqual(zw.to_ascii("a​b­c"), "abc")
        self.assertEqual(zw.to_ascii("x \U0001F600 y"), "x  y")
        self.assertEqual(zw.to_ascii("日本語 text"), "? text")  # one '?' per run
        self.assertEqual(zw.to_ascii("3⁄⅔"), "3/2/3")
        self.assertEqual(zw.to_ascii("─│┼"), "-|+")

    def test_output_is_7bit(self):
        _, lines = render("<p>über €5 → ½ 中文 ©</p>")
        for ln in lines:
            self.assertTrue(all(0x20 <= ord(c) < 0x7f or c == "\x01" for c in ln), ln)
        self.assertIn("uber EUR5 -> 1/2 ? (c)", text(lines))


class Wrap(unittest.TestCase):
    def test_wrap(self):
        self.assertEqual(zw.wrap_words("aa bb cc dd", 5), ["aa bb", "cc dd"])
        self.assertEqual(zw.wrap_words("abcdefghij", 4), ["abcd", "efgh", "ij"])
        self.assertEqual(zw.wrap_words("a" + zw.NBSP + "b c", 3), ["a" + zw.NBSP + "b", "c"])

    def test_lines_fit_width(self):
        html = "<p>" + "word " * 200 + "</p><pre>" + "x" * 150 + "</pre><ul><li>" + "y " * 80
        for w in (20, 40, 84):
            _, lines = render(html, w)
            self.assertTrue(all(len(ln.lstrip("\x01")) <= w for ln in lines), w)


class Render(unittest.TestCase):
    def test_headings_paragraphs(self):
        _, lines = render("<h1>Title</h1><p>One  two\nthree</p><p>Four</p>")
        self.assertEqual(lines, ["\x01Title", "", "One two three", "", "Four"])

    def test_plain_headings(self):
        r = zw.Renderer(zw.parse_html("<h1>Big</h1><h2>Small</h2><p>x</p>"), "http://a/", 40, False)
        self.assertEqual(r.render(), ["Big", "===", "", "Small", "-----", "", "x"])

    def test_entities_and_title(self):
        r, lines = render("<title>A &amp; B</title><p>&lt;tag&gt; &copy; &nbsp;x&#8212;y</p>")
        self.assertEqual(r.title, "A & B")
        self.assertEqual(lines, ["<tag> (c)  x--y"])

    def test_links_numbered_and_resolved(self):
        r, lines = render('<p><a href="/a">First</a> and <a href="b.html">second</a>, '
                          '<a href="#top">anchor</a>, <a href="javascript:x()">js</a>, '
                          '<a href="mailto:x@y">mail</a>, <a href="//cdn.org/c">c</a></p>')
        self.assertEqual(text(lines), "[1]First and [2]second, anchor, js, mail, [3]c")
        self.assertEqual([l.url for l in r.links], ["https://example.org/a",
                                                    "https://example.org/dir/b.html",
                                                    "https://cdn.org/c"])

    def test_link_without_text_uses_alt_or_url(self):
        r, lines = render('<a href="/x/report.pdf"><img src="i.png"></a> '
                          '<a href="/y"><img src="i.png" alt="Logo"></a>')
        self.assertEqual(text(lines), "[1]report.pdf [2]Logo")

    def test_images(self):
        _, lines = render('<p>See <img src="a.png" alt="a cat"> and <img src="b.png"></p>')
        self.assertEqual(text(lines), "See [IMG a cat] and")

    def test_base_href(self):
        r, _ = render('<base href="https://other.net/x/"><a href="y">y</a>')
        self.assertEqual(r.links[0].url, "https://other.net/x/y")

    def test_ddg_redirect_unwrapped(self):
        r, _ = render('<a href="//duckduckgo.com/l/?uddg=https%3A%2F%2Fzephyrproject.org%2F&rut=1">z</a>')
        self.assertEqual(r.links[0].url, "https://zephyrproject.org/")

    def test_lists(self):
        _, lines = render("<ul><li>one<li>two<ul><li>inner</ul></ul>"
                          "<ol start=3><li>three<li>four</ol>", 40)
        self.assertEqual(text(lines), "* one\n* two\n  - inner\n\n3. three\n4. four")

    def test_list_item_wrap_indent(self):
        _, lines = render("<ol><li>aaaa bbbb cccc dddd eeee ffff</li></ol>", 20)
        self.assertEqual(lines, ["1. aaaa bbbb cccc", "   dddd eeee ffff"])

    def test_pre(self):
        _, lines = render("<p>x</p><pre>  a  b\n\n\tc</pre><p>y</p>")
        self.assertEqual(lines, ["x", "", "  a  b", "", "        c", "", "y"])

    def test_blockquote_hr_dl(self):
        _, lines = render("<blockquote>quoted</blockquote><hr><dl><dt>Term<dd>Def</dl>", 30)
        self.assertEqual(text(lines), "| quoted\n\n" + "-" * 30 + "\n\nTerm\n    Def")

    def test_table_grid(self):
        _, lines = render("<table><tr><th>A</th><th>Bee</th></tr>"
                          "<tr><td>1</td><td>2</td></tr></table>")
        self.assertEqual(lines, ["A  Bee", "-  ---", "1  2"])

    def test_table_wraps_columns(self):
        _, lines = render("<table><tr><td>label</td><td>" + "long text " * 10 + "</td></tr></table>", 30)
        self.assertTrue(all(len(l) <= 30 for l in lines))
        self.assertTrue(lines[0].startswith("label  long text"))
        self.assertTrue(lines[1].startswith("       long"))

    def test_table_too_wide_is_linear(self):
        row = "".join("<td>cell%dxxxxxxxxxxxxxxxx</td>" % i for i in range(8))
        _, lines = render("<table><tr>%s</tr></table>" % row, 60)
        self.assertIn("cell0xxxxxxxxxxxxxxxx | cell1", text(lines))

    def test_hidden_and_scripts(self):
        _, lines = render('<script>var a="<p>no</p>";</script><style>p{}</style>'
                          '<p hidden>h</p><p style="display: none">d</p><p aria-hidden="true">a</p>'
                          '<span class="mw-editsection">[edit]</span><noscript>ns</noscript><p>yes</p>')
        self.assertEqual(text(lines), "ns\n\nyes")

    def test_tag_soup(self):
        _, lines = render("<p>one<p>two<div>three</b></i></div><table><td>a<td>b</table>")
        self.assertEqual(text(lines), "one\n\ntwo\n\nthree\n\na  b")

    def test_forms(self):
        r, lines = render('<form action="/s" method="get"><input type="hidden" name="h" value="1">'
                          '<input name="q" value="hi" size="10"> <input type="submit" value="Go">'
                          '<input type="checkbox" name="c" checked> <input type="radio" name="r">'
                          '<select name="s"><option value="a">Aa<option selected>Bb</select>'
                          '<textarea name="t">text</textarea><button>Press</button></form>', 84)
        self.assertEqual(text(lines), "[1:hi________] [2 Go] [3:X] (4: ) [5:Bb v] "
                                      "[6:text________________] [7 Press]")
        f = r.forms[0]
        self.assertEqual(f.action, "https://example.org/s")
        self.assertEqual([x.kind for x in f.fields],
                         ["hidden", "text", "submit", "checkbox", "radio", "select", "textarea", "submit"])

    def test_meta_refresh(self):
        r, lines = render('<meta http-equiv="refresh" content="0; url=/new"><p>x</p>')
        self.assertEqual(r.links[0].url, "https://example.org/new")
        self.assertTrue(lines[0].startswith("Refresh to: [1]"))


class Urls(unittest.TestCase):
    def test_normalize(self):
        self.assertEqual(zw.normalize_url("example.com"), "https://example.com")
        self.assertEqual(zw.normalize_url("example.com:8080/x"), "http://example.com:8080/x")
        self.assertEqual(zw.normalize_url("http://a/"), "http://a/")
        self.assertEqual(zw.normalize_url(""), "about:start")
        self.assertEqual(zw.normalize_url("file:///etc/passwd"), "file:///etc/passwd")

    def test_charset(self):
        self.assertEqual(zw.sniff_charset(b"<meta charset=iso-8859-1>", None), "cp1252")
        self.assertEqual(zw.sniff_charset(b"\xef\xbb\xbfx", None), "utf-8-sig")
        self.assertEqual(zw.sniff_charset("é".encode(), None), "utf-8")
        self.assertEqual(zw.sniff_charset(b"\xe9t\xe9", None), "cp1252")
        self.assertEqual(zw.decode_body("é".encode("latin-1"), "ISO-8859-1"), "é")

    def test_gzip_deflate(self):
        data = b"hello " * 100
        self.assertEqual(zw.decode_content(gzip.compress(data), "gzip", 1 << 20), data)
        self.assertEqual(zw.decode_content(zlib.compress(data), "deflate", 1 << 20), data)
        self.assertEqual(len(zw.decode_content(gzip.compress(b"x" * 100000), "gzip", 1000)), 1000)


class Safety(unittest.TestCase):
    def test_dest_policy(self):
        p = zw.DestPolicy()
        for ip in ("127.0.0.1", "10.1.2.3", "172.16.5.3", "192.168.1.12", "169.254.1.1",
                   "100.64.0.1", "0.0.0.0", "::1", "fe80::1", "fc00::1", "224.0.0.1",
                   "::ffff:127.0.0.1"):
            self.assertFalse(p.ok(ip), ip)
        for ip in ("93.184.215.14", "8.8.8.8", "2606:4700::1111"):
            self.assertTrue(p.ok(ip), ip)
        self.assertTrue(zw.DestPolicy(["192.168.1.0/24"]).ok("192.168.1.12"))

    def test_fetch_refuses_schemes_and_local_hosts(self):
        f = zw.Fetcher(zw.DestPolicy(), timeout=3)
        for url in ("file:///etc/passwd", "ftp://x/", "gopher://x/"):
            self.assertRaises(zw.Blocked, f.fetch, url)
        for url in ("http://127.0.0.1:8023/", "http://localhost/", "http://[::1]/",
                    "http://10.0.0.1/"):
            self.assertRaises(zw.Blocked, f.fetch, url)

    def test_client_allowlist(self):
        s = zw.Server(None, zw.DEFAULT_ALLOW_CLIENTS)
        for ip in ("127.0.0.1", "172.16.5.14", "192.168.1.40", "10.0.0.14", "::ffff:10.0.0.14"):
            self.assertTrue(s.client_ok(ip), ip)
        for ip in ("8.8.8.8", "100.64.1.1", "2001:db8::1", "bogus"):
            self.assertFalse(s.client_ok(ip), ip)

    def test_proxy_error_page_for_blocked(self):
        p = zw.Proxy(zw.Fetcher(zw.DestPolicy(), timeout=3))
        s = p.new_session()
        out = p.handle(s, "GET file:///etc/passwd")
        self.assertTrue(out[0].startswith("P "))
        self.assertIn("Refused", "\n".join(out))


class Protocol(unittest.TestCase):
    def setUp(self):
        self.fetch = FakeFetcher({
            "https://site.test/": '<title>Home</title><a href="/two">Two</a>'
                                  '<form action="/find"><input name="q"><input type=submit value=Go></form>',
            "https://site.test/two": "<title>Two</title><p>second</p>",
            "https://site.test/form2": '<title>F2</title><form method="post" action="/post">'
                                       '<input name="a"><input name="b"><select name="s">'
                                       '<option value="1">One<option value="2">Two</select>'
                                       '<input type=checkbox name=c value=y><input type=submit name=go value=Send></form>',
        })
        self.p = zw.Proxy(self.fetch)
        self.s = self.p.session(None, 40, 20, 100000, 1000)

    def header(self, out):
        f = out[0].split()
        return f[0], [int(x) for x in f[1:]]

    def test_page_format(self):
        out = self.p.handle(self.s, "GET https://site.test/")
        kind, (pid, nlines, nlinks, nbytes, status) = self.header(out)
        self.assertEqual((kind, nlinks, status), ("P", 3, 200))
        self.assertEqual(out[1], "U https://site.test/")
        self.assertEqual(out[2], "T Home")
        body = out[3:]
        self.assertEqual(len(body), nlines)
        self.assertEqual(sum(len(l) + 1 for l in body), nbytes)

    def test_link_back_reload(self):
        pid1 = self.header(self.p.handle(self.s, "GET https://site.test/"))[1][0]
        out = self.p.handle(self.s, "LINK %d 1" % pid1)
        self.assertEqual(out[2], "T Two")
        self.assertEqual(self.fetch.calls[-1][0], "https://site.test/two")
        n = len(self.fetch.calls)
        out = self.p.handle(self.s, "PAGE %d" % pid1)  # from the cache
        self.assertEqual((out[2], len(self.fetch.calls)), ("T Home", n))
        out = self.p.handle(self.s, "RELOAD %d" % pid1)
        self.assertEqual(len(self.fetch.calls), n + 1)
        self.assertNotEqual(self.header(out)[1][0], pid1)
        self.assertTrue(self.p.handle(self.s, "PAGE 99999")[0].startswith("X "))
        self.assertTrue(self.p.handle(self.s, "LINK %d 42" % pid1)[0].startswith("M no link"))
        self.assertTrue(self.p.handle(self.s, "INFO %d 1" % pid1)[0].startswith("M [1] https://site.test/two"))

    def test_single_field_form_submits(self):
        pid = self.header(self.p.handle(self.s, "GET https://site.test/"))[1][0]
        self.assertEqual(self.p.handle(self.s, "LINK %d 2" % pid), ["A %d 2" % pid, "q", ""])
        out = self.p.handle(self.s, "SET %d 2 mac classic" % pid)
        self.assertTrue(out[0].startswith("P "))
        self.assertEqual(self.fetch.calls[-1][0], "https://site.test/find?q=mac+classic")

    def test_multi_field_post_form(self):
        pid = self.header(self.p.handle(self.s, "GET https://site.test/form2"))[1][0]
        self.assertTrue(self.p.handle(self.s, "SET %d 1 x y" % pid)[0].startswith("M "))
        self.p.handle(self.s, "SET %d 3 2" % pid)          # select by number
        self.p.handle(self.s, "LINK %d 4" % pid)           # toggle checkbox
        out = self.p.handle(self.s, "LINK %d 5" % pid)     # submit button
        self.assertTrue(out[0].startswith("P "))
        url, data = self.fetch.calls[-1]
        self.assertEqual(url, "https://site.test/post")
        self.assertEqual(data, b"a=x+y&b=&s=2&c=y&go=Send")

    def test_search_and_builtins(self):
        self.p.handle(self.s, "SEARCH zephyr  rtos")
        self.assertEqual(self.fetch.calls[-1][0], zw.SEARCH_URL + "zephyr+rtos")
        for u in ("about:start", "about:help", "about:test", "about:test2", "about:slow"):
            out = self.p.handle(self.s, "GET " + u)
            self.assertTrue(out[0].startswith("P "), u)
        out = self.p.handle(self.s, "GET about:start")
        pid = self.header(out)[1][0]
        self.p.handle(self.s, "LINK %d 2" % pid)
        self.p.handle(self.s, "SET %d 2 hello world" % pid)  # about:search
        self.assertEqual(self.fetch.calls[-1][0], zw.SEARCH_URL + "hello+world")

    def test_slow_page(self):
        out = self.p.handle(self.s, "GET about:slow")
        self.assertIsInstance(out, zw.SlowLines)
        self.assertEqual(self.header(out)[1][1], 204)
        self.assertNotIsInstance(self.p.handle(self.s, "GET about:test"), zw.SlowLines)
        pid = self.header(out)[1][0]
        self.assertIsInstance(self.p.handle(self.s, "PAGE %d" % pid), zw.SlowLines)

    def test_server_sends_slow_page_completely(self):
        async def run():
            server = zw.Server(self.p, ["127.0.0.0/8"], slow_delay=0)
            srv = await asyncio.start_server(server.handle, "127.0.0.1", 0)
            port = srv.sockets[0].getsockname()[1]
            r, w = await asyncio.open_connection("127.0.0.1", port)
            w.write(b"HELLO zweb/1 40 20 100000 1000 -\nGET about:slow\nQUIT\n")
            data = await asyncio.wait_for(r.read(), 10)
            srv.close()
            return data.decode()
        lines = asyncio.run(run()).split("\n")
        self.assertIn("END OF SLOW PAGE", lines)

    def test_truncation(self):
        s = self.p.session(None, 40, 20, 4096, 50)
        self.fetch.pages["https://site.test/long"] = "<p>x</p>" * 500
        out = self.p.handle(s, "GET https://site.test/long")
        self.assertLessEqual(sum(len(l) + 1 for l in out[3:]), 4096)
        self.assertLessEqual(len(out) - 3, 50)
        self.assertIn("page truncated", out[-1])

    def test_session_survives_reconnect(self):
        s2 = self.p.session(self.s.sid, 40, 20, 100000, 1000)
        self.assertIs(s2, self.s)
        s3 = self.p.session("nosuch", 40, 20, 100000, 1000)
        self.assertIsNot(s3, self.s)

    def test_server_roundtrip(self):
        async def run():
            server = zw.Server(self.p, ["127.0.0.0/8"])
            srv = await asyncio.start_server(server.handle, "127.0.0.1", 0)
            port = srv.sockets[0].getsockname()[1]
            r, w = await asyncio.open_connection("127.0.0.1", port)
            w.write(b"HELLO zweb/1 40 20 100000 1000 -\nGET about:test2\nQUIT\n")
            data = await asyncio.wait_for(r.read(), 10)
            srv.close()
            return data.decode()
        data = asyncio.run(run())
        lines = data.split("\n")
        self.assertTrue(lines[0].startswith("OK "))
        self.assertTrue(lines[1].startswith("P "))
        self.assertIn("\x01Second test page", lines)


@unittest.skipUnless(LIVE, "set ZWEB_LIVE=1 for tests that fetch real pages")
class Live(unittest.TestCase):
    def setUp(self):
        self.p = zw.Proxy(zw.Fetcher(zw.DestPolicy(), timeout=20))
        self.s = self.p.session(None, 84, 32, 196608, 6000)

    def get(self, cmd):
        out = self.p.handle(self.s, cmd)
        self.assertTrue(out[0].startswith("P "), out[:3])
        return out

    def test_example_com(self):
        out = self.get("GET https://example.com")
        self.assertEqual(out[2], "T Example Domain")
        self.assertIn("documentation", "\n".join(out))

    def test_wikipedia(self):
        out = self.get("GET https://en.wikipedia.org/wiki/Macintosh_Classic")
        self.assertIn("Macintosh Classic", out[2])
        body = "\n".join(out[3:])
        self.assertIn("Motorola 68000", body)
        self.assertGreater(int(out[0].split()[3]), 50)  # links

    def test_search(self):
        out = self.get("SEARCH macintosh classic")
        self.assertIn("DuckDuckGo", out[2])
        self.assertIn("wikipedia", "\n".join(out[3:]).lower())

    def test_http_redirect_to_https(self):
        out = self.get("GET http://en.wikipedia.org/wiki/Zephyr_(operating_system)")
        self.assertTrue(out[1].startswith("U https://"), out[1])


if __name__ == "__main__":
    unittest.main(verbosity=1)
