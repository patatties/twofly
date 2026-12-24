"""Builds dist-extra/README.html, the players' guide that sits next to TwoFly.exe in OneDrive/games (Dutch, English button).

    python tools/make-readme.py           (needs Pillow, fonttools and brotli; fetches the Inter font once into work/readme)

High level on purpose (Peter, 2026-12-24): what you need and how it fits together, nothing per game, no sizes and no
versions, so it does not go out of date with every release. The look follows his style guide for building instructions:
orange = the part you place now, cream = already there, red arrow = direction, the same number everywhere, one action
per step. The drawings are isometric SVG made here; they hold only digits and letters, so they work in any language.
One file, nothing to load: drawings and font are inside it.
"""
import base64, io, math, re, urllib.request, zipfile
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "dist-extra" / "README.html"
WORK = ROOT / "work" / "readme"
INTER = "https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip"

ORANGE, CREAM, ARROW, PETROL, BRICK = "#F0B040", "#ECE5D4", "#BE281E", "#233C46", "#A8402F"
TEXT, MID, LIGHT, EDGE = "#26302F", "#6B7573", "#C9CFCC", "#1B2427"
TEAL, WHITE = "#5FB3A6", "#FBFAF6"
C, S = math.cos(math.radians(30)), 0.5


def shade(color, f):
    r, g, b = (int(color[i:i + 2], 16) for i in (1, 3, 5))
    mix = (lambda v: v + (255 - v) * (f - 1)) if f > 1 else (lambda v: v * f)
    return "#%02X%02X%02X" % tuple(max(0, min(255, round(mix(v)))) for v in (r, g, b))


def P(x, y, z=0):
    return (x - y) * C, (x + y) * S - z


def icon_uri():
    im = Image.open(ROOT / "res" / "twofly.ico")
    buf = io.BytesIO()
    im.convert("RGBA").resize((160, 160), Image.LANCZOS).save(buf, "PNG", optimize=True)
    return "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode()


# Glyphs for the made-up games, on a 100 x 100 face.
GLYPHS = [
    '<circle cx="50" cy="50" r="27"/>',
    '<path d="M50 20 80 76H20Z"/>',
    '<path d="M50 17 59 40 84 41 64 57 71 81 50 67 29 81 36 57 16 41 41 40Z"/>',
    '<path d="M50 18 80 50 50 82 20 50Z"/>',
    '<path d="M39 20H61V39H80V61H61V80H39V61H20V39H39Z"/>',
    '<path fill-rule="evenodd" d="M50 20A30 30 0 1 0 50 80 30 30 0 1 0 50 20ZM50 36A14 14 0 1 1 50 64 14 14 0 1 1 50 36Z"/>',
    '<path d="M24 26H76V38H24ZM24 44H76V56H24ZM24 62H76V74H24Z"/>',
    '<path d="M55 16 26 56H46L42 84 74 42H53Z"/>',
]


