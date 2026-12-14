"""Builds every logo file the app ships from mark.svg, writing over the upstream files under the same
names, so no code has to change and upstream merges stay free of conflicts.

    python3 lynx/branding/generate.py            # from the repo root; needs rsvg-convert, magick, fontTools

The wordmark is set in Inter Display (SIL OFL) and written as paths: the app's SVG renderer (nanosvg)
does not draw <text>.
"""
import tempfile
import re
import struct
import subprocess
import sys
from pathlib import Path

from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
IMG = REPO / "resources" / "images"
WEB = REPO / "resources" / "web" / "image"
FONT = "/usr/share/fonts/rsms-inter-fonts/InterDisplay-SemiBold.ttf"

ACCENT = "#009789"  # the app's accent colour, as in upstream's wordmark
SLICER = {"light": "#6B6A6A", "dark": "#B6B6B6"}

MARK = (HERE / "mark.svg").read_text()
TILE_BG = re.search(r'<rect [^>]*/>', MARK).group(0)
HEAD = re.sub(r'<svg[^>]*>|</svg>|<rect [^>]*/>', "", MARK).strip()  # the lynx without its tile, 64x64 space


def svg(w, h, body, vb=None):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w:g}" height="{h:g}" '
            f'viewBox="{vb or f"0 0 {w:g} {h:g}"}">{body}</svg>\n')


def tile(x, y, size):
    return f'<g transform="translate({x:g},{y:g}) scale({size / 64:g})">{TILE_BG}{HEAD}</g>'


def head(x, y, size):
    return f'<g transform="translate({x:g},{y:g}) scale({size / 64:g})">{HEAD}</g>'


_font = TTFont(FONT)
_glyphs = _font.getGlyphSet()
_cmap = _font.getBestCmap()
_upm = _font["head"].unitsPerEm


def text(s, x, baseline, size, fill):
    """Text as one path, left edge at x; returns (svg, width)."""
    pen = SVGPathPen(_glyphs)
    k = size / _upm
    cx = 0
    for ch in s:
        g = _cmap[ord(ch)]
        _glyphs[g].draw(TransformPen(pen, (k, 0, 0, -k, x + cx * k, baseline)))
        cx += _glyphs[g].width
    return f'<path d="{pen.getCommands()}" fill="{fill}"/>', cx * k


def wordmark(x, y, cap, theme):
    """'lynx' over 'slicer', top at y; cap is the x-height scale (font size)."""
    a, w1 = text("lynx", x, y + cap * 0.78, cap, ACCENT)
    b, w2 = text("slicer", x, y + cap * 1.62, cap * 0.78, SLICER[theme])
    return a + b, max(w1, w2)


def write(name, content, folder=IMG):
    (folder / name).write_text(content)


def grayscale(s):
    def g(m):
        h = m.group(1)
        r, gg, b = (int(h[i:i + 2], 16) for i in (0, 2, 4))
        v = round(0.299 * r + 0.587 * gg + 0.114 * b)
        return f"#{v:02X}{v:02X}{v:02X}"
    return re.sub(r"#([0-9A-Fa-f]{6})", g, s)


def render(svg_path, out, w, h=None, bg=None):
    cmd = ["rsvg-convert", "-w", str(w)] + (["-h", str(h)] if h else []) + (["-b", bg] if bg else [])
    subprocess.run(cmd + [str(svg_path), "-o", str(out)], check=True)


def png_bytes(svg_text, size):
    p = subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size)], input=svg_text.encode(),
                       capture_output=True, check=True)
    return p.stdout


def icns(svg_text, out):
    """Apple icon file with PNG entries; every macOS since 10.7 reads these."""
    entries = [(b"icp4", 16), (b"icp5", 32), (b"icp6", 64), (b"ic07", 128), (b"ic08", 256),
               (b"ic09", 512), (b"ic10", 1024), (b"ic11", 32), (b"ic12", 64), (b"ic13", 256), (b"ic14", 512)]
    body = b"".join(t + struct.pack(">I", 8 + len(d)) + d for t, d in ((t, png_bytes(svg_text, s)) for t, s in entries))
    out.write_bytes(b"icns" + struct.pack(">I", 8 + len(body)) + body)


