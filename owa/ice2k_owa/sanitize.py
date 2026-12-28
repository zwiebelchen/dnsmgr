"""HTML-Mails sicher anzeigen ("Als Webseite anzeigen") und in Text wandeln.

Erlaubt bleiben nur Formatierungs-Elemente und -Attribute; Skripte,
Formulare, eingebettete Objekte, Ereignis-Attribute und externe Bilder
fallen weg (externe Bilder würden dem Absender das Lesen verraten).
"""
import html
import re
from html.parser import HTMLParser

ALLOWED = {
    "a", "abbr", "b", "big", "blockquote", "br", "caption", "center", "code", "col", "colgroup", "dd", "del", "div",
    "dl", "dt", "em", "font", "h1", "h2", "h3", "h4", "h5", "h6", "hr", "i", "img", "ins", "li", "ol", "p", "pre", "q",
    "s", "small", "span", "strike", "strong", "sub", "sup", "table", "tbody", "td", "tfoot", "th", "thead", "tr", "tt",
    "u", "ul",
}
VOID = {"br", "hr", "img", "col"}
DROP_CONTENT = {"script", "style", "head", "title", "iframe", "object", "embed", "applet", "noscript", "template"}
ATTRS = {"align", "alt", "bgcolor", "border", "cellpadding", "cellspacing", "color", "colspan", "dir", "face",
         "height", "href", "rowspan", "size", "src", "style", "title", "valign", "width"}


def esc(s):
    return html.escape(s or "", quote=True)


def _safe_url(v, img=False, external=False):
    v = (v or "").strip()
    low = re.sub(r"[\s\x00-\x1f]", "", v.lower())
    if img:
        return v if low.startswith(("data:image/", "cid:")) or external and low.startswith(("http:", "https:")) else ""
    if low.startswith(("http:", "https:", "mailto:")) or low.startswith("#"):
        return v
    return ""


def _safe_style(v):
    low = (v or "").lower()
    if any(x in low for x in ("expression", "url(", "javascript", "behavior", "@import", "-moz-binding")):
        return ""
    return v


class _Cleaner(HTMLParser):
    def __init__(self, external=False, cids=None):
        super().__init__(convert_charrefs=True)
        self.out = []
        self.drop = 0
        self.open = []
        self.external = external             # Bilder aus dem Internet zulassen
        self.cids = cids or {}               # Content-ID -> data:-Adresse
        self.blocked = 0

    def handle_starttag(self, tag, attrs):
        tag = tag.lower()
        if tag in DROP_CONTENT:
            self.drop += 1
            return
        if self.drop or tag not in ALLOWED:
            return
        parts = []
        for k, v in attrs:
            k = k.lower()
            if k not in ATTRS or v is None:
                continue
            if k == "href":
                v = _safe_url(v)
            elif k == "src":
                if v.lower().startswith("cid:"):
                    v = self.cids.get(v[4:], v)
                elif not self.external and re.match(r"\s*(https?:)?//", v, re.I):
                    self.blocked += 1
                v = _safe_url(v, img=True, external=self.external)
            elif k == "style":
                v = _safe_style(v)
            if v:
                parts.append(' %s="%s"' % (k, esc(v)))
        if tag == "a":
            parts.append(' target="_blank" rel="noopener noreferrer"')
        self.out.append("<%s%s>" % (tag, "".join(parts)))
        if tag not in VOID:
            self.open.append(tag)

    def handle_endtag(self, tag):
        tag = tag.lower()
        if tag in DROP_CONTENT:
            self.drop = max(0, self.drop - 1)
            return
        if self.drop or tag not in ALLOWED or tag in VOID:
            return
        if tag in self.open:
            while self.open:
                t = self.open.pop()
                self.out.append("</%s>" % t)
                if t == tag:
                    break

    def handle_data(self, data):
        if not self.drop:
            self.out.append(esc(data))


def clean_html(text):
    return clean_message(text)[0]


def clean_message(text, external=False, cids=None):
    """(HTML, Anzahl der blockierten externen Inhalte)"""
    c = _Cleaner(external, cids)
    c.feed(text or "")
    c.close()
    while c.open:
        c.out.append("</%s>" % c.open.pop())
    return "".join(c.out), c.blocked


class _Text(HTMLParser):
    BLOCK = {"p", "div", "br", "tr", "li", "h1", "h2", "h3", "h4", "h5", "h6", "table", "blockquote", "hr"}

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.out = []
        self.drop = 0

    def handle_starttag(self, tag, attrs):
        if tag in DROP_CONTENT:
            self.drop += 1
        elif tag in self.BLOCK:
            self.out.append("\n")
        elif tag == "td":
            self.out.append("\t")

    def handle_endtag(self, tag):
        if tag in DROP_CONTENT:
            self.drop = max(0, self.drop - 1)
        elif tag in ("p", "div", "table", "h1", "h2", "h3"):
            self.out.append("\n")

    def handle_data(self, data):
        if not self.drop:
            self.out.append(re.sub(r"\s+", " ", data))


def html_to_text(text):
    t = _Text()
    t.feed(text or "")
    t.close()
    s = "".join(t.out)
    s = re.sub(r"[ \t]+\n", "\n", s)
    return re.sub(r"\n{3,}", "\n\n", s).strip()