class Scene:
    def __init__(self):
        self.out, self.top, self.pts = [], [], []

    def poly(self, pts, fill, stroke=EDGE, sw=0.7, layer=None):
        self.pts += pts
        d = " ".join("%.2f,%.2f" % p for p in pts)
        (self.out if layer is None else layer).append(
            f'<polygon points="{d}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}" stroke-linejoin="round"/>')

    def outline(self, pts, sw=1.7):
        self.poly(pts, "none", EDGE, sw)

    def box(self, x, y, z, w, d, h, color):
        X, Y, Z = x + w, y + d, z + h
        self.poly([P(x, y, Z), P(X, y, Z), P(X, Y, Z), P(x, Y, Z)], shade(color, 1.35))
        self.poly([P(x, Y, Z), P(X, Y, Z), P(X, Y, z), P(x, Y, z)], color)
        self.poly([P(X, y, Z), P(X, Y, Z), P(X, Y, z), P(X, y, z)], shade(color, 0.8))
        self.outline([P(x, y, Z), P(X, y, Z), P(X, y, z), P(X, Y, z), P(x, Y, z), P(x, Y, Z)])

    def on_front(self, x, Y, z, w, h, inner):  # 100 x 100 drawing on the face that looks to the lower left
        ox, oy = P(x, Y, z + h)
        self.out.append(f'<g transform="matrix({C * w / 100:.4f} {S * w / 100:.4f} 0 {h / 100:.4f} {ox:.2f} {oy:.2f})">{inner}</g>')

    def on_top(self, x, y, Z, w, d, inner):
        ox, oy = P(x, y, Z)
        self.out.append(f'<g transform="matrix({C * w / 100:.4f} {S * w / 100:.4f} {-C * d / 100:.4f} {S * d / 100:.4f} {ox:.2f} {oy:.2f})">{inner}</g>')

    def game(self, x, y, z, n, color=WHITE, w=24, d=6, h=31):
        self.box(x, y, z, w, d, h, color)
        self.on_front(x, y + d, z + h - w - 2, w, w, f'<g fill="{PETROL}">{GLYPHS[n % len(GLYPHS)]}</g>')

    def app(self, x, y, z, color=WHITE, w=34, d=11, h=36):  # TwoFly itself
        self.box(x, y, z, w, d, h, color)
        self.on_front(x + 3, y + d, z + (h - w) / 2 + 3, w - 6, w - 6, '<use href="#tf"/>')

    def drive(self, x, y, z, color=WHITE, w=46, d=38, h=9):  # the .dmg: a disk
        self.box(x, y, z, w, d, h, color)
        self.on_top(x + 8, y + 4, z + h, 30, 30, '<use href="#tf"/>')
        self.on_front(x, y + d, z, w, h, f'<circle cx="90" cy="50" r="4" fill="{PETROL}"/>')

    def folder(self, x, y, w, d, h, color, fill, t=3, tab=11):  # open tray with a folder tab; fill() draws what is in it
        X, Y = x + w, y + d
        back, dark, rim = shade(color, 0.92), shade(color, 0.76), shade(color, 1.35)
        tw = min(w * 0.42, 60)
        self.poly([P(x, y), P(X, y), P(X, Y), P(x, Y)], shade(color, 0.86))
        # back walls, inside
        self.poly([P(x + t, y + t, h), P(X - t, y + t, h), P(X - t, y + t, t), P(x + t, y + t, t)], back)
        self.poly([P(x + t, y + t, h), P(x + t, Y - t, h), P(x + t, Y - t, t), P(x + t, y + t, t)], dark)
        # tab on the back wall
        self.poly([P(x, y, h + tab), P(x + tw, y, h + tab), P(x + tw, y + t, h + tab), P(x, y + t, h + tab)], rim)
        self.poly([P(x, y + t, h + tab), P(x + tw, y + t, h + tab), P(x + tw, y + t, h), P(x, y + t, h)], color)
        self.poly([P(x + tw, y, h + tab), P(x + tw, y + t, h + tab), P(x + tw, y + t, h), P(x + tw, y, h)], shade(color, 0.8))
        self.poly([P(x + tw, y, h), P(X, y, h), P(X, y + t, h), P(x + tw, y + t, h)], rim)
        self.poly([P(x, y + t, h), P(x + t, y + t, h), P(x + t, Y, h), P(x, Y, h)], rim)
        self.outline([P(x, Y, h), P(x, y + t, h), P(x, y + t, h + tab), P(x, y, h + tab), P(x + tw, y, h + tab),
                      P(x + tw, y, h), P(X, y, h)][0:7] + [P(X, y + t, h), P(x + t, y + t, h), P(x + t, Y, h)], 0.9)
        fill()
        # front walls
        self.poly([P(x, Y - t, h), P(X - t, Y - t, h), P(X - t, y, h), P(X, y, h), P(X, Y, h), P(x, Y, h)], rim)
        self.poly([P(x, Y, h), P(X, Y, h), P(X, Y, 0), P(x, Y, 0)], color)
        self.poly([P(X, y, h), P(X, Y, h), P(X, Y, 0), P(X, y, 0)], shade(color, 0.8))
        self.out.append('<polyline points="%s" fill="none" stroke="%s" stroke-width="1.7" stroke-linejoin="round"/>' % (
            " ".join("%.2f,%.2f" % p for p in [P(x, Y, h), P(x, Y, 0), P(X, Y, 0), P(X, y, 0), P(X, y, h)]), EDGE))

    def laptop(self, x, y, color=CREAM, games=True, w=78, d=50):
        self.box(x, y, 0, w, 4, 54, color)                                   # screen
        tiles = "".join(f'<g transform="translate({9 + 28 * (i % 3)} {12 + 40 * (i // 3)}) scale(.26 .36)">'
                        f'<rect width="100" height="100" rx="8" fill="{WHITE}"/><g fill="{PETROL}">{GLYPHS[i]}</g></g>'
                        for i in range(6)) if games else ""
        self.on_front(x + 4, y + 4, 8, w - 8, 42, f'<rect width="100" height="100" fill="{PETROL}"/>{tiles}')
        self.box(x, y + 4, 0, w, d, 4, color)                                # keyboard half
        self.on_top(x + 6, y + 9, 4, w - 12, 23, f'<rect width="100" height="100" fill="{shade(color, .72)}"/>')
        self.on_top(x + w / 2 - 11, y + 36, 4, 22, 13, f'<rect width="100" height="100" fill="{shade(color, .86)}"/>')

    def plate(self, x, y, w, d, color="#F4F1E8"):
        self.poly([P(x, y), P(x + w, y), P(x + w, y + d), P(x, y + d)], color, LIGHT, 1)

    def arrow(self, a, b, w=3.4):
        (x1, y1), (x2, y2) = a, b
        L = math.hypot(x2 - x1, y2 - y1)
        ux, uy = (x2 - x1) / L, (y2 - y1) / L
        hx, hy, hw = x2 - ux * 11, y2 - uy * 11, 6.5
        pts = [(x1 - uy * w / 2, y1 + ux * w / 2), (hx - uy * w / 2, hy + ux * w / 2), (hx - uy * hw, hy + ux * hw), (x2, y2),
               (hx + uy * hw, hy - ux * hw), (hx + uy * w / 2, hy - ux * w / 2), (x1 + uy * w / 2, y1 - ux * w / 2)]
        self.poly(pts, ARROW, "#FFFFFF", 4.5, self.top)
        self.poly(pts, ARROW, ARROW, 0.4, self.top)

    def badge(self, x, y, n, r=8.5):
        self.pts += [(x - r, y - r), (x + r, y + r)]
        self.top.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="{PETROL}" stroke="#fff" stroke-width="1.8"/>'
                        f'<text x="{x:.1f}" y="{y + r * .38:.1f}" text-anchor="middle" font-family="Inter" font-weight="700" '
                        f'font-size="{r * 1.1:.1f}" fill="#fff">{n}</text>')

    def svg(self, pad=5):
        xs, ys = [p[0] for p in self.pts], [p[1] for p in self.pts]
        x, y = min(xs) - pad, min(ys) - pad
        return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{x:.1f} {y:.1f} {max(xs) - x + pad:.1f} {max(ys) - y + pad:.1f}">'
                + "".join(self.out) + "".join(self.top) + "</svg>")