def main():
    tmp = Path(tempfile.mkdtemp(prefix="lynx-branding-"))

    # --- square icons ---
    icon = svg(64, 64, tile(0, 0, 64))
    write("OrcaSlicer.svg", icon)
    write("OrcaSlicer_gradient.svg", svg(1024, 1024, tile(0, 0, 1024)))
    write("OrcaSlicer_gray.svg", grayscale(svg(1024, 1024, tile(0, 0, 1024))))
    write("OrcaSlicer_gradient_circle.svg",
          svg(1280, 1280, f'<circle cx="640" cy="640" r="640" fill="#D4E8E6"/>{tile(192, 192, 896)}'))
    narrow = svg(815, 1024, head(-104.5, 0, 1024), vb="0 0 815 1024")
    write("OrcaSlicer_gradient_narrow.svg", narrow)
    write("studio_logo.svg", narrow)

    # --- logo + wordmark ---
    for theme, suffix in (("light", ""), ("dark", "_dark")):
        # The splash screen draws the version at 72 % of its height and the action at 85 %
        # (SplashScreen::OnPaint), so the logo and the wordmark end above 320 of 480.
        wm, ww = wordmark(0, 0, 56, theme)
        size = 142
        x = (480 - ww) / 2
        splash = svg(480, 480, tile((480 - size) / 2, 72, size) + f'<g transform="translate({x:g},228)">{wm}</g>')
        write(f"splash_logo{suffix}.svg", splash)

        wm, _ = wordmark(0, 0, 58, theme)
        about = svg(560, 125, f'<rect x="20" y="123" width="520" height="2" fill="{ACCENT}"/>'
                    + tile(20, 21.22, 80.56) + f'<g transform="translate(118,18)">{wm}</g>')
        write(f"OrcaSlicer_about{suffix}.svg", about)

        wm, _ = wordmark(0, 0, 44, theme)
        write(f"OrcaSlicer_horizontal_{theme}.svg", svg(214, 80, tile(0, 4, 72) + f'<g transform="translate(82,2)">{wm}</g>'))

    # --- raster ---
    icon_file = IMG / "OrcaSlicer.svg"
    for name, size in (("OrcaSlicer_32px.png", 32), ("OrcaSlicer_64.png", 64), ("OrcaSlicer_128px.png", 128),
                       ("OrcaSlicer-mac_128px.png", 128), ("OrcaSlicer_154.png", 154), ("OrcaSlicer.png", 154),
                       ("OrcaSlicerTitle.png", 154), ("OrcaSlicer_154_title.png", 184), ("OrcaSlicer_192px.png", 192)):
        render(icon_file, IMG / name, size)
    gray = tmp / "gray.svg"
    gray.write_text(grayscale(icon))
    render(gray, IMG / "OrcaSlicer_192px_grayscale.png", 192)
    bare = tmp / "head.svg"
    bare.write_text(svg(64, 64, HEAD))
    render(bare, IMG / "OrcaSlicer_192px_transparent.png", 192)
    render(icon_file, WEB / "logo.png", 128)
    big = tmp / "logo2.svg"
    big.write_text(svg(339, 406, f'<rect width="339" height="406" fill="#FFFFFF"/>{head(-3.5, 31.5, 346)}'))
    render(big, tmp / "logo2.png", 339, 406)
    subprocess.run(["magick", str(tmp / "logo2.png"), "-alpha", "off", "-type", "TrueColor", str(WEB / "logo2.png")], check=True)

    # --- Windows / macOS icon files ---
    sizes = (16, 24, 32, 48, 64, 256)
    pngs = []
    for s in sizes:
        p = tmp / f"ico{s}.png"
        p.write_bytes(png_bytes(icon, s))
        pngs.append(str(p))
    subprocess.run(["magick", *pngs, str(IMG / "OrcaSlicer.ico")], check=True)
    p256 = tmp / "ico256.png"
    subprocess.run(["magick", str(p256), str(IMG / "OrcaSlicer-mac_256px.ico")], check=True)
    p154 = tmp / "ico154.png"
    p154.write_bytes(png_bytes(icon, 154))
    subprocess.run(["magick", str(p154), str(IMG / "OrcaSlicerTitle.ico")], check=True)
    icns(icon, IMG / "OrcaSlicer.icns")
    print("written to", IMG, "and", WEB)


if __name__ == "__main__":
    sys.exit(main())