def shelf(s, x, y, rows, cols, color=WHITE, start=0, skip=()):
    """Games in rows from back to front; the rows at the back stand higher, so that every one can be seen."""
    n = start
    for r in range(rows):
        z = 4 + (rows - 1 - r) * 17
        for c in range(cols):
            if (r, c) not in skip:
                s.game(x + c * 27, y + r * 17, z, n, color)
            n += 1


def cover():
    s = Scene()
    s.folder(0, 0, 172, 66, 22, TEAL, lambda: shelf(s, 7, 8, 3, 6))
    s.app(18, 104, 0, WHITE, 46, 14, 48)
    s.drive(98, 92, 0, WHITE, 60, 50, 11)
    return s.svg()


def overview():
    s = Scene()
    s.plate(-16, -14, 280, 160)
    s.folder(0, 0, 146, 62, 20, CREAM, lambda: shelf(s, 6, 8, 3, 5))
    s.folder(180, 4, 68, 40, 20, CREAM, lambda: shelf(s, 188, 16, 1, 2, start=5))
    s.app(22, 104, 0)
    s.drive(118, 98, 0)
    s.badge(*P(73, 62, 10), 3)
    s.badge(*P(214, 44, 10), 4)
    s.badge(*P(56, 110, 34), 1)
    s.badge(*P(164, 136, 5), 2)
    return s.svg()


def step1():
    s = Scene()
    s.folder(0, 0, 118, 60, 20, CREAM, lambda: shelf(s, 6, 8, 2, 4, skip={(1, 1), (1, 2)}))
    for i in (1, 2):
        s.game(6 + 27 * i, 25, 84, 4 + i, ORANGE)
        s.arrow(P(18 + 27 * i, 31, 80), P(18 + 27 * i, 31, 34))
    s.badge(*P(59, 60, 10), 3)
    return s.svg()


def step2():
    s = Scene()
    s.plate(-16, -14, 154, 142)
    s.folder(0, 0, 118, 48, 20, CREAM, lambda: shelf(s, 6, 8, 2, 4))
    s.app(42, 92, 40, ORANGE)
    s.arrow(P(59, 103, 36), P(59, 103, 2))
    s.badge(*P(59, 48, 10), 3)
    s.badge(*P(76, 98, 74), 1)
    return s.svg()


def step3():
    s = Scene()
    s.laptop(0, 0)
    s.app(-6, 98, 10, ORANGE)
    s.arrow(P(28, 92, 34), P(40, 44, 22))
    s.badge(*P(28, 104, 14), 1)
    return s.svg()


def step4():
    s = Scene()
    s.laptop(0, 0)
    s.laptop(118, -62)
    s.game(76, -34, 78, 2, ORANGE, 34, 9, 42)
    s.arrow(P(74, -25, 84), P(46, 4, 58))
    s.arrow(P(112, -30, 84), P(146, -58, 58))
    return s.svg()


def done():
    s = Scene()
    s.laptop(0, 0, WHITE)
    s.folder(104, -6, 92, 48, 20, TEAL, lambda: shelf(s, 110, 2, 2, 3))
    return s.svg()


def T(nl, en):
    nl, en = (re.sub(r"(?i)\b(map|bestand|folder|file) (?=\d)", lambda m: m[1] + "\u00a0", t) for t in (nl, en))  # keep "map 3" on one line
    return nl if nl == en else f'<span class="nl">{nl}</span><span class="en" lang="en">{en}</span>'


def bullets(items):
    return "<ul>" + "".join(f"<li>{T(*i)}</li>" for i in items) + "</ul>"


def step(n, title, art, lead, points, tag=("Altijd", "Always"), always=True):
    return (f'<section class="step"><header><b class="n">{n}</b><h2>{T(*title)}</h2>'
            f'<span class="tag{"" if always else " open"}">{T(*tag)}</span></header>'
            f'<div class="art">{art}</div><div class="txt"><p class="lead">{T(*lead)}</p>{bullets(points)}</div></section>')


def part(n, name, text):
    return f'<div class="part"><span class="dot">{n}</span><p><b>{name}</b><br>{T(*text)}</p></div>'


def css(fonts):
    faces = "".join(f'@font-face{{font-family:"{fam}";font-weight:{w};font-display:swap;src:url(data:font/woff2;base64,{b64}) format("woff2")}}\n'
                    for fam, w, b64 in fonts)
    return faces + f"""
* {{ box-sizing: border-box; margin: 0; padding: 0 }}
body {{ background: #fff; color: {TEXT}; font: 400 17px/1.55 Inter, "Segoe UI", system-ui, sans-serif }}
main {{ max-width: 940px; margin: 0 auto; padding: 28px 28px 56px }}
html[lang=nl] .en, html[lang=en] .nl {{ display: none }}
h1, h2 {{ font-family: "Inter Display", Inter, "Segoe UI", system-ui, sans-serif; font-weight: 700; color: {PETROL}; line-height: 1.15 }}
h2 {{ font-size: 28px }} h3 {{ font-size: 17px; font-weight: 700; color: {PETROL}; margin-bottom: 8px }}
svg {{ display: block; width: 100%; height: 100% }}
ul {{ list-style: none }} li {{ position: relative; padding-left: 18px; margin-bottom: 8px }}
li::before {{ content: ""; position: absolute; left: 0; top: .62em; width: 6px; height: 6px; background: {BRICK} }}
.lang {{ display: flex; justify-content: flex-end }}
.lang button {{ font: 600 14px/1 Inter, "Segoe UI", sans-serif; color: {PETROL}; background: #fff; border: 1px solid {PETROL}; border-radius: 4px; padding: 9px 13px; cursor: pointer }}
.lang button:hover {{ background: {PETROL}; color: #fff }}
.cover {{ text-align: center }}
.cover .label {{ font-weight: 600; font-size: 18px; color: {BRICK} }}
.cover h1 {{ font-size: clamp(48px, 9vw, 72px); margin: 4px 0 20px }}
.cover .art {{ height: min(500px, 88vw) }}
.facts {{ border-top: 2px solid {PETROL}; margin-top: 28px; padding-top: 16px; display: grid; grid-template-columns: repeat(4, 1fr); gap: 14px }}
.facts small {{ display: block; font-size: 14px; color: {MID} }} .facts b {{ font-size: 19px; color: {PETROL} }}
.map {{ margin-top: 72px }}
.intro {{ max-width: 660px; margin: 12px 0 22px }}
.plan {{ border: 1px solid {LIGHT}; border-radius: 8px; padding: 18px; height: min(500px, 74vw) }}
.parts {{ display: grid; grid-template-columns: 1fr 1fr; gap: 16px 32px; margin: 24px 0 }}
.part {{ display: flex; gap: 12px }} .part b {{ color: {PETROL} }}
.dot {{ flex: none; width: 26px; height: 26px; margin-top: 1px; border-radius: 50%; background: {PETROL}; color: #fff; font-weight: 700; font-size: 14px; line-height: 26px; text-align: center }}
.need {{ display: grid; grid-template-columns: repeat(3, 1fr); gap: 32px; border-top: 1px solid {LIGHT}; padding-top: 22px }}
.key li {{ padding-left: 32px }} .key li::before {{ width: 20px; height: 12px; top: .42em; background: var(--c); border: 1px solid {EDGE} }}
.step {{ margin-top: 56px; border-top: 2px solid {PETROL}; padding-top: 14px; display: grid; grid-template-columns: 1.75fr 1fr; gap: 14px 36px; align-items: center }}
.step header {{ grid-column: 1 / -1; display: flex; align-items: center; gap: 18px }} .step h2 {{ flex: 1 }}
.step .art {{ height: 380px }}
.n {{ font-weight: 800; font-size: 40px; line-height: 1; color: {BRICK} }}
.tag {{ font-weight: 600; font-size: 13px; line-height: 1; color: #fff; background: {PETROL}; border: 1px solid {PETROL}; border-radius: 4px; padding: 8px 11px; white-space: nowrap }}
.tag.open {{ background: #fff; color: {PETROL} }}
.lead {{ font-weight: 600; font-size: 19px; line-height: 1.4; margin-bottom: 12px }}
.end h2 {{ margin-bottom: 10px }} .end p {{ margin-bottom: 12px }}
@media (max-width: 720px) {{
  main {{ padding: 18px 18px 40px }}
  .facts, .parts {{ grid-template-columns: 1fr 1fr }} .need {{ grid-template-columns: 1fr; gap: 20px }}
  .part {{ flex-direction: column; gap: 6px }}
  .step {{ grid-template-columns: 1fr }} .step .art {{ height: 76vw }} .step header {{ gap: 12px }} h2 {{ font-size: 24px }}
}}
@media print {{ .lang {{ display: none }} section {{ break-inside: avoid }} body {{ -webkit-print-color-adjust: exact }} }}
"""


def html(fonts):
    key = "".join(f'<li style="--c:{c}">{T(*t)}</li>' for c, t in [
        (ORANGE, ("Dit doe je nu", "You do this now")), (CREAM, ("Dit staat er al", "Already there")),
        (ARROW, ("Hier gaat het heen", "This is where it goes"))])
    both = ("Windows en Mac", "Windows and Mac")
    body = f"""<main>
<div class="lang"><button type="button" id="lang">{T("English", "Nederlands")}</button></div>
<section class="cover"><p class="label">{T("Wat heb je nodig", "What you need")}</p><h1>TwoFly</h1><div class="art">{cover()}</div>
<div class="facts"><div><small>Windows</small><b>TwoFly.exe</b></div><div><small>Mac</small><b>TwoFly.dmg</b></div>
<div><small>{T("Spellen", "Games")}</small><b>{T("Map Games", "Games folder")}</b></div><div><small>{T("Klaar in", "Ready in")}</small><b>{T("4 stappen", "4 steps")}</b></div></div></section>

<section class="map"><h2>{T("Dit zit er in de map", "What is in the folder")}</h2>
<p class="intro">{T("TwoFly is het startpunt: je ziet er je games, start ze en speelt samen. TwoFly is zelf geen game. De games staan in een eigen map.",
                    "TwoFly is where you start: it shows your games, starts them and lets you play together. TwoFly is not a game itself. The games are in a folder of their own.")}</p>
<div class="plan">{overview()}</div>
<div class="parts">{part(1, "TwoFly.exe", ("TwoFly voor Windows.", "TwoFly for Windows."))}{part(2, "TwoFly.dmg", ("TwoFly voor de Mac.", "TwoFly for the Mac."))}
{part(3, "Games", ("De games, voor Windows en Mac.", "The games, for Windows and Mac."))}{part(4, "GamesMac", ("Extra voor de Mac. Hoort bij map 3.", "Extra for the Mac. Goes with folder 3."))}</div>
<div class="need"><div><h3>{T("Nodig op Windows", "Needed on Windows")}</h3>{bullets([("Bestand 1", "File 1"), ("Map 3", "Folder 3")])}</div>
<div><h3>{T("Nodig op een Mac", "Needed on a Mac")}</h3>{bullets([("Bestand 2", "File 2"), ("Map 3 en map 4", "Folder 3 and folder 4")])}</div>
<div class="key"><h3>{T("Zo lees je de tekeningen", "How to read the drawings")}</h3><ul>{key}</ul></div></div></section>

{step(1, ("Kies je games", "Choose your games"), step1(), ("Zet de games die je wilt spelen in map 3.", "Put the games you want to play in folder 3."), [
    ("Je hebt niet alles nodig. Kies wat je leuk vindt.", "You do not need them all. Take what you like."),
    ("Zit een game in een eigen map? Neem dan die hele map mee.", "Is a game in a folder of its own? Take that whole folder."),
    ("Laat alle namen zoals ze zijn.", "Leave all names as they are.")])}
{step(2, ("Zet TwoFly ernaast", "Put TwoFly next to it"), step2(), ("Zet TwoFly naast map 3, niet erin.", "Put TwoFly next to folder 3, not inside it."), [
    ("Windows: gebruik bestand 1.", "Windows: use file 1."),
    ("Mac: open bestand 2 en sleep TwoFly eruit, naast map 3. Zet map 4 er ook naast.", "Mac: open file 2 and drag TwoFly out of it, next to folder 3. Put folder 4 there too."),
    ("TwoFly zoekt naar een map met de naam Games.", "TwoFly looks for a folder named Games.")])}
{step(3, ("Start TwoFly", "Start TwoFly"), step3(), ("Dubbelklik op TwoFly.", "Double-click TwoFly."), [
    ("Je games verschijnen vanzelf. Mis je er een? Kijk dan of hij in map 3 staat.", "Your games appear by themselves. Is one missing? Check that it is in folder 3."),
    ("Windows waarschuwt de eerste keer? Kies Meer informatie en dan Toch uitvoeren.", "Does Windows warn you the first time? Choose More info, then Run anyway."),
    ("Mac blokkeert hem de eerste keer? Ga naar Systeeminstellingen, Privacy en beveiliging, en kies Toch openen.", "Does your Mac block it the first time? Go to System Settings, Privacy &amp; Security, and choose Open Anyway.")])}
{step(4, ("Speel samen", "Play together"), step4(), ("Kies HOST om een spel te openen, of JOIN om mee te doen.", "Choose HOST to open a game, or JOIN to take part."), [
    ("Iedereen heeft dezelfde game nodig.", "Everyone needs the same game."),
    ("Vraagt je computer om netwerktoegang? Sta het toe, anders vind je elkaar niet.", "Does your computer ask for network access? Allow it, or you will not find each other."),
    ("Via internet speel je meestal met Steam. Zet Steam dan eerst aan.", "Over the internet you usually play through Steam. Start Steam first.")], ("Als je samen speelt", "When you play together"), False)}

<section class="step end"><div class="art">{done()}</div><div class="txt"><h2>{T("Klaar om te spelen", "Ready to play")}</h2>
<p>{T("Voortaan start je alleen nog TwoFly.", "From now on you only start TwoFly.")}</p>{bullets([
    ("TwoFly en de games houden zichzelf bij.", "TwoFly and the games keep themselves up to date."),
    ("Nieuwe game? Zet hem in map 3.", "New game? Put it in folder 3."),
    ("Ruimte nodig? Haal een game weg uit map 3.", "Need space? Remove a game from folder 3.")])}</div></section>
</main>"""
    script = ("const h=document.documentElement;if(!/^nl/i.test(navigator.language||'nl'))h.lang='en';"
              "document.getElementById('lang').onclick=()=>{h.lang=h.lang==='nl'?'en':'nl'}")
    return (f'<!DOCTYPE html>\n<html lang="nl">\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width, initial-scale=1">\n'
            f'<title>TwoFly: wat heb je nodig</title>\n<style>\n{css(fonts)}</style>\n</head>\n<body>\n'
            f'<svg style="position:absolute;width:0;height:0" aria-hidden="true"><defs><image id="tf" href="{icon_uri()}" width="100" height="100"/></defs></svg>\n'
            f'{body}\n<script>{script}</script>\n</body>\n</html>\n')


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    pack = WORK / "Inter-4.1.zip"
    if not pack.exists():
        pack.write_bytes(urllib.request.urlopen(INTER, timeout=120).read())
    z = zipfile.ZipFile(pack)
    # First without fonts, to learn which characters the page uses; then only those go into the file.
    chars = "".join(sorted(set(html([]))))
    fonts = []
    for fam, w, name in [("Inter", 400, "Inter-Regular"), ("Inter", 600, "Inter-SemiBold"), ("Inter", 700, "Inter-Bold"),
                         ("Inter", 800, "Inter-ExtraBold"), ("Inter Display", 700, "InterDisplay-Bold")]:
        font = TTFont(io.BytesIO(z.read(f"web/{name}.woff2")))
        opt = subset.Options()
        opt.flavor = "woff2"
        sub = subset.Subsetter(opt)
        sub.populate(text=chars)
        sub.subset(font)
        buf = io.BytesIO()
        font.flavor = "woff2"
        font.save(buf)
        fonts.append((fam, w, base64.b64encode(buf.getvalue()).decode()))
    OUT.write_text(html(fonts), encoding="utf-8", newline="\n")
    print(OUT, OUT.stat().st_size, "bytes")


if __name__ == "__main__":
    main()
