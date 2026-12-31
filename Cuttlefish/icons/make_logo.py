#!/usr/bin/env python3
# The icon: make_logo.py <folder> teal-skin writes sepia-cuttlefish.svg (the scalable one, with skin detail) and
# sepia-cuttlefish-<16|22|24|32|48|64>.svg, each drawn for its own pixel size (bolder parts, mosaic cells on the pixel
# grid): the side view in teal on a transparent square, long arms and two tentacles, facing right and tilted 45 degrees
# head down (pupil kept level); installed as SVGs (see ../CMakeLists.txt). Without skin detail: teal-tilt; sepia:
# sepia-long-right; other colour schemes: colours.
# Earlier drafts: make_logo.py <folder> (side view, colour schemes), front, cameras, sepia, sepia2, icon (the front
# view), top, tilted, compare, true (a longer side view), photo (from a photo, head raised, arms curled), eye and
# eye-ring (a W-pupil eye emblem).
# No clip paths, masks or patterns: Qt SVG (Plasma's icons) does not draw them.
import sys

PALETTES = {
    # name: sky top, sky bottom, mantle top, mantle mid, mantle bottom, head, arm root, arm tip, fin, bands, eye white,
    #       iris
    "ember": ("#0d1b3d", "#06343f", "#f08a4b", "#d2603a", "#a8412d", "#d76a40", "#d8693f", "#f3a46a", "#f9c384", "#7d2a1f",
              "#fff1cf", "#e9a93c"),
    "abyss": ("#140a2e", "#05202b", "#5ee6d0", "#25b3b0", "#127a86", "#2bb8b2", "#22a7a6", "#8ff2e2", "#b9fff2", "#0b4f5a",
              "#f2fffb", "#ffd24a"),
    "orchid": ("#0b1030", "#2a0d3a", "#e58cf2", "#b25ad6", "#7a35a8", "#bb63dc", "#a956cf", "#f2b6fa", "#f8d4ff", "#4a1a66",
               "#fff4ff", "#7df0ff"),
    "moon": ("#0a0f1c", "#18233a", "#e8eef8", "#b9c6dc", "#8395b5", "#c3cfe3", "#aebcd6", "#f4f7fc", "#ffffff", "#5b6b8c",
             "#ffffff", "#f5b942"),
    "reef": ("#06263a", "#0a4a4a", "#ffcf5a", "#f2a531", "#c9741c", "#f0a83a", "#e89a2e", "#ffe29a", "#fff0c0", "#8a4a10",
             "#fffbe8", "#3ac0ff"),
}

BAYER = ("#ff4f5e", "#4fe08a", "#4d8dff")


def header(p, small):
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
  <!-- Cuttlefish{" (title bar size)" if small else ""}: a cuttlefish under the night sky; its skin turns into a Bayer
       mosaic towards the tail. No clip paths or masks: Qt SVG (Plasma's icons) does not draw them. -->
  <defs>
    <linearGradient id="sky" x1="0" y1="0" x2="0.4" y2="1">
      <stop offset="0" stop-color="{sky0}"/>
      <stop offset="1" stop-color="{sky1}"/>
    </linearGradient>
    <linearGradient id="mantle" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{m0}"/>
      <stop offset="0.6" stop-color="{m1}"/>
      <stop offset="1" stop-color="{m2}"/>
    </linearGradient>
    <linearGradient id="arm" x1="1" y1="0" x2="0" y2="0">
      <stop offset="0" stop-color="{arm0}"/>
      <stop offset="1" stop-color="{arm1}"/>
    </linearGradient>
    <linearGradient id="shade" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0.4" stop-color="#000" stop-opacity="0"/>
      <stop offset="0.9" stop-color="#000" stop-opacity="0.4"/>
    </linearGradient>
    <radialGradient id="glow" cx="0.5" cy="0.5" r="0.5">
      <stop offset="0" stop-color="#7fd6ff" stop-opacity="0.28"/>
      <stop offset="1" stop-color="#7fd6ff" stop-opacity="0"/>
    </radialGradient>
  </defs>
'''


def mosaic(cx, cy, rx, ry, pitch, size, start, ramp, radius):
    cells = []
    for j in range(-12, 13):
        for i in range(-20, 20):
            x = cx + i * pitch
            y = cy + j * pitch
            if not all(((x + dx - cx) / rx) ** 2 + ((y + dy - cy) / ry) ** 2 <= 1 for dx in (0, size) for dy in (0, size)):
                continue
            t = min(1.0, max(0.0, (x + size / 2 - start) / ramp))
            a = t * t * (3 - 2 * t)
            if a < 0.03:
                continue
            colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
            cells.append(f'    <rect x="{x:.1f}" y="{y:.1f}" width="{size}" height="{size}" rx="{radius}" '
                         f'fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
    return "  <g>\n" + "\n".join(cells) + "\n  </g>\n"


def turned_eye(svg, angle, x, y):
    # A cuttlefish keeps its pupil level when it tilts: the eye turned back by angle about its middle.
    return f'  <g transform="rotate({angle} {x} {y})">\n{svg}  </g>\n' if angle else svg


# More detail for the scalable drawing: a see-through rippling fin with a pale edge, a glossy sheen and papillae over
# the eye (a siphon under the head was tried: tilted, it looked like a handle). Coordinates as detailed(): mantle ellipse
# (150, 134, 78, 42), head (78, 134, 28, 26), eye (80, 126, 14.5).
def fin_skirt(fin, edge):
    # The fin all round the mantle but its front: a translucent ribbon rippling in width, its outer edge pale, with
    # the old bead dots kept faint along it (like the dots on a real fin's edge).
    import math
    cx, cy, rx, ry = 150, 134, 78, 42
    outer, inner = [], []
    for k in range(121):
        # From the top front (30 degrees round from the front), over the tail, to the bottom front.
        a = math.radians(30 + 300 * k / 120)
        x, y = math.cos(a), -math.sin(a)
        t = k / 120
        taper = min(1.0, t * 6, (1 - t) * 6)
        w = (7 + 2.2 * math.sin(t * 22 * 2 * math.pi)) * taper
        outer.append((cx - (rx + w) * x, cy + (ry + w) * y))
        inner.append((cx - (rx - 2) * x, cy + (ry - 2) * y))
    d = "M" + " L".join(f"{x:.1f} {y:.1f}" for x, y in outer + inner[::-1]) + " Z"
    edge_d = "M" + " L".join(f"{x:.1f} {y:.1f}" for x, y in outer[4:-4])
    dots = "".join(f'    <circle cx="{outer[k][0] + (inner[k][0] - outer[k][0]) * 0.3:.1f}" '
                   f'cy="{outer[k][1] + (inner[k][1] - outer[k][1]) * 0.3:.1f}" r="1.5"/>\n'
                   for k in range(6, 115, 4))
    return (f'  <path d="{d}" fill="{fin}" fill-opacity="0.45"/>\n'
            f'  <path d="{edge_d}" fill="none" stroke="{edge}" stroke-opacity="0.5" stroke-width="1.1" '
            f'stroke-linejoin="round"/>\n'
            f'  <g fill="{edge}" fill-opacity="0.7">\n{dots}  </g>\n')


def sheen():
    # Gloss: a bright streak along the back and a faint iridescent shimmer low on the mantle.
    return '''  <defs>
    <linearGradient id="shimmer" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0" stop-color="#ffd0f0" stop-opacity="0"/>
      <stop offset="0.35" stop-color="#ffd0f0" stop-opacity="0.35"/>
      <stop offset="0.65" stop-color="#fff3b0" stop-opacity="0.3"/>
      <stop offset="1" stop-color="#b0f0ff" stop-opacity="0"/>
    </linearGradient>
  </defs>
  <path d="M96 150 C120 166 180 170 214 150 C186 160 126 160 96 150 Z" fill="url(#shimmer)"/>
  <path d="M104 104 C130 94 176 94 206 108" fill="none" stroke="#fff" stroke-opacity="0.55" stroke-width="3"
        stroke-linecap="round"/>
  <path d="M112 109 C134 102 162 101 184 106" fill="none" stroke="#fff" stroke-opacity="0.25" stroke-width="5"
        stroke-linecap="round"/>
'''


def papillae(head, rim):
    # Little pointed skin bumps raised over the eye.
    import math
    ex, ey, er = 80, 126, 14.5
    s = ""
    for deg, h in ((-150, 4.5), (-120, 6.5), (-90, 7.5), (-60, 6.5), (-30, 4.5)):
        a = math.radians(deg)
        bx, by = ex + er * 1.25 * math.cos(a), ey + er * 1.25 * math.sin(a)
        tx, ty = ex + (er * 1.25 + h) * math.cos(a), ey + (er * 1.25 + h) * math.sin(a)
        nx, ny = -math.sin(a) * 3.2, math.cos(a) * 3.2
        s += (f'  <path d="M{bx - nx:.1f} {by - ny:.1f} Q{tx:.1f} {ty:.1f} {bx + nx:.1f} {by + ny:.1f} Z" '
              f'fill="{head}" stroke="{rim}" stroke-opacity="0.55" stroke-width="1.1" stroke-linejoin="round"/>\n')
    return s


def detailed(p, eye_turn=0, skin=False, extras=False):
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = header(p, False)
    s += '''
  <rect width="256" height="256" rx="56" fill="url(#sky)"/>
  <g fill="#e8f1ff">
    <circle cx="40" cy="44" r="2"/>
    <circle cx="86" cy="28" r="1.4"/>
    <circle cx="132" cy="52" r="1.6"/>
    <circle cx="214" cy="80" r="1.4"/>
    <circle cx="30" cy="96" r="1.2"/>
    <circle cx="170" cy="30" r="1.2"/>
    <circle cx="58" cy="214" r="1.4"/>
    <circle cx="222" cy="212" r="1.6"/>
    <circle cx="150" cy="226" r="1.1"/>
  </g>
  <circle cx="206" cy="46" r="22" fill="url(#glow)"/>
  <path d="M206 30 L208.2 43.8 L222 46 L208.2 48.2 L206 62 L203.8 48.2 L190 46 L203.8 43.8 Z" fill="#fff7d6"/>
'''
    s += f'''
  <!-- The fin all round the mantle, rippling. -->
  <ellipse cx="150" cy="134" rx="86" ry="51" fill="{fin}" fill-opacity="0.22"/>
  <ellipse cx="150" cy="134" rx="84" ry="49" fill="none" stroke="{fin}" stroke-width="6" stroke-linecap="round"
           stroke-dasharray="0.1 8.5" stroke-opacity="0.75"/>

  <!-- Arms, reaching forward. -->
  <path d="M60 124 C44 112 32 104 14 104 C30 110 42 120 56 132 Z" fill="url(#arm)"/>
  <path d="M58 132 C42 126 28 124 10 128 C28 130 42 136 56 140 Z" fill="url(#arm)"/>
  <path d="M58 140 C42 142 28 148 12 158 C30 152 44 150 58 148 Z" fill="url(#arm)"/>
  <path d="M62 146 C50 154 40 164 30 178 C44 166 54 160 66 152 Z" fill="url(#arm)"/>

  <!-- Mantle, with its skin turning into a Bayer mosaic. -->
  <ellipse cx="150" cy="134" rx="78" ry="42" fill="url(#mantle)"/>
  <ellipse cx="150" cy="134" rx="78" ry="42" fill="url(#shade)"/>
'''
    s += mosaic(150, 134, 78, 42, 8.0, 6.4, 112, 80, 1.5)
    s += '  <ellipse cx="146" cy="112" rx="52" ry="12" fill="#fff" fill-opacity="0.16"/>\n'
    if skin:
        s += "  <!-- Wavy zebra bands of a cuttlefish, and pale speckles. -->\n"
        s += skin_bands("detailed", bands) + skin_speckles("detailed", "#f2dcb8", "mantle")
    else:
        s += f'''  <!-- Zebra bands of a cuttlefish, on the front half. -->
  <g fill="none" stroke="{bands}" stroke-opacity="0.45" stroke-width="5" stroke-linecap="round">
    <path d="M100 106 q7 28 0 56"/>
    <path d="M118 100 q8 34 0 68"/>
    <path d="M136 98 q8 36 0 72"/>
  </g>
'''
    if extras:
        s += "  <!-- Gloss. -->\n" + sheen()
    s += f'''
  <!-- Head and eye, with the W-shaped pupil. -->
  <ellipse cx="78" cy="134" rx="28" ry="26" fill="{head}"/>
'''
    if skin:
        s += skin_head("detailed", bands, "#f2dcb8")
    if extras:
        s += "  <!-- Papillae over the eye. -->\n" + papillae(head, bands)
    s += turned_eye(rich_eye(80, 126, 14.5, 11, 2.6, bands, 2), eye_turn, 80, 126)
    s += "</svg>\n"
    if extras:
        beads = f'''  <ellipse cx="150" cy="134" rx="86" ry="51" fill="{fin}" fill-opacity="0.22"/>
  <ellipse cx="150" cy="134" rx="84" ry="49" fill="none" stroke="{fin}" stroke-width="6" stroke-linecap="round"
           stroke-dasharray="0.1 8.5" stroke-opacity="0.75"/>
'''
        assert beads in s
        s = s.replace(beads, fin_skirt(fin, "#f2dcb8"))
    return s


def simple(p):
    # Bigger and bolder: the fish fills the square, three thick arms, a 4 x 2 mosaic, a large eye; no stars or fin.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = header(p, True)
    s += f'''
  <rect width="256" height="256" rx="56" fill="url(#sky)"/>
  <path d="M206 22 L210 44 L232 48 L210 52 L206 74 L202 52 L180 48 L202 44 Z" fill="#fff7d6"/>

  <!-- Arms. -->
  <path d="M66 110 C46 96 30 88 6 90 C26 100 40 114 56 132 Z" fill="url(#arm)"/>
  <path d="M60 128 C40 128 24 134 4 148 C26 144 42 146 60 150 Z" fill="url(#arm)"/>
  <path d="M66 150 C52 166 40 182 30 204 C48 186 62 176 78 164 Z" fill="url(#arm)"/>

  <!-- Mantle with the fin edge. -->
  <ellipse cx="152" cy="138" rx="98" ry="62" fill="{fin}" fill-opacity="0.45"/>
  <ellipse cx="152" cy="138" rx="90" ry="54" fill="url(#mantle)"/>
'''
    # Two rows of four large cells on the tail half.
    cells = []
    for row in range(2):
        for col in range(4):
            colour = (BAYER[0], BAYER[1]) if row == 0 else (BAYER[1], BAYER[2])
            x = 150 + col * 23
            y = 113 + row * 26
            cells.append(f'    <rect x="{x}" y="{y}" width="19" height="22" rx="4" fill="{colour[col % 2]}"/>')
    s += "  <g>\n" + "\n".join(cells) + "\n  </g>\n"
    s += f'''
  <!-- Head and a large eye with the W pupil. -->
  <ellipse cx="82" cy="138" rx="40" ry="38" fill="{head}"/>
  <circle cx="84" cy="128" r="25" fill="{white}"/>
  <circle cx="84" cy="128" r="19" fill="{iris}"/>
  <path d="M67 121 C70 138 77 140 80 129 C82 121 86 121 88 129 C91 140 98 138 101 121" fill="none"
        stroke="#121212" stroke-width="7.5" stroke-linecap="round" stroke-linejoin="round"/>
</svg>
'''
    return s



def mosaic_vertical(cx, cy, rx, ry, pitch, size, top, ramp, radius):
    # Cells inside the ellipse, strongest at the top, fading out over ramp below top.
    cells = []
    for j in range(-12, 13):
        for i in range(-20, 20):
            x = cx - size / 2 + i * pitch
            y = cy + j * pitch
            if not all(((x + dx - cx) / rx) ** 2 + ((y + dy - cy) / ry) ** 2 <= 1 for dx in (0, size) for dy in (0, size)):
                continue
            t = min(1.0, max(0.0, 1 - (y + size / 2 - top) / ramp))
            a = t * t * (3 - 2 * t)
            if a < 0.03:
                continue
            colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
            cells.append(f'    <rect x="{x:.1f}" y="{y:.1f}" width="{size}" height="{size}" rx="{radius}" '
                         f'fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
    return "  <g>\n" + "\n".join(cells) + "\n  </g>\n"


def eye(x, y, r, white, iris, stroke, rim="#3d4a66"):
    # The white with a dark rim (it stands out on a pale head), the iris and the W-shaped pupil.
    w = r * 0.62
    return f'''  <circle cx="{x}" cy="{y}" r="{r + r * 0.1:.1f}" fill="{rim}"/>
  <circle cx="{x}" cy="{y}" r="{r}" fill="{white}"/>
  <circle cx="{x}" cy="{y}" r="{r * 0.76:.1f}" fill="{iris}"/>
  <path d="M{x - w:.1f} {y - r * 0.28:.1f} C{x - w * 0.8:.1f} {y + r * 0.45:.1f} {x - w * 0.3:.1f} {y + r * 0.5:.1f} {x - w * 0.15:.1f} {y + r * 0.05:.1f}
           C{x - w * 0.05:.1f} {y - r * 0.3:.1f} {x + w * 0.05:.1f} {y - r * 0.3:.1f} {x + w * 0.15:.1f} {y + r * 0.05:.1f}
           C{x + w * 0.3:.1f} {y + r * 0.5:.1f} {x + w * 0.8:.1f} {y + r * 0.45:.1f} {x + w:.1f} {y - r * 0.28:.1f}" fill="none"
        stroke="#121212" stroke-width="{stroke}" stroke-linecap="round" stroke-linejoin="round"/>
'''


def arms(specs):
    # Tapering arms hanging from the head: (root x, root half width, tip x, tip y, bend).
    out = []
    for rx_, half, tx, ty, bend in specs:
        top = 168
        out.append(f'  <path d="M{rx_ - half} {top} C{rx_ - half + bend} {top + 30} {tx - 3} {ty - 25} {tx} {ty} '
                   f'C{tx + 3} {ty - 25} {rx_ + half + bend} {top + 30} {rx_ + half} {top} Z" fill="url(#armv)"/>')
    return "\n".join(out) + "\n"


def front_detailed(p):
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = header(p, False).replace("a cuttlefish under the night sky; its skin turns into a Bayer\n       mosaic towards the tail.",
                                 "a cuttlefish seen from the front under the night sky; the top of\n       its mantle turns into a Bayer mosaic.")
    s = s.replace("  </defs>", f'''    <linearGradient id="armv" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{arm0}"/>
      <stop offset="1" stop-color="{arm1}"/>
    </linearGradient>
    <linearGradient id="shadev" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#000" stop-opacity="0.35"/>
      <stop offset="0.55" stop-color="#000" stop-opacity="0"/>
    </linearGradient>
  </defs>''')
    s += '''
  <rect width="256" height="256" rx="56" fill="url(#sky)"/>
  <g fill="#e8f1ff">
    <circle cx="34" cy="40" r="2"/>
    <circle cx="70" cy="22" r="1.4"/>
    <circle cx="26" cy="120" r="1.4"/>
    <circle cx="232" cy="118" r="1.2"/>
    <circle cx="36" cy="200" r="1.4"/>
    <circle cx="224" cy="196" r="1.6"/>
    <circle cx="128" cy="16" r="1.1"/>
  </g>
  <circle cx="212" cy="40" r="22" fill="url(#glow)"/>
  <path d="M212 24 L214.2 37.8 L228 40 L214.2 42.2 L212 56 L209.8 42.2 L196 40 L209.8 37.8 Z" fill="#fff7d6"/>
'''
    s += f'''
  <!-- The fin around the mantle, rippling. -->
  <ellipse cx="128" cy="100" rx="90" ry="62" fill="{fin}" fill-opacity="0.18"/>
  <ellipse cx="128" cy="100" rx="88" ry="60" fill="none" stroke="{fin}" stroke-width="6" stroke-linecap="round"
           stroke-dasharray="0.1 8.5" stroke-opacity="0.8"/>

  <!-- Arms hanging down, fanned out. -->
'''
    s += arms([(128, 7, 128, 238, 0), (114, 7, 100, 232, -2), (142, 7, 156, 232, 2), (100, 7, 74, 222, -4),
               (156, 7, 182, 222, 4), (90, 6, 54, 204, -6), (166, 6, 202, 204, 6)])
    s += f'''
  <!-- Mantle, its top turning into a Bayer mosaic. -->
  <ellipse cx="128" cy="100" rx="80" ry="54" fill="url(#mantle)"/>
  <ellipse cx="128" cy="100" rx="80" ry="54" fill="url(#shadev)"/>
'''
    s += mosaic_vertical(128, 100, 80, 54, 8.0, 6.4, 50, 62, 1.5)
    s += f'''  <ellipse cx="128" cy="70" rx="40" ry="10" fill="#fff" fill-opacity="0.14"/>

  <!-- Head, with an eye on each side. -->
  <ellipse cx="128" cy="150" rx="62" ry="36" fill="{head}"/>
  <path d="M104 172 Q128 182 152 172" fill="none" stroke="{bands}" stroke-opacity="0.5" stroke-width="3" stroke-linecap="round"/>
'''
    s += eye(96, 146, 17, white, iris, 4.0)
    s += eye(160, 146, 17, white, iris, 4.0)
    s += '''  <circle cx="101" cy="140" r="2.4" fill="#fff"/>
  <circle cx="165" cy="140" r="2.4" fill="#fff"/>
</svg>
'''
    return s


def front_simple(p):
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = header(p, True).replace("a cuttlefish under the night sky; its skin turns into a Bayer\n       mosaic towards the tail.",
                                "a cuttlefish seen from the front; the top of its mantle is a\n       Bayer mosaic.")
    s = s.replace("  </defs>", f'''    <linearGradient id="armv" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{arm0}"/>
      <stop offset="1" stop-color="{arm1}"/>
    </linearGradient>
  </defs>''')
    s += f'''
  <rect width="256" height="256" rx="56" fill="url(#sky)"/>
  <path d="M218 18 L222 38 L242 42 L222 46 L218 66 L214 46 L194 42 L214 38 Z" fill="#fff7d6"/>
  <ellipse cx="128" cy="96" rx="104" ry="70" fill="{fin}" fill-opacity="0.4"/>
'''
    for rx_, half, tx, ty, bend in [(128, 13, 128, 246, 0), (102, 13, 80, 238, -4), (154, 13, 176, 238, 4),
                                    (82, 12, 34, 214, -8), (174, 12, 222, 214, 8)]:
        top = 160
        s += (f'  <path d="M{rx_ - half} {top} C{rx_ - half + bend} {top + 30} {tx - 5} {ty - 30} {tx} {ty} '
              f'C{tx + 5} {ty - 30} {rx_ + half + bend} {top + 30} {rx_ + half} {top} Z" fill="url(#armv)"/>\n')
    s += '  <ellipse cx="128" cy="96" rx="94" ry="62" fill="url(#mantle)"/>\n  <g>\n'
    for row in range(2):
        for col in range(4):
            colour = (BAYER[0], BAYER[1]) if row == 0 else (BAYER[1], BAYER[2])
            s += f'    <rect x="{80 + col * 25}" y="{44 + row * 27}" width="21" height="23" rx="4" fill="{colour[col % 2]}"/>\n'
    s += f'''  </g>
  <ellipse cx="128" cy="150" rx="78" ry="42" fill="{head}"/>
'''
    s += eye(90, 146, 28, white, iris, 7.5)
    s += eye(166, 146, 28, white, iris, 7.5)
    s += "</svg>\n"
    return s



def tapered(root_x, root_y, half, tip_x, tip_y, bend, fill):
    # A tapering arm from a root of 2 * half to a point, bent sideways by bend.
    return (f'  <path d="M{root_x - half} {root_y} C{root_x - half + bend} {root_y + (tip_y - root_y) * 0.5:.0f} '
            f'{tip_x - 2 + bend * 0.5:.0f} {tip_y - 12} {tip_x} {tip_y} C{tip_x + 2 + bend * 0.5:.0f} {tip_y - 12} '
            f'{root_x + half + bend} {root_y + (tip_y - root_y) * 0.5:.0f} {root_x + half} {root_y} Z" fill="{fill}"/>\n')


def astro_camera(x, y, r):
    # A round cooled camera seen from the front: body, ring, sensor window.
    return f'''  <circle cx="{x}" cy="{y}" r="{r}" fill="#2b3448" stroke="#9fb0cc" stroke-width="2.5"/>
  <circle cx="{x}" cy="{y}" r="{r * 0.66:.1f}" fill="#111725" stroke="#55627e" stroke-width="1.5"/>
  <rect x="{x - r * 0.34:.1f}" y="{y - r * 0.26:.1f}" width="{r * 0.68:.1f}" height="{r * 0.52:.1f}" rx="1.5" fill="#3b56b0"/>
  <rect x="{x - r * 0.3:.1f}" y="{y - r * 0.22:.1f}" width="{r * 0.25:.1f}" height="{r * 0.14:.1f}" fill="#9fc0ff" fill-opacity="0.7"/>
'''


def cube_camera(x, y, s):
    # A machine-vision camera: a cube with a lens.
    return f'''  <rect x="{x - s / 2:.1f}" y="{y - s / 2:.1f}" width="{s}" height="{s}" rx="{s * 0.16:.1f}" fill="#39424f" stroke="#9fb0cc" stroke-width="2.5"/>
  <circle cx="{x}" cy="{y}" r="{s * 0.32:.1f}" fill="#111725" stroke="#55627e" stroke-width="1.5"/>
  <circle cx="{x}" cy="{y}" r="{s * 0.17:.1f}" fill="#2d4a8a"/>
  <circle cx="{x - s * 0.08:.1f}" cy="{y - s * 0.08:.1f}" r="{s * 0.05:.1f}" fill="#cfe0ff"/>
'''


def webcam(x, y, w):
    # A webcam: a rounded bar with a lens and a light.
    h = w * 0.45
    return f'''  <rect x="{x - w / 2:.1f}" y="{y - h / 2:.1f}" width="{w}" height="{h:.1f}" rx="{h / 2:.1f}" fill="#2b3448" stroke="#9fb0cc" stroke-width="2.5"/>
  <circle cx="{x}" cy="{y}" r="{h * 0.34:.1f}" fill="#111725" stroke="#55627e" stroke-width="1.5"/>
  <circle cx="{x}" cy="{y}" r="{h * 0.16:.1f}" fill="#2d4a8a"/>
  <circle cx="{x + w * 0.3:.1f}" cy="{y}" r="{h * 0.09:.1f}" fill="#4fe08a"/>
'''


def club(x, y, angle, length, width, fill):
    # The tentacle's club, gripping a camera, with a few suckers.
    return f'''  <g transform="translate({x} {y}) rotate({angle})">
    <ellipse cx="0" cy="0" rx="{length / 2}" ry="{width / 2}" fill="{fill}"/>
    <circle cx="{-length * 0.2:.1f}" cy="{width * 0.15:.1f}" r="1.3" fill="#8395b5"/>
    <circle cx="0" cy="{width * 0.2:.1f}" r="1.3" fill="#8395b5"/>
    <circle cx="{length * 0.2:.1f}" cy="{width * 0.15:.1f}" r="1.3" fill="#8395b5"/>
  </g>
'''


def camera_detailed(p):
    # From the front, eight arms and two tentacles; the tentacles grip an astro camera and a machine-vision camera,
    # the middle arms hold a webcam.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = header(p, False).replace("a cuttlefish under the night sky; its skin turns into a Bayer\n       mosaic towards the tail.",
                                 "a cuttlefish seen from the front under the night sky, holding cameras with\n       its two tentacles and middle arms; the top of its mantle turns into a Bayer mosaic.")
    s = s.replace("  </defs>", f'''    <linearGradient id="armv" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{arm0}"/>
      <stop offset="1" stop-color="{arm1}"/>
    </linearGradient>
    <linearGradient id="shadev" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#000" stop-opacity="0.35"/>
      <stop offset="0.55" stop-color="#000" stop-opacity="0"/>
    </linearGradient>
  </defs>''')
    s += '''
  <rect width="256" height="256" rx="56" fill="url(#sky)"/>
  <g fill="#e8f1ff">
    <circle cx="34" cy="40" r="2"/>
    <circle cx="70" cy="22" r="1.4"/>
    <circle cx="24" cy="110" r="1.4"/>
    <circle cx="234" cy="108" r="1.2"/>
    <circle cx="128" cy="14" r="1.1"/>
    <circle cx="186" cy="24" r="1.2"/>
  </g>
  <circle cx="214" cy="40" r="20" fill="url(#glow)"/>
  <path d="M214 25 L216 38 L229 40 L216 42 L214 55 L212 42 L199 40 L212 38 Z" fill="#fff7d6"/>
'''
    s += f'''
  <!-- The fin around the mantle, rippling. -->
  <ellipse cx="128" cy="84" rx="80" ry="54" fill="{fin}" fill-opacity="0.18"/>
  <ellipse cx="128" cy="84" rx="78" ry="52" fill="none" stroke="{fin}" stroke-width="5.5" stroke-linecap="round"
           stroke-dasharray="0.1 8" stroke-opacity="0.8"/>

  <!-- The two tentacles, longer and thinner, out to the cameras at the sides. -->
  <g fill="none" stroke="{arm0}" stroke-width="4.5" stroke-linecap="round">
    <path d="M118 146 C104 176 76 170 56 196"/>
    <path d="M138 146 C152 176 180 170 200 196"/>
  </g>
'''
    s += astro_camera(44, 214, 20)
    s += cube_camera(212, 214, 36)
    s += club(55, 194, -40, 18, 9, arm1)
    s += club(201, 194, 40, 18, 9, arm1)
    s += '\n  <!-- Eight arms; the middle two hold the webcam. -->\n'
    for rx_, tx, ty, bend in [(98, 74, 196, -6), (106, 88, 206, -4), (150, 168, 206, 4), (158, 182, 196, 6),
                              (114, 104, 214, -2), (142, 152, 214, 2)]:
        s += tapered(rx_, 146, 5.5, tx, ty, bend, "url(#armv)")
    s += webcam(128, 228, 44)
    for rx_, tx, ty, bend in [(122, 112, 226, -1), (134, 144, 226, 1)]:
        s += tapered(rx_, 146, 5.5, tx, ty, bend, "url(#armv)")
    s += f'''
  <!-- Mantle, its top turning into a Bayer mosaic. -->
  <ellipse cx="128" cy="84" rx="72" ry="47" fill="url(#mantle)"/>
  <ellipse cx="128" cy="84" rx="72" ry="47" fill="url(#shadev)"/>
'''
    s += mosaic_vertical(128, 84, 72, 47, 7.5, 6.0, 40, 54, 1.4)
    s += f'''  <ellipse cx="128" cy="58" rx="36" ry="9" fill="#fff" fill-opacity="0.14"/>

  <!-- Head, with an eye on each side. -->
  <ellipse cx="128" cy="128" rx="56" ry="31" fill="{head}"/>
  <path d="M106 148 Q128 157 150 148" fill="none" stroke="{bands}" stroke-opacity="0.5" stroke-width="3" stroke-linecap="round"/>
'''
    s += eye(99, 124, 15, white, iris, 3.6)
    s += eye(157, 124, 15, white, iris, 3.6)
    s += '''  <circle cx="103.5" cy="118.5" r="2.1" fill="#fff"/>
  <circle cx="161.5" cy="118.5" r="2.1" fill="#fff"/>
</svg>
'''
    return s



def sepia_ink():
    # A cloud of sepia ink behind the cuttlefish (Sepia is its genus; the pigment was made from its ink), curling
    # into an S: soft puffs along the curve, a darker core and a few drops.
    import math
    out = ['  <!-- Sepia ink, curling into an S. -->', '  <g>']
    # The S: from the top right, round to the left, across, and round to the bottom right... as a list of points.
    points = []
    for k in range(0, 61):
        t = k / 60.0
        # Two half circles: the top one turning left, the bottom one turning right.
        if t < 0.5:
            a = math.pi * ( -0.15 + 1.3 * ( t / 0.5 ) )
            x = 128 + 62 * math.cos( a ) * -1 + 0
            y = 92 - 52 * math.sin( a ) * -1 * -1
            x, y = 128 + 60 * math.cos( a ), 82 - 48 * math.sin( a )
        else:
            a = math.pi * ( 1.15 - 1.3 * ( ( t - 0.5 ) / 0.5 ) )
            x, y = 128 - 60 * math.cos( a ), 178 - 48 * math.sin( a ) * -1
        points.append( ( x, y ) )
    for k, ( x, y ) in enumerate( points ):
        r = 22 + 8 * math.sin( k * 0.9 )
        out.append( f'    <circle cx="{x:.1f}" cy="{y:.1f}" r="{r:.1f}" fill="url(#ink)"/>' )
    path = "M" + " L".join( f"{x:.1f} {y:.1f}" for x, y in points )
    out.append( f'    <path d="{path}" fill="none" stroke="#5a3418" stroke-opacity="0.55" stroke-width="16" stroke-linecap="round" stroke-linejoin="round"/>' )
    out.append( f'    <path d="{path}" fill="none" stroke="#b07a45" stroke-opacity="0.35" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"/>' )
    for x, y, r in ( ( 224, 150, 4 ), ( 232, 166, 2.5 ), ( 30, 154, 3.5 ), ( 22, 170, 2 ) ):
        out.append( f'    <circle cx="{x}" cy="{y}" r="{r}" fill="#8a5a2b" fill-opacity="0.7"/>' )
    out.append( '  </g>' )
    return "\n".join( out ) + "\n"


def sepia_detailed(p):
    s = camera_detailed(p)
    s = s.replace("  </defs>", '''    <radialGradient id="ink" cx="0.5" cy="0.5" r="0.5">
      <stop offset="0" stop-color="#704214" stop-opacity="0.55"/>
      <stop offset="0.6" stop-color="#704214" stop-opacity="0.25"/>
      <stop offset="1" stop-color="#704214" stop-opacity="0"/>
    </radialGradient>
  </defs>''')
    s = s.replace("  <!-- The fin around the mantle, rippling. -->", sepia_ink() + "\n  <!-- The fin around the mantle, rippling. -->")
    s = s.replace("holding cameras with\n       its two tentacles and middle arms;", "holding cameras with\n       its two tentacles and middle arms, in a cloud of sepia ink curling into an S;")
    return s



def sepia_background(p):
    # The night sky as a sepia ink wash: deep brown, faint swirls of ink, cream stars.
    s = camera_detailed(p)
    s = s.replace('''      <stop offset="0" stop-color="#0a0f1c"/>
      <stop offset="1" stop-color="#18233a"/>''', '''      <stop offset="0" stop-color="#2b1a0e"/>
      <stop offset="0.55" stop-color="#4a2e17"/>
      <stop offset="1" stop-color="#6b4422"/>''')
    swirls = '''  <!-- Swirls of sepia ink in the water. -->
  <g fill="none" stroke-linecap="round">
    <path d="M18 70 C40 40 80 50 70 80 C62 104 30 96 40 74" stroke="#9a6a3a" stroke-opacity="0.25" stroke-width="7"/>
    <path d="M246 150 C220 130 196 150 212 170 C226 188 250 170 236 156" stroke="#9a6a3a" stroke-opacity="0.22" stroke-width="7"/>
    <path d="M8 180 C30 168 44 188 30 200" stroke="#b07a45" stroke-opacity="0.18" stroke-width="5"/>
    <path d="M150 12 C176 20 190 6 206 14" stroke="#b07a45" stroke-opacity="0.2" stroke-width="4"/>
  </g>
'''
    s = s.replace('  <g fill="#e8f1ff">', swirls + '  <g fill="#f6e6c8">')
    s = s.replace('<stop offset="0" stop-color="#7fd6ff" stop-opacity="0.28"/>', '<stop offset="0" stop-color="#ffd9a0" stop-opacity="0.3"/>')
    s = s.replace('<stop offset="1" stop-color="#7fd6ff" stop-opacity="0"/>', '<stop offset="1" stop-color="#ffd9a0" stop-opacity="0"/>')
    s = s.replace("under the night sky,", "in sepia-ink water (Sepia is its genus; the pigment came from its ink),")
    return s


def sepia_cloud(p):
    # The night sky kept; a cloud of sepia ink billowing from under the head out to the sides.
    s = camera_detailed(p)
    s = s.replace("  </defs>", '''    <radialGradient id="ink" cx="0.5" cy="0.5" r="0.5">
      <stop offset="0" stop-color="#7a4a1e" stop-opacity="0.85"/>
      <stop offset="0.55" stop-color="#704214" stop-opacity="0.45"/>
      <stop offset="1" stop-color="#704214" stop-opacity="0"/>
    </radialGradient>
  </defs>''')
    puffs = [(128, 150, 40), (96, 160, 34), (160, 160, 34), (66, 150, 30), (190, 150, 30), (40, 132, 26), (216, 132, 26),
             (24, 108, 20), (232, 108, 20), (30, 82, 15), (226, 82, 15)]
    cloud = "  <!-- A cloud of sepia ink (Sepia is its genus; the pigment came from its ink). -->\n  <g>\n" + "\n".join(
        f'    <circle cx="{x}" cy="{y}" r="{r}" fill="url(#ink)"/>' for x, y, r in puffs) + "\n  </g>\n"
    s = s.replace("  <!-- The fin around the mantle, rippling. -->", cloud + "\n  <!-- The fin around the mantle, rippling. -->")
    s = s.replace("under the night sky,", "under the night sky in a cloud of its sepia ink,")
    return s



SEPIA_SKY = '''    <linearGradient id="sky" x1="0" y1="0" x2="0.4" y2="1">
      <stop offset="0" stop-color="#2b1a0e"/>
      <stop offset="0.55" stop-color="#4a2e17"/>
      <stop offset="1" stop-color="#6b4422"/>
    </linearGradient>'''


def sepia_header(p, comment):
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
  <!-- Cuttlefish: {comment}
       No clip paths or masks: Qt SVG (Plasma's icons) does not draw them. -->
  <defs>
{SEPIA_SKY}
    <linearGradient id="mantle" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{m0}"/>
      <stop offset="0.6" stop-color="{m1}"/>
      <stop offset="1" stop-color="{m2}"/>
    </linearGradient>
    <linearGradient id="armv" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{arm0}"/>
      <stop offset="1" stop-color="{arm1}"/>
    </linearGradient>
    <linearGradient id="shadev" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#000" stop-opacity="0.35"/>
      <stop offset="0.55" stop-color="#000" stop-opacity="0"/>
    </linearGradient>
    <radialGradient id="glow" cx="0.5" cy="0.5" r="0.5">
      <stop offset="0" stop-color="#ffd9a0" stop-opacity="0.3"/>
      <stop offset="1" stop-color="#ffd9a0" stop-opacity="0"/>
    </radialGradient>
  </defs>

  <rect width="256" height="256" rx="56" fill="url(#sky)"/>
'''


def tentacle(root_x, root_y, c1, c2, end, fill, width, club_length, club_width, angle):
    # A thin tentacle out from the arms, ending in a club with suckers.
    return f'''  <path d="M{root_x} {root_y} C{c1[0]} {c1[1]} {c2[0]} {c2[1]} {end[0]} {end[1]}" fill="none" stroke="{fill}"
        stroke-width="{width}" stroke-linecap="round"/>
  <g transform="translate({end[0]} {end[1]}) rotate({angle})">
    <ellipse cx="0" cy="0" rx="{club_length / 2}" ry="{club_width / 2}" fill="{fill}"/>
    <circle cx="{-club_length * 0.2:.1f}" cy="{club_width * 0.12:.1f}" r="{club_width * 0.13:.1f}" fill="#8395b5"/>
    <circle cx="0" cy="{club_width * 0.16:.1f}" r="{club_width * 0.13:.1f}" fill="#8395b5"/>
    <circle cx="{club_length * 0.2:.1f}" cy="{club_width * 0.12:.1f}" r="{club_width * 0.13:.1f}" fill="#8395b5"/>
  </g>
'''


def simple_sepia(p, cells=(8.0, 6.4, 44, 60, 1.5)):
    # The icon: a cuttlefish from the front in sepia-ink water (Sepia is its genus, and the pigment came from its ink);
    # eight arms in a fan, two tentacles curling out with club tips, the top of its mantle a Bayer mosaic.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = sepia_header(p, "a cuttlefish seen from the front in sepia-ink water (Sepia is its genus;\n       the pigment came from its ink): eight arms, two tentacles, the top of its mantle a Bayer mosaic.")
    s += '''  <g fill="none" stroke-linecap="round">
    <path d="M18 72 C40 42 80 52 70 82 C62 106 30 98 40 76" stroke="#9a6a3a" stroke-opacity="0.25" stroke-width="7"/>
    <path d="M246 150 C220 130 196 150 212 170 C226 188 250 170 236 156" stroke="#9a6a3a" stroke-opacity="0.22" stroke-width="7"/>
  </g>
  <g fill="#f6e6c8">
    <circle cx="32" cy="30" r="1.8"/>
    <circle cx="24" cy="132" r="1.4"/>
    <circle cx="232" cy="112" r="1.3"/>
    <circle cx="128" cy="14" r="1.2"/>
  </g>
  <circle cx="216" cy="38" r="22" fill="url(#glow)"/>
  <path d="M216 22 L218.2 35.8 L232 38 L218.2 40.2 L216 54 L213.8 40.2 L200 38 L213.8 35.8 Z" fill="#fff7d6"/>
'''
    s += f'''
  <!-- The fin around the mantle, rippling. -->
  <ellipse cx="128" cy="92" rx="90" ry="60" fill="{fin}" fill-opacity="0.18"/>
  <ellipse cx="128" cy="92" rx="88" ry="58" fill="none" stroke="{fin}" stroke-width="6" stroke-linecap="round"
           stroke-dasharray="0.1 8.5" stroke-opacity="0.8"/>

  <!-- The two tentacles, longer, curling out. -->
'''
    s += tentacle(118, 168, (100, 210), (52, 196), (40, 222), arm0, 5, 22, 11, -60)
    s += tentacle(138, 168, (156, 210), (204, 196), (216, 222), arm0, 5, 22, 11, 60)
    s += '\n  <!-- Eight arms, fanned out. -->\n'
    for rx_, tx, ty, bend in [(94, 62, 206, -8), (103, 78, 222, -6), (112, 98, 234, -3), (121, 118, 240, -1),
                              (135, 138, 240, 1), (144, 158, 234, 3), (153, 178, 222, 6), (162, 194, 206, 8)]:
        s += tapered(rx_, 164, 6, tx, ty, bend, "url(#armv)")
    s += f'''
  <!-- Mantle, its top turning into a Bayer mosaic. -->
  <ellipse cx="128" cy="92" rx="80" ry="52" fill="url(#mantle)"/>
  <ellipse cx="128" cy="92" rx="80" ry="52" fill="url(#shadev)"/>
'''
    s += mosaic_vertical(128, 92, 80, 52, *cells)
    s += f'''  <ellipse cx="128" cy="62" rx="40" ry="10" fill="#fff" fill-opacity="0.14"/>

  <!-- Head, with an eye on each side. -->
  <ellipse cx="128" cy="142" rx="62" ry="34" fill="{head}"/>
  <path d="M104 164 Q128 174 152 164" fill="none" stroke="{bands}" stroke-opacity="0.5" stroke-width="3" stroke-linecap="round"/>
'''
    s += eye(96, 138, 17, white, iris, 4.0)
    s += eye(160, 138, 17, white, iris, 4.0)
    s += '''  <circle cx="101" cy="132" r="2.4" fill="#fff"/>
  <circle cx="165" cy="132" r="2.4" fill="#fff"/>
</svg>
'''
    return s


def simple_sepia_small(p):
    # The title bar size: the same, bolder; four arms and the two tentacles.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    s = sepia_header(p, "the title bar size (16-32 px): the icon simplified.")
    s += '''  <path d="M220 16 L224 36 L244 40 L224 44 L220 64 L216 44 L196 40 L216 36 Z" fill="#fff7d6"/>
'''
    s += f'  <ellipse cx="128" cy="92" rx="106" ry="72" fill="{fin}" fill-opacity="0.4"/>\n'
    # Short tentacles and four short, thick arms.
    s += f'  <path d="M112 166 C100 200 62 192 46 218" fill="none" stroke="{arm0}" stroke-width="12" stroke-linecap="round"/>\n'
    s += f'  <path d="M144 166 C156 200 194 192 210 218" fill="none" stroke="{arm0}" stroke-width="12" stroke-linecap="round"/>\n'
    for rx_, tx, ty, bend in [(96, 76, 220, -6), (118, 112, 232, -2), (138, 144, 232, 2), (160, 180, 220, 6)]:
        s += tapered(rx_, 166, 15, tx, ty, bend, "url(#armv)")
    s += '  <ellipse cx="128" cy="92" rx="96" ry="64" fill="url(#mantle)"/>\n  <g>\n'
    for row in range(2):
        for col in range(4):
            colour = (BAYER[0], BAYER[1]) if row == 0 else (BAYER[1], BAYER[2])
            s += f'    <rect x="{80 + col * 25}" y="{38 + row * 27}" width="21" height="23" rx="4" fill="{colour[col % 2]}"/>\n'
    s += f'  </g>\n  <ellipse cx="128" cy="146" rx="80" ry="42" fill="{head}"/>\n'
    s += eye(90, 142, 28, white, iris, 7.5)
    s += eye(166, 142, 28, white, iris, 7.5)
    s += "</svg>\n"
    return s



def mosaic_along(cx, cy, rx, ry, pitch, size, front, ramp, radius):
    # Cells inside the ellipse, strongest at the tail (large y), fading out towards the front over ramp.
    cells = []
    for j in range(-14, 15):
        for i in range(-10, 11):
            x = cx - size / 2 + i * pitch
            y = cy - size / 2 + j * pitch
            if not all(((x + dx - cx) / rx) ** 2 + ((y + dy - cy) / ry) ** 2 <= 1 for dx in (0, size) for dy in (0, size)):
                continue
            t = min(1.0, max(0.0, (y + size / 2 - front) / ramp))
            a = t * t * (3 - 2 * t)
            if a < 0.03:
                continue
            colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
            cells.append(f'      <rect x="{x:.1f}" y="{y:.1f}" width="{size}" height="{size}" rx="{radius}" '
                         f'fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
    return "    <g>\n" + "\n".join(cells) + "\n    </g>\n"


def top_eye(x, y, r, white, iris, rim, flip):
    # An eye seen from above, bulging out at the side of the head: the W pupil seen side-on as a dark bar.
    d = -1 if flip else 1
    return f'''    <ellipse cx="{x}" cy="{y}" rx="{r * 0.85:.1f}" ry="{r}" fill="{rim}"/>
    <ellipse cx="{x}" cy="{y}" rx="{r * 0.72:.1f}" ry="{r * 0.88:.1f}" fill="{white}"/>
    <ellipse cx="{x + d * r * 0.12:.1f}" cy="{y}" rx="{r * 0.5:.1f}" ry="{r * 0.66:.1f}" fill="{iris}"/>
    <path d="M{x + d * r * 0.12:.1f} {y - r * 0.42:.1f} q{d * r * 0.28:.1f} {r * 0.21:.1f} 0 {r * 0.42:.1f} q{d * r * 0.28:.1f} {r * 0.21:.1f} 0 {r * 0.42:.1f}"
          fill="none" stroke="#121212" stroke-width="{r * 0.22:.1f}" stroke-linecap="round" stroke-linejoin="round"/>
'''


def fanned_arms(count, spread, base_half, length, outer_length, root_rx, root_ry, head_y, curl):
    # Arms spreading forward from the front of the head in a fan: the middle ones longest, each tapering to a point
    # and curling a little outwards. Angles are from straight ahead.
    import math
    out = []
    for k in range(count):
        f = k / (count - 1) * 2 - 1
        a = math.radians(f * spread)
        reach = length + (outer_length - length) * abs(f)
        rx_ = 128 + root_rx * math.sin(a)
        ry_ = head_y - root_ry * math.cos(a)
        dx, dy = math.sin(a), -math.cos(a)
        px, py = -dy, dx
        # Curling outwards: the tip bends away from the middle.
        bend = curl * f
        tx = rx_ + dx * reach + px * bend
        ty = ry_ + dy * reach + py * bend
        mx = rx_ + dx * reach * 0.55
        my = ry_ + dy * reach * 0.55
        # The middle of the arm bends with it, so it curves rather than spikes; the tip is rounded.
        mx += px * bend * 0.35
        my += py * bend * 0.35
        w = base_half
        tip = w * 0.32
        out.append(f'    <path d="M{rx_ - px * w:.1f} {ry_ - py * w:.1f} Q{mx - px * w * 0.8:.1f} {my - py * w * 0.8:.1f} {tx - px * tip:.1f} {ty - py * tip:.1f} '
                   f'A{tip:.1f} {tip:.1f} 0 0 1 {tx + px * tip:.1f} {ty + py * tip:.1f} '
                   f'Q{mx + px * w * 0.8:.1f} {my + py * w * 0.8:.1f} {rx_ + px * w:.1f} {ry_ + py * w:.1f} Z" fill="url(#armv)"/>')
    return "\n".join(out) + "\n"


def top_view(p, small=False):
    # A cuttlefish seen from above, swimming up to the right in sepia-ink water: oval mantle with the fin along its
    # sides and a Bayer mosaic on its back, the head with its eyes at the sides, the eight arms fanned out (the two
    # tentacles are in their pockets, as they usually are).
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    rim = "#3d4a66"
    s = sepia_header(p, "a cuttlefish seen from above, swimming in sepia-ink water (Sepia is its genus;\n       the pigment came from its ink); its back is a Bayer mosaic." if not small
                     else "the title bar size (16-32 px): the icon simplified.")
    if not small:
        s += '''  <g fill="none" stroke-linecap="round">
    <path d="M226 150 C204 132 182 150 196 170 C210 190 236 172 222 158" stroke="#9a6a3a" stroke-opacity="0.22" stroke-width="7"/>
    <path d="M30 196 C48 178 74 194 62 214" stroke="#9a6a3a" stroke-opacity="0.2" stroke-width="6"/>
  </g>
  <g fill="#f6e6c8">
    <circle cx="96" cy="22" r="1.4"/>
    <circle cx="232" cy="96" r="1.3"/>
    <circle cx="22" cy="120" r="1.4"/>
    <circle cx="150" cy="236" r="1.2"/>
  </g>
  <circle cx="44" cy="44" r="22" fill="url(#glow)"/>
  <path d="M44 28 L46.2 41.8 L60 44 L46.2 46.2 L44 60 L41.8 46.2 L28 44 L41.8 41.8 Z" fill="#fff7d6"/>
'''
    else:
        s += '  <path d="M38 14 L42 34 L62 38 L42 42 L38 62 L34 42 L14 38 L34 34 Z" fill="#fff7d6"/>\n'
    # Drawn pointing up around (128, 128), then turned to swim up to the right.
    s += '  <g transform="rotate(38 128 128) translate(128 134) scale(1.1) translate(-128 -128)">\n'
    if not small:
        s += f'''    <!-- The fin along both sides of the mantle, rippling. -->
    <ellipse cx="128" cy="150" rx="58" ry="84" fill="{fin}" fill-opacity="0.2"/>
    <ellipse cx="128" cy="150" rx="56" ry="82" fill="none" stroke="{fin}" stroke-width="6" stroke-linecap="round"
             stroke-dasharray="0.1 8.5" stroke-opacity="0.8"/>
    <!-- The arms, fanned out in front of the head. -->
'''
        s += fanned_arms(8, 66, 7.5, 50, 38, 22, 14, 82, 22)
        s += f'''    <!-- Mantle, its back a Bayer mosaic towards the tail. -->
    <ellipse cx="128" cy="150" rx="46" ry="72" fill="url(#mantle)"/>
'''
        s += mosaic_along(128, 150, 46, 72, 8.0, 6.4, 96, 60, 1.5)
        s += f'''    <ellipse cx="116" cy="140" rx="12" ry="48" fill="#fff" fill-opacity="0.12"/>
    <!-- Head, darker than the mantle, with the eyes bulging at its sides. -->
    <ellipse cx="128" cy="86" rx="36" ry="26" fill="{m2}"/>
    <ellipse cx="128" cy="84" rx="33" ry="23" fill="{head}"/>
'''
        s += top_eye(96, 86, 15, white, iris, rim, True)
        s += top_eye(160, 86, 15, white, iris, rim, False)
    else:
        s += f'    <ellipse cx="128" cy="150" rx="70" ry="96" fill="{fin}" fill-opacity="0.45"/>\n'
        s += fanned_arms(4, 56, 14, 64, 54, 22, 18, 84, 22)
        s += '    <ellipse cx="128" cy="150" rx="58" ry="84" fill="url(#mantle)"/>\n    <g>\n'
        for row in range(4):
            for col in range(2):
                colour = (BAYER[0], BAYER[1]) if row % 2 == 0 else (BAYER[1], BAYER[2])
                s += f'      <rect x="{103 + col * 26}" y="{122 + row * 26}" width="22" height="22" rx="4" fill="{colour[col]}"/>\n'
        s += f'    </g>\n    <ellipse cx="128" cy="86" rx="44" ry="33" fill="{m2}"/>\n    <ellipse cx="128" cy="84" rx="40" ry="30" fill="{head}"/>\n'
        s += top_eye(92, 84, 22, white, iris, rim, True)
        s += top_eye(164, 84, 22, white, iris, rim, False)
    s += "  </g>\n</svg>\n"
    return s



def bezier_outline(start, curves, steps=24):
    # Points along a closed path of cubic curves, for testing which mosaic cells lie inside it.
    points = [start]
    x0, y0 = start
    for c1, c2, end in curves:
        for k in range(1, steps + 1):
            t = k / steps
            u = 1 - t
            points.append((u ** 3 * x0 + 3 * u * u * t * c1[0] + 3 * u * t * t * c2[0] + t ** 3 * end[0],
                           u ** 3 * y0 + 3 * u * u * t * c1[1] + 3 * u * t * t * c2[1] + t ** 3 * end[1]))
        x0, y0 = end
    return points


def inside(points, x, y):
    hit = False
    for (x1, y1), (x2, y2) in zip(points, points[1:] + points[:1]):
        if (y1 > y) != (y2 > y) and x < x1 + (y - y1) * (x2 - x1) / (y2 - y1):
            hit = not hit
    return hit


def path_of(start, curves):
    return f"M{start[0]} {start[1]} " + " ".join(f"C{a[0]} {a[1]} {b[0]} {b[1]} {c[0]} {c[1]}" for a, b, c in curves) + " Z"


def side_fins(start, curves, top, bottom, offset, fin, small):
    # The fins along the two sides of the mantle only (not round the front, which looks like a hat brim): the outline
    # between top and bottom, moved outwards, as a soft band with a rippling edge.
    import math
    points = bezier_outline(start, curves, 60)
    out = []
    for side in (1, -1):
        run = [(x, y) for x, y in points if top <= y <= bottom and (x - 128) * side > 0]
        run.sort(key=lambda q: q[1])
        moved = []
        for k, (x, y) in enumerate(run):
            a = run[max(0, k - 1)]
            b = run[min(len(run) - 1, k + 1)]
            tx, ty = b[0] - a[0], b[1] - a[1]
            n = math.hypot(tx, ty) or 1
            nx, ny = ty / n * side, -tx / n * side
            if nx * side < 0:
                nx, ny = -nx, -ny
            # Thinner towards both ends.
            f = math.sin(math.pi * (y - top) / (bottom - top)) ** 0.6
            moved.append((x + nx * offset * f, y + ny * offset * f))
        d = "M" + " L".join(f"{x:.1f} {y:.1f}" for x, y in moved)
        width = offset * (2.4 if small else 1.8)
        out.append(f'  <path d="{d}" fill="none" stroke="{fin}" stroke-opacity="{0.45 if small else 0.22}" stroke-width="{width:.1f}" stroke-linecap="round" stroke-linejoin="round"/>')
        if not small:
            out.append(f'  <path d="{d}" fill="none" stroke="{fin}" stroke-width="5.5" stroke-linecap="round" stroke-dasharray="0.1 8.5" stroke-opacity="0.8"/>')
    return "\n".join(out) + "\n"


def tilted_front(p, small=False):
    # From the front and a little above, pitched towards the viewer: the mantle runs back and up behind the head as an
    # egg narrowing to its far end, its back a Bayer mosaic; the head in front with both eyes; short, thick arms and
    # two short tentacles. In sepia-ink water (Sepia is its genus; the pigment came from its ink).
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    back = f'''    <linearGradient id="mantleback" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{m2}"/>
      <stop offset="0.55" stop-color="{m1}"/>
      <stop offset="1" stop-color="{m0}"/>
    </linearGradient>
  </defs>'''
    s = sepia_header(p, "a cuttlefish from the front and a little above, in sepia-ink water (Sepia is its\n       genus; the pigment came from its ink): its back a Bayer mosaic, short thick arms." if not small
                     else "the title bar size (16-32 px): the icon simplified.")
    s = s.replace("  </defs>", back, 1)
    # Narrow at the far end (top), widest just behind the head.
    start = (128, 24)
    curves = [((152, 24), (194, 72), (196, 118)), ((198, 148), (176, 162), (128, 162)), ((80, 162), (58, 148), (60, 118)),
              ((62, 72), (104, 24), (128, 24))]
    if small:
        start = (128, 10)
        curves = [((160, 10), (214, 72), (216, 122)), ((218, 156), (184, 170), (128, 170)), ((72, 170), (38, 156), (40, 122)),
                  ((42, 72), (96, 10), (128, 10))]
    mantle = path_of(start, curves)
    if not small:
        s += '''  <g fill="none" stroke-linecap="round">
    <path d="M18 72 C40 42 80 52 70 82 C62 106 30 98 40 76" stroke="#9a6a3a" stroke-opacity="0.25" stroke-width="7"/>
    <path d="M246 150 C220 130 196 150 212 170 C226 188 250 170 236 156" stroke="#9a6a3a" stroke-opacity="0.22" stroke-width="7"/>
  </g>
  <g fill="#f6e6c8">
    <circle cx="30" cy="30" r="1.8"/>
    <circle cx="22" cy="132" r="1.4"/>
    <circle cx="234" cy="110" r="1.3"/>
    <circle cx="70" cy="16" r="1.2"/>
  </g>
  <circle cx="218" cy="36" r="22" fill="url(#glow)"/>
  <path d="M218 20 L220.2 33.8 L234 36 L220.2 38.2 L218 52 L215.8 38.2 L202 36 L215.8 33.8 Z" fill="#fff7d6"/>
'''
        s += f'''
  <!-- The fins along the sides of the mantle, rippling. -->
{side_fins(start, curves, 34, 140, 11, fin, False)}
  <!-- Two short tentacles, curling out. -->
'''
        s += tentacle(116, 184, (104, 212), (72, 204), (60, 222), arm0, 6, 20, 11, -55)
        s += tentacle(140, 184, (152, 212), (184, 204), (196, 222), arm0, 6, 20, 11, 55)
        s += '\n  <!-- Eight short, thick arms. -->\n'
        for rx_, tx, ty, bend in [(92, 78, 208, -5), (102, 90, 218, -4), (112, 106, 226, -2), (122, 122, 230, -1),
                                  (134, 134, 230, 1), (144, 150, 226, 2), (154, 166, 218, 4), (164, 178, 208, 5)]:
            s += tapered(rx_, 178, 9, tx, ty, bend, "url(#armv)")
        s += f'''
  <!-- Mantle, running back behind the head; its back a Bayer mosaic. -->
  <path d="{mantle}" fill="url(#mantleback)"/>
'''
        # Cells smaller towards the far end, as they recede; strongest in the middle of the back.
        outline = bezier_outline(start, curves)
        cells = []
        y = 34.0
        j = 0
        while y < 150:
            size = 3.6 + (y - 34) * 0.035
            pitch = size * 1.25
            for i in range(-20, 21):
                x = 128 - size / 2 + i * pitch
                if not all(inside(outline, x + dx, y + dy) for dx in (-1.5, size + 1.5) for dy in (-1.5, size + 1.5)):
                    continue
                t = min(1.0, max(0.0, 1 - (y + size / 2 - 70) / 70))
                a = t * t * (3 - 2 * t) * min(1.0, (y - 30) / 20)
                if a < 0.03:
                    continue
                colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
                cells.append(f'    <rect x="{x:.1f}" y="{y:.1f}" width="{size:.1f}" height="{size:.1f}" rx="{size * 0.22:.1f}" fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
            y += pitch
            j += 1
        s += "  <g>\n" + "\n".join(cells) + "\n  </g>\n"
        s += f'''  <ellipse cx="128" cy="52" rx="30" ry="9" fill="#fff" fill-opacity="0.14"/>

  <!-- Head in front, with both eyes; a little shade on the mantle just behind it, in the middle. -->
  <ellipse cx="128" cy="134" rx="42" ry="16" fill="#2b1a0e" fill-opacity="0.18"/>
  <ellipse cx="128" cy="158" rx="62" ry="34" fill="{head}"/>
  <path d="M106 180 Q128 188 150 180" fill="none" stroke="{bands}" stroke-opacity="0.5" stroke-width="3" stroke-linecap="round"/>
'''
        s += eye(96, 152, 17, white, iris, 4.0)
        s += eye(160, 152, 17, white, iris, 4.0)
        s += '''  <circle cx="101" cy="146" r="2.4" fill="#fff"/>
  <circle cx="165" cy="146" r="2.4" fill="#fff"/>
'''
    else:
        s += '  <path d="M220 16 L224 36 L244 40 L224 44 L220 64 L216 44 L196 40 L216 36 Z" fill="#fff7d6"/>\n'
        s += side_fins(start, curves, 22, 150, 13, fin, True)
        for rx_, tx, ty, bend in [(94, 72, 236, -6), (116, 108, 248, -2), (140, 148, 248, 2), (162, 184, 236, 6)]:
            s += tapered(rx_, 180, 15, tx, ty, bend, "url(#armv)")
        s += f'  <path d="{mantle}" fill="url(#mantleback)"/>\n  <g>\n'
        for row in range(2):
            for col in range(4):
                colour = (BAYER[0], BAYER[1]) if row == 0 else (BAYER[1], BAYER[2])
                s += f'    <rect x="{80 + col * 25}" y="{40 + row * 27}" width="21" height="23" rx="4" fill="{colour[col % 2]}"/>\n'
        s += f'  </g>\n  <ellipse cx="128" cy="134" rx="54" ry="20" fill="#2b1a0e" fill-opacity="0.22"/>\n  <ellipse cx="128" cy="160" rx="82" ry="44" fill="{head}"/>\n'
        s += eye(90, 154, 28, white, iris, 7.5)
        s += eye(166, 154, 28, white, iris, 7.5)
    s += "</svg>\n"
    return s



def front_short(p, medium=False):
    # The untilted front view with short, thick arms and short tentacles (cuttlefish arms are stubby). Medium (48 and
    # 64 px): larger mosaic cells, which would blur into grey at the full drawing's size.
    s = simple_sepia(p, (15.0, 12.5, 96, 24, 2.5) if medium else (8.0, 6.4, 44, 60, 1.5))
    a = s.index("  <!-- The two tentacles, longer, curling out. -->")
    b = s.index("  <!-- Mantle, its top turning into a Bayer mosaic. -->")
    arm0 = p[6]
    limbs = "  <!-- Two short tentacles, curling out. -->\n"
    limbs += tentacle(116, 172, (104, 202), (72, 196), (62, 214), arm0, 6, 20, 11, -55)
    limbs += tentacle(140, 172, (152, 202), (184, 196), (194, 214), arm0, 6, 20, 11, 55)
    limbs += "\n  <!-- Eight short, thick arms. -->\n"
    for rx_, tx, ty, bend in [(92, 78, 200, -5), (102, 90, 210, -4), (112, 106, 218, -2), (122, 122, 222, -1),
                              (134, 134, 222, 1), (144, 150, 218, 2), (154, 166, 210, 4), (164, 178, 200, 5)]:
        limbs += tapered(rx_, 170, 9, tx, ty, bend, "url(#armv)")
    return s[:a] + limbs + "\n" + s[b:]


def steep_tilt(p):
    # Looking down on it from halfway between the front and the top: the head low and near with the eyes bulging at
    # its sides, the mantle running up and away as a long body narrowing to its far end, fins along its sides, its
    # back a Bayer mosaic receding; short thick arms and short tentacles in front.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    back = f'''    <linearGradient id="mantleback" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{m2}"/>
      <stop offset="0.6" stop-color="{m1}"/>
      <stop offset="1" stop-color="{m0}"/>
    </linearGradient>
  </defs>'''
    s = sepia_header(p, "a cuttlefish seen from above and in front, in sepia-ink water (Sepia is its\n       genus; the pigment came from its ink): its back a Bayer mosaic, short thick arms.")
    s = s.replace("  </defs>", back, 1)
    start = (128, 20)
    curves = [((146, 20), (182, 70), (184, 118)), ((186, 154), (164, 172), (128, 172)), ((92, 172), (70, 154), (72, 118)),
              ((74, 70), (110, 20), (128, 20))]
    mantle = path_of(start, curves)
    s += '''  <g fill="none" stroke-linecap="round">
    <path d="M18 72 C40 42 80 52 70 82 C62 106 30 98 40 76" stroke="#9a6a3a" stroke-opacity="0.25" stroke-width="7"/>
    <path d="M246 150 C220 130 196 150 212 170 C226 188 250 170 236 156" stroke="#9a6a3a" stroke-opacity="0.22" stroke-width="7"/>
  </g>
  <g fill="#f6e6c8">
    <circle cx="30" cy="30" r="1.8"/>
    <circle cx="22" cy="132" r="1.4"/>
    <circle cx="234" cy="110" r="1.3"/>
    <circle cx="70" cy="16" r="1.2"/>
  </g>
  <circle cx="218" cy="36" r="22" fill="url(#glow)"/>
  <path d="M218 20 L220.2 33.8 L234 36 L220.2 38.2 L218 52 L215.8 38.2 L202 36 L215.8 33.8 Z" fill="#fff7d6"/>
'''
    s += "\n  <!-- The fins along the sides of the mantle, rippling. -->\n" + side_fins(start, curves, 30, 156, 11, fin, False)
    s += "\n  <!-- Two short tentacles, curling out. -->\n"
    s += tentacle(116, 196, (102, 222), (72, 216), (62, 232), arm0, 6, 20, 11, -55)
    s += tentacle(140, 196, (154, 222), (184, 216), (194, 232), arm0, 6, 20, 11, 55)
    s += "\n  <!-- Eight short, thick arms. -->\n"
    for rx_, tx, ty, bend in [(96, 82, 220, -5), (105, 94, 230, -4), (114, 108, 238, -2), (123, 123, 242, -1),
                              (133, 133, 242, 1), (142, 148, 238, 2), (151, 162, 230, 4), (160, 174, 220, 5)]:
        s += tapered(rx_, 190, 8.5, tx, ty, bend, "url(#armv)")
    s += f"\n  <!-- Mantle, running up and away; its back a Bayer mosaic. -->\n  <path d=\"{mantle}\" fill=\"url(#mantleback)\"/>\n"
    outline = bezier_outline(start, curves)
    cells = []
    y = 28.0
    j = 0
    while y < 160:
        size = 3.2 + (y - 28) * 0.032
        pitch = size * 1.25
        for i in range(-20, 21):
            x = 128 - size / 2 + i * pitch
            if not all(inside(outline, x + dx, y + dy) for dx in (-1.5, size + 1.5) for dy in (-1.5, size + 1.5)):
                continue
            t = min(1.0, max(0.0, 1 - (y + size / 2 - 92) / 60))
            a = t * t * (3 - 2 * t) * min(1.0, (y - 24) / 20)
            if a < 0.03:
                continue
            colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
            cells.append(f'    <rect x="{x:.1f}" y="{y:.1f}" width="{size:.1f}" height="{size:.1f}" rx="{size * 0.22:.1f}" fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
        y += pitch
        j += 1
    s += "  <g>\n" + "\n".join(cells) + "\n  </g>\n"
    s += f'''  <ellipse cx="122" cy="70" rx="12" ry="34" fill="#fff" fill-opacity="0.12"/>

  <!-- Head, low and near, with the eyes bulging out at its sides. -->
  <ellipse cx="128" cy="160" rx="38" ry="14" fill="#2b1a0e" fill-opacity="0.18"/>
  <ellipse cx="128" cy="176" rx="50" ry="26" fill="{head}"/>
'''
    s += eye(80, 168, 18, white, iris, 4.2)
    s += eye(176, 168, 18, white, iris, 4.2)
    s += '''  <circle cx="85" cy="161.5" r="2.5" fill="#fff"/>
  <circle cx="181" cy="161.5" r="2.5" fill="#fff"/>
</svg>
'''
    return s

def ellipse_ring(cx, cy, rx, ry, count, r, fill, opacity, skip=None):
    # Beads round an ellipse, as separate circles (dashes with round caps render unevenly at small sizes).
    import math
    out = []
    for k in range(count):
        t = 2 * math.pi * k / count
        x = cx + rx * math.cos(t)
        y = cy + ry * math.sin(t)
        if skip and skip(x, y):
            continue
        out.append(f'    <circle cx="{x:.2f}" cy="{y:.2f}" r="{r:.2f}"/>')
    return f'  <g fill="{fill}" fill-opacity="{opacity}">\n' + "\n".join(out) + "\n  </g>\n"


def pixel_mosaic(cx, cy, rx, ry, px, cell, gap, start, ramp):
    # A Bayer mosaic laid on the pixel grid of a px-sized rendering: cells of `cell` pixels with `gap` pixels between,
    # so every cell edge falls on a pixel edge and stays sharp.
    unit = 256 / px
    pitch = (cell + gap) * unit
    size = cell * unit
    cells = []
    x0 = round((cx - rx) / unit) * unit
    y0 = round((cy - ry) / unit) * unit
    j = 0
    y = y0
    while y < cy + ry:
        i = 0
        x = x0
        while x < cx + rx:
            if all(((x + dx - cx) / rx) ** 2 + ((y + dy - cy) / ry) ** 2 <= 1 for dx in (0, size) for dy in (0, size)):
                t = min(1.0, max(0.0, (x + size / 2 - start) / ramp))
                a = t * t * (3 - 2 * t)
                if a >= 0.03:
                    colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
                    cells.append(f'    <rect x="{x:.3f}" y="{y:.3f}" width="{size:.3f}" height="{size:.3f}" '
                                 f'fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
            i += 1
            x += pitch
        j += 1
        y += pitch
    return "  <g>\n" + "\n".join(cells) + "\n  </g>\n"


def rich_eye(ex, ey, er, ir, w, lid, level):
    # The eye at (ex, ey): white of radius er, iris ir, W pupil of stroke width w. level 2: eyelid fold, iris shaded
    # gold to amber with radial stripes and a dark ring, two highlights; level 1: lid and one highlight; level 0: plain.
    import math
    s = ""
    if level >= 1:
        s += (f'  <path d="M{ex - er * 1.02:.2f} {ey - er * 0.15:.2f} A{er * 1.12:.2f} {er * 1.12:.2f} 0 0 1 '
              f'{ex + er * 1.02:.2f} {ey - er * 0.15:.2f}" fill="none" stroke="{lid}" stroke-opacity="{0.6 if level == 2 else 0.45}" '
              f'stroke-width="{er * (0.26 if level == 2 else 0.22):.2f}" stroke-linecap="round"/>\n')
    if level == 2:
        s += f'''  <defs>
    <radialGradient id="iris" cx="0.5" cy="0.45" r="0.55">
      <stop offset="0" stop-color="#ffe49a"/>
      <stop offset="0.6" stop-color="#f5b942"/>
      <stop offset="1" stop-color="#b8700f"/>
    </radialGradient>
  </defs>
  <circle cx="{ex}" cy="{ey}" r="{er}" fill="#fffaf0" stroke="{lid}" stroke-opacity="0.5" stroke-width="{er * 0.07:.2f}"/>
  <circle cx="{ex}" cy="{ey}" r="{ir:.2f}" fill="url(#iris)"/>
'''
        stripes = []
        for n in range(16):
            t = 2 * math.pi * (n + 0.5) / 16
            stripes.append(f"M{ex + ir * 0.5 * math.cos(t):.2f} {ey + ir * 0.5 * math.sin(t):.2f} "
                           f"L{ex + ir * 0.9 * math.cos(t):.2f} {ey + ir * 0.9 * math.sin(t):.2f}")
        s += (f'  <path d="{" ".join(stripes)}" stroke="#a5620c" stroke-opacity="0.45" stroke-width="{ir * 0.08:.2f}" '
              f'stroke-linecap="round"/>\n')
        s += (f'  <circle cx="{ex}" cy="{ey}" r="{ir:.2f}" fill="none" stroke="#7a4410" stroke-width="{ir * 0.1:.2f}"/>\n')
    else:
        s += f'''  <circle cx="{ex}" cy="{ey}" r="{er}" fill="#fffaf0"/>
  <circle cx="{ex}" cy="{ey}" r="{ir:.2f}" fill="#f5b942"/>
'''
    k = er / 26 * (0.85 if level == 2 else 1)
    pts = [(-18, -8), (-15, 11), (-7, 13), (-4, 1), (-2, -7), (2, -7), (4, 1), (7, 13), (15, 11), (18, -8)]
    q = [(ex + a * k, ey + b * k) for a, b in pts]
    d = (f"M{q[0][0]:.1f} {q[0][1]:.1f} C{q[1][0]:.1f} {q[1][1]:.1f} {q[2][0]:.1f} {q[2][1]:.1f} {q[3][0]:.1f} {q[3][1]:.1f} "
         f"C{q[4][0]:.1f} {q[4][1]:.1f} {q[5][0]:.1f} {q[5][1]:.1f} {q[6][0]:.1f} {q[6][1]:.1f} "
         f"C{q[7][0]:.1f} {q[7][1]:.1f} {q[8][0]:.1f} {q[8][1]:.1f} {q[9][0]:.1f} {q[9][1]:.1f}")
    s += (f'  <path d="{d}" fill="none" stroke="#121212" stroke-width="{w:.2f}" stroke-linecap="round" '
          f'stroke-linejoin="round"/>\n')
    if level >= 1:
        s += f'  <circle cx="{ex + er * 0.38:.2f}" cy="{ey - er * 0.42:.2f}" r="{er * (0.17 if level == 2 else 0.22):.2f}" fill="#fff"/>\n'
    if level == 2:
        s += f'  <circle cx="{ex - er * 0.36:.2f}" cy="{ey + er * 0.44:.2f}" r="{er * 0.08:.2f}" fill="#fff" fill-opacity="0.85"/>\n'
    return s


# Longer arms and the two tentacles, for the side view: the fish is drawn a little smaller (LONG_FIT: scale and
# offset of the whole drawing) and the arms reach forward and curve down into the room below; the tentacles are
# thinner and longer, ending in clubs with suckers. Kinds: "detailed" (the scalable one, head front at x 50),
# "medium" (48 and 64 px, head front at 45), "small" (16-32 px, head front at 41).
LONG_ARMS = {
    "detailed": ["M60 122 C36 104 8 96 -22 98 C4 106 30 120 54 132 Z",
                 "M58 130 C30 124 2 126 -28 134 C2 138 30 142 56 140 Z",
                 "M58 140 C32 148 6 162 -18 180 C8 168 34 156 60 148 Z",
                 "M62 146 C44 160 22 172 -2 184 C22 178 46 166 68 154 Z"],
    "medium": ["M64 120 C40 102 12 94 -20 96 C6 104 32 120 56 134 Z",
               "M60 130 C32 124 4 126 -26 134 C4 140 32 144 58 146 Z",
               "M60 144 C34 152 8 166 -16 184 C10 172 36 160 62 154 Z",
               "M66 150 C46 164 24 176 0 188 C26 182 50 170 72 158 Z"],
    "small": ["M76 106 C50 84 18 72 -16 72 C6 92 32 114 52 134 Z",
              "M60 122 C32 118 2 122 -28 136 C2 146 32 152 60 156 Z",
              "M62 146 C42 166 20 182 -6 198 C30 194 60 182 88 170 Z"],
}
# Tentacles: a start and curves (two control points and an end each), reaching forward and a little down from
# under the arms; the club follows the last curve's direction. (Longer ones curling up and down were tried, and
# looked worse.)
LONG_TENTACLES = {
    "detailed": [((56, 138), [((26, 148), (-4, 156), (-22, 166))]), ((60, 144), [((36, 164), (10, 180), (-8, 196))])],
    "medium": [((58, 140), [((28, 150), (-2, 158), (-20, 168))]), ((62, 148), [((38, 168), (12, 184), (-6, 200))])],
    "small": [((58, 142), [((26, 156), (-4, 170), (-22, 182))])],
}
LONG_FIT = {"detailed": (0.92, 30, 0), "medium": (0.88, 32, 2), "small": (0.86, 36, 10)}


def long_arms(kind, rim, unit, suckers, skin=None):
    # skin: the band colour, for skin detail on the arms (skin_arms).
    import math
    w = {"detailed": 6.5, "medium": max(7.5, 1.1 * unit), "small": max(12, 1.4 * unit)}[kind]
    club_l, club_w = {"detailed": (30, 13), "medium": (32, 14), "small": (40, 20)}[kind]
    s = "".join(f'  <path d="{a}" fill="url(#arm)"/>\n' for a in LONG_ARMS[kind])
    if skin:
        s += skin_arms(kind, skin, unit)
    for start, curves in LONG_TENTACLES[kind]:
        end = curves[-1][2]
        c2 = curves[-1][1]
        angle = math.degrees(math.atan2(end[1] - c2[1], end[0] - c2[0]))
        d = f"M{start[0]} {start[1]} " + " ".join(f"C{a[0]} {a[1]} {b[0]} {b[1]} {e[0]} {e[1]}" for a, b, e in curves)
        s += (f'  <path d="{d}" fill="none" stroke="url(#arm)" stroke-width="{w:.2f}" stroke-linecap="round" '
              f'stroke-linejoin="round"/>\n')
        s += f'  <g transform="translate({end[0]} {end[1]}) rotate({angle:.1f})">\n'
        s += f'    <ellipse cx="0" cy="0" rx="{club_l / 2}" ry="{club_w / 2}" fill="#c48a52"/>\n'
        if suckers:
            for k in (-0.22, 0, 0.22):
                s += f'    <circle cx="{club_l * k:.1f}" cy="{club_w * 0.12:.1f}" r="{club_w * 0.14:.1f}" fill="#f2dcb8"/>\n'
        s += "  </g>\n"
    return s


# Skin detail for the scalable drawing ("medium": the bands only, for 48 and 64 px): wavy zebra bands across mantle, head and arms,
# suckers along the arms, and pale speckles on head and mantle that thin out where the Bayer mosaic takes over.
# Geometry of each kind: mantle ellipse, head ellipse, eye (x, y, r), the mosaic's fade (start, ramp).
SKIN = {
    "detailed": {"mantle": (150, 134, 78, 42), "head": (78, 134, 28, 26), "eye": (80, 126, 14.5),
                 "fade": (112, 80), "bands": (99, 115, 131, 147, 163), "band_w": 6.5,
                 "head_bands": ((64, 140, 158), (90, 144, 158)), "speckles": (300, 0.7, 1.5), "suckers": True},
    "medium": {"mantle": (152, 138, 89, 54), "head": (80, 138, 35, 34), "eye": (82, 130, 21),
               "fade": (130, 50), "bands": (102, 120, 138, 156), "band_w": 4.6,
               "head_bands": ((60, 148, 168), (94, 154, 168)), "speckles": (70, 2.4, 3.2), "suckers": False},
}


def wavy_line(x0, y0, x1, y1, amp, waves, steps=16):
    # A line from (x0, y0) to (x1, y1) rippling sideways by amp, `waves` times along it.
    import math
    dx, dy = x1 - x0, y1 - y0
    length = math.hypot(dx, dy) or 1
    nx, ny = -dy / length, dx / length
    pts = []
    for k in range(steps + 1):
        t = k / steps
        o = amp * math.sin(t * waves * 2 * math.pi) * min(1.0, t * 4, (1 - t) * 4 + 0.3)
        pts.append((x0 + dx * t + nx * o, y0 + dy * t + ny * o))
    return "M" + " L".join(f"{x:.1f} {y:.1f}" for x, y in pts)


def ellipse_span(e, x):
    # Top and bottom of ellipse e = (cx, cy, rx, ry) at x, or None outside it.
    cx, cy, rx, ry = e
    u = (x - cx) / rx
    if abs(u) >= 1:
        return None
    h = ry * (1 - u * u) ** 0.5
    return cy - h, cy + h


def arm_curves(d):
    # An arm path "M p0 C c1 c2 tip C c3 c4 p1 Z" as its two edges: root to tip, tip to root.
    import re
    v = [float(n) for n in re.findall(r"-?\d+(?:\.\d+)?", d)]
    q = [(v[k], v[k + 1]) for k in range(0, len(v), 2)]
    return (q[0], q[1], q[2], q[3]), (q[3], q[4], q[5], q[6])


def skin_arms(kind, bands, unit=1.0):
    # Bands across each arm and, where there is room, suckers along its lower edge.
    import math
    g = SKIN[kind]
    s = f'  <g fill="none" stroke="{bands}" stroke-opacity="{0.5 if kind == "detailed" else 0.65}" stroke-linecap="round">\n'
    suck = []
    for d in LONG_ARMS[kind]:
        top, bottom = arm_curves(d)
        for t in (0.28, 0.5, 0.7):
            a = cubic(*top, t)
            b = cubic(*bottom, 1 - t)
            width = math.hypot(b[0] - a[0], b[1] - a[1])
            a2 = (a[0] + (b[0] - a[0]) * 0.12, a[1] + (b[1] - a[1]) * 0.12)
            b2 = (a[0] + (b[0] - a[0]) * 0.88, a[1] + (b[1] - a[1]) * 0.88)
            w = max(width * 0.32, 1.4 if kind == "detailed" else 1.1 * unit)
            s += f'    <path d="M{a2[0]:.1f} {a2[1]:.1f} L{b2[0]:.1f} {b2[1]:.1f}" stroke-width="{w:.2f}"/>\n'
        if g["suckers"]:
            for k in range(7):
                u = 0.14 + 0.72 * k / 6          # along the lower edge, from the tip to the root
                b = cubic(*bottom, u)
                a = cubic(*top, 1 - u)
                width = math.hypot(b[0] - a[0], b[1] - a[1])
                c = (b[0] + (a[0] - b[0]) * 0.26, b[1] + (a[1] - b[1]) * 0.26)
                r = min(1.7, max(0.6, width * 0.12))
                suck.append(f'    <circle cx="{c[0]:.1f}" cy="{c[1]:.1f}" r="{r:.2f}"/>')
    s += "  </g>\n"
    if suck:
        s += '  <g fill="#f2dcb8" fill-opacity="0.75">\n' + "\n".join(suck) + "\n  </g>\n"
    return s


def skin_speckles(kind, light, where):
    # Pale dots on the head (where "head") or the mantle ("mantle"), fewer towards the tail as the mosaic fades in;
    # none on the eye. Always the same dots (a fixed seed).
    import random
    g = SKIN[kind]
    rng = random.Random(7)
    count, r0, r1 = g["speckles"]
    start, ramp = g["fade"]
    ex, ey, er = g["eye"]
    dots = []
    for _ in range(count):
        x, y = rng.uniform(48, 236), rng.uniform(84, 190)
        r = rng.uniform(r0, r1)
        keep = rng.random()
        e = g["head"] if where == "head" else g["mantle"]
        span = ellipse_span((e[0], e[1], e[2] - r - 2, e[3] - r - 2), x)
        if not span or not span[0] < y < span[1]:
            continue
        if where == "mantle" and ellipse_span(g["head"], x) and \
                ellipse_span(g["head"], x)[0] < y < ellipse_span(g["head"], x)[1]:
            continue
        if (x - ex) ** 2 + (y - ey) ** 2 < (er + r + 3) ** 2:
            continue
        t = min(1.0, max(0.0, (x - start) / ramp))
        if keep < t * t * (3 - 2 * t) * 0.95:
            continue
        dots.append(f'    <circle cx="{x:.1f}" cy="{y:.1f}" r="{r:.2f}"/>')
    return f'  <g fill="{light}" fill-opacity="0.6">\n' + "\n".join(dots) + "\n  </g>\n"


def skin_bands(kind, bands, unit=1.0, xs=None, width=None, amp=None, strength=1.0):
    # Wavy zebra bands across the mantle from its top edge down, fading towards the tail where the mosaic is.
    g = SKIN[kind]
    start, ramp = g["fade"]
    s = (f'  <g fill="none" stroke="{bands}" stroke-linecap="round" stroke-linejoin="round" '
         f'stroke-width="{width or g["band_w"]:.2f}">\n')
    for x in xs or g["bands"]:
        span = ellipse_span(g["mantle"], x)
        top, bottom = span
        y0 = top + 3
        y1 = top + (bottom - top) * 0.7
        t = min(1.0, max(0.0, (x - start) / ramp))
        opacity = min(0.9, (0.5 - 0.3 * t) * strength)
        s += (f'    <path d="{wavy_line(x, y0, x + 5, y1, amp or (1.6 if kind == "detailed" else 3.0), 1.5)}" '
              f'stroke-opacity="{opacity:.2f}"/>\n')
    s += "  </g>\n"
    return s


def skin_head(kind, bands, light):
    # The head's speckles. (Short bands on the head were tried: they looked like cracks.)
    return skin_speckles(kind, light, "head")


def long_fit(kind, px=None):
    # The whole drawing's transform; for pixel sizes the offset is rounded to whole pixels.
    sc, tx, ty = LONG_FIT[kind]
    if px:
        unit = 256 / px
        tx, ty = round(tx / unit) * unit, round(ty / unit) * unit
    return sc, tx, ty


# Turning the drawing: matrices as SVG's (a, b, c, d, e, f): x' = a x + c y + e, y' = b x + d y + f.
def tilt_matrix(scale, angle, centre, offset=(0, 0)):
    # Scale and turn (degrees, clockwise on screen) about the drawing's point `centre`, which lands at the middle of
    # the square plus offset.
    import math
    a = math.radians(angle)
    cs, sn = math.cos(a) * scale, math.sin(a) * scale
    ex = 128 + offset[0] - (cs * centre[0] - sn * centre[1])
    ey = 128 + offset[1] - (sn * centre[0] + cs * centre[1])
    return (cs, sn, -sn, cs, ex, ey)


def mat_apply(m, q):
    return (m[0] * q[0] + m[2] * q[1] + m[4], m[1] * q[0] + m[3] * q[1] + m[5])


def mat_inverse(m):
    a, b, c, d, e, f = m
    det = a * d - b * c
    return (d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det)


def side_sized(p, px, grow=False, long=False, tilt=None, skin=False):
    # The side view drawn for one pixel size (16 to 64): the same fish as detailed(), filling more of the square, with
    # fewer and bolder parts the smaller it gets, a dark rim to part it from the sky, and a pixel-snapped mosaic.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    unit = 256 / px
    small = px <= 32
    s = header(p, small)
    s += '\n  <rect width="256" height="256" rx="56" fill="url(#sky)"/>\n'
    if px >= 48:
        s += '''  <g fill="#e8f1ff">
    <circle cx="44" cy="44" r="3"/>
    <circle cx="128" cy="34" r="2.6"/>
    <circle cx="56" cy="218" r="2.6"/>
    <circle cx="214" cy="218" r="2.8"/>
  </g>
  <circle cx="206" cy="44" r="26" fill="url(#glow)"/>
'''
    if px >= 22:
        s += '  <path d="M208 18 L211.5 40.5 L234 44 L211.5 47.5 L208 70 L204.5 47.5 L182 44 L204.5 40.5 Z" fill="#fff7d6"/>\n'
    kind = "small" if small else "medium"
    rim = 1.0 * unit if small else 0.6 * unit
    if long:
        sc, tx, ty = long_fit(kind, px)
        group = f'  <g transform="translate({tx:.3f} {ty:.3f}) scale({sc})">\n'
        if tilt:
            mat = tilt_matrix(*tilt)
            group = f'  <g transform="matrix({" ".join(f"{v:.5f}" for v in mat)})">\n'
        s += group
    # Body: larger the smaller the icon.
    cx, cy = 152, 138
    # grow: a taller body and a bigger head and eye (the transparent icon, which has room above and below).
    rx, ry = ((90, 63) if small else (89, 54)) if grow else ((90, 56) if small else (84, 48))
    # The fin: a ring of beads on a faint skirt.
    beads = 20 if px <= 16 else 24 if small else 32
    bead = max(1.0, 0.75 if px > 32 else 0.8) * unit if px <= 32 else 4.8
    s += f'  <ellipse cx="{cx}" cy="{cy}" rx="{rx + 12}" ry="{ry + 12}" fill="{fin}" fill-opacity="0.22"/>\n'
    s += ellipse_ring(cx, cy, rx + 7, ry + 7, beads, bead, fin, 0.9, lambda x, y: x < cx - rx + 10)
    # Arms: three thick ones for small sizes, four for 48 and 64.
    if long:
        # Skin detail at 48 and 64 px: only the wavy bands on mantle and arms, drawn at least a pixel wide (speckles
        # and suckers were noise at these sizes); none below 48 px.
        skin = skin and px >= 48
        s += long_arms(kind, rim, unit, px >= 48, bands if skin else None)
    elif small:
        s += '''  <path d="M76 108 C54 88 34 76 6 70 C22 94 36 116 52 138 Z" fill="url(#arm)"/>
  <path d="M60 124 C40 122 22 126 0 140 C22 146 40 152 58 156 Z" fill="url(#arm)"/>
  <path d="M60 146 C46 168 32 188 18 216 C42 200 62 186 84 172 Z" fill="url(#arm)"/>
'''
    else:
        s += '''  <path d="M64 122 C46 108 32 100 10 98 C28 108 42 122 56 136 Z" fill="url(#arm)"/>
  <path d="M60 132 C42 128 26 128 6 134 C26 138 42 142 58 146 Z" fill="url(#arm)"/>
  <path d="M60 144 C42 148 28 156 12 168 C32 162 46 158 62 154 Z" fill="url(#arm)"/>
  <path d="M66 150 C54 160 44 172 34 188 C48 176 58 168 72 158 Z" fill="url(#arm)"/>
'''
    s += f'''  <ellipse cx="{cx}" cy="{cy}" rx="{rx + rim:.2f}" ry="{ry + rim:.2f}" fill="{bands}"/>
  <ellipse cx="{cx}" cy="{cy}" rx="{rx}" ry="{ry}" fill="url(#mantle)"/>
  <ellipse cx="{cx}" cy="{cy}" rx="{rx}" ry="{ry}" fill="url(#shade)"/>
'''
    # Mosaic: 2-pixel cells touching below 48 px (a real Bayer grid), 2 px with a 1 px gap at 48 and up. With long
    # arms it is laid out outside the drawing's transform, so its cells stay on the pixel grid.
    def m(mx, my, mrx, mry, gap, start, ramp):
        if not long:
            return pixel_mosaic(mx, my, mrx, mry, px, 2, gap, start, ramp)
        if tilt:
            # The mosaic's ellipse through the drawing's matrix, filled with cells square to the pixels, fading
            # along the fish (by the cell's x before the turn).
            region = [mat_apply(mat, (mx + mrx * c[0], my + mry * c[1])) for c in circle_points(0, 0, 1, 96)]
            inv = mat_inverse(mat)
            fade = lambda x, y: (mat_apply(inv, (x, y))[0] - start) / ramp
            return "  </g>\n" + mosaic_in(region, px, 2 + gap, 2, 0, 1, 0, fade) + group
        return ("  </g>\n" + pixel_mosaic(tx + sc * mx, ty + sc * my, sc * mrx, sc * mry, px, 2, gap, tx + sc * start,
                                          sc * ramp) + group)
    if px <= 16:
        s += m(cx + 6, cy, rx - 8, ry - 8, 0, cx - 4, 4)
    elif small:
        s += m(cx, cy, rx - 6, ry - 6, 0, cx - 10, 20)
    else:
        s += m(cx, cy, rx - 4, ry - 4, 1, cx - 22, 50)
    if not small and skin:
        s += f'  <ellipse cx="146" cy="{cy - ry + 18}" rx="50" ry="10" fill="#fff" fill-opacity="0.18"/>\n'
        xs = (104, 124, 144) if px < 64 else (102, 119, 136, 153)
        s += skin_bands("medium", bands, unit, xs, max(4.6, 1.3 * unit), 0.8 * unit, 1.4)
    elif not small:
        s += f'''  <ellipse cx="146" cy="{cy - ry + 18}" rx="50" ry="10" fill="#fff" fill-opacity="0.18"/>
  <g fill="none" stroke="{bands}" stroke-opacity="0.5" stroke-width="{1.2 * unit:.2f}" stroke-linecap="round">
    <path d="M104 {cy - 34} q9 34 0 68"/>
    <path d="M126 {cy - 42} q10 42 0 84"/>
  </g>
'''
    # Head and eye.
    hx, hy = (84, cy) if small else (80, cy)
    hr = ((43, 43) if small else (35, 34)) if grow else ((40, 38) if small else (32, 30))
    er = (31 if small else 21) if grow else (29 if small else 19)
    s += f'''  <ellipse cx="{hx}" cy="{hy}" rx="{hr[0] + rim:.2f}" ry="{hr[1] + rim:.2f}" fill="{bands}"/>
  <ellipse cx="{hx}" cy="{hy}" rx="{hr[0]}" ry="{hr[1]}" fill="{head}"/>
'''
    w = 0.9 * unit if px <= 24 else 0.8 * unit if small else max(1.0 * unit, 5)
    level = 0 if px <= 16 else 2 if px >= 64 else 1
    s += turned_eye(rich_eye(hx + 2, hy - 8, er, er * 0.78, w, bands, level), -tilt[1] if tilt else 0, hx + 2, hy - 8)
    if long:
        s += "  </g>\n"
    s += "</svg>\n"
    return s


def detailed_long(p, eye_turn=0, skin=False, extras=False):
    # detailed() with the long arms and tentacles in place of its short arms.
    s = detailed(p, eye_turn, skin, extras)
    i = s.index("  <!-- Arms, reaching forward. -->")
    j = s.index("  <!-- Mantle, with its skin")
    return s[:i] + "  <!-- Arms, reaching forward and down, and the two tentacles. -->\n" + long_arms("detailed", 1, 1, True, p[9] if skin else None) + "\n" + s[j:]


SEPIA = ("#000000", "#000000", "#efd3a8", "#bf8a56", "#7c4a24", "#c99460", "#9a6334", "#d9a670", "#c98f55", "#4a2a14",
         "#fffaf0", "#f5b942")


def transparent(svg, dy, scale=None):
    # No sky, stars or glow: the fish alone on a transparent square, moved down or up by dy (whole pixels for the
    # pixel-snapped sizes) to sit in the middle.
    import re
    svg = svg.replace('  <rect width="256" height="256" rx="56" fill="url(#sky)"/>\n', '')
    svg = re.sub(r'  <g fill="#e8f1ff">\n(    <circle[^\n]*\n)+  </g>\n', '', svg)
    svg = re.sub(r'  <circle [^\n]*fill="url\(#glow\)"/>\n', '', svg)
    svg = re.sub(r'  <path d="[^"]*" fill="#fff7d6"/>\n', '', svg)
    svg = svg.replace("a cuttlefish under the night sky", "a cuttlefish in sepia colours")
    # The faint skirt under the fin beads would show as a glow on a light panel.
    svg = re.sub(r'  <ellipse [^\n]*fill-opacity="0.22"/>\n', '', svg)
    head, body = svg.split("  </defs>\n", 1)
    body = body.replace("</svg>\n", "")
    move = f"translate(0 {dy:.3f})"
    if scale:
        # scale = (factor, x, y): (x, y) goes to the middle of the square, everything grows about it.
        move = f"translate(128 128) scale({scale[0]}) translate({-scale[1]} {-scale[2]})"
    return f'{head}  </defs>\n  <g transform="{move}">\n{body}  </g>\n</svg>\n'


# A truer common cuttlefish, side view, facing left: a long mantle running smoothly into a broad head, one fin
# rippling along the whole mantle, a large eye high on the head, eight short arms held together in a tapering
# bundle, zebra bands over mantle and arms; the Bayer mosaic stands for its chromatophores on the back half.
TRUE_BODY = ((44, 106), [((54, 86), (80, 80), (98, 90)),        # head top, over the eye
                         ((130, 72), (196, 72), (222, 96)),     # mantle top
                         ((240, 112), (240, 144), (222, 158)),  # tail
                         ((196, 178), (130, 178), (98, 162)),   # mantle bottom
                         ((80, 170), (54, 164), (44, 148))])    # head bottom


def fin_ribbon(points, x_from, base, amp, waves):
    # The fin: the mantle outline pushed out by base + a ripple, from x_from round the tail and back; returned as
    # a closed polygon (outer edge out, the outline itself back).
    import math
    run = [q for q in points if q[0] >= x_from]
    # Keep the run in path order from the top front, round the tail, to the bottom front.
    n = len(run)
    out = []
    for k, (x, y) in enumerate(run):
        a = run[max(k - 1, 0)]
        b = run[min(k + 1, n - 1)]
        tx, ty = b[0] - a[0], b[1] - a[1]
        length = math.hypot(tx, ty) or 1
        nx, ny = ty / length, -tx / length          # outward normal for a clockwise outline
        t = k / (n - 1)
        taper = min(1.0, t * 8, (1 - t) * 8)        # thin where the fin starts and ends near the head
        d = (base + amp * math.sin(t * waves * 2 * math.pi)) * taper
        out.append((x + nx * d, y + ny * d))
    return out + run[::-1]


def polygon_path(points):
    return "M" + " L".join(f"{x:.1f} {y:.1f}" for x, y in points) + " Z"


def mosaic_in(points, px, pitch_px, size_px, start, ramp, inset, fade=None):
    # Bayer cells inside the polygon `points` (each corner at least `inset` units in), fading in from x = start over
    # `ramp`, or by fade(x, y) of each cell's middle; laid on the pixel grid of a px-sized rendering when px is given
    # (sizes in pixels), else in units.
    unit = 256 / px if px else 1
    pitch, size = pitch_px * unit, size_px * unit
    xs = [q[0] for q in points]
    ys = [q[1] for q in points]
    cells = []
    j = 0
    y = (int(min(ys) / unit)) * unit
    while y < max(ys):
        i = 0
        x = (int((min(xs) if fade else start) / unit)) * unit
        while x < max(xs):
            corners = [(x - inset, y - inset), (x + size + inset, y - inset), (x - inset, y + size + inset),
                       (x + size + inset, y + size + inset)]
            if all(inside(points, cx, cy) for cx, cy in corners):
                t = fade(x + size / 2, y + size / 2) if fade else (x + size / 2 - start) / ramp
                t = min(1.0, max(0.0, t))
                a = t * t * (3 - 2 * t)
                if a >= 0.03:
                    colour = (BAYER[0], BAYER[1]) if j % 2 == 0 else (BAYER[1], BAYER[2])
                    cells.append(f'    <rect x="{x:.3f}" y="{y:.3f}" width="{size:.3f}" height="{size:.3f}" '
                                 f'fill="{colour[i % 2]}" fill-opacity="{a:.2f}"/>')
            i += 1
            x += pitch
        j += 1
        y += pitch
    return "  <g>\n" + "\n".join(cells) + "\n  </g>\n"


def true_side(p, px=None):
    # px None: the scalable drawing; otherwise drawn for that pixel size (fewer, bolder parts, mosaic on the pixel
    # grid). Transparent square, no sky.
    sky0, sky1, m0, m1, m2, head, arm0, arm1, fin, bands, white, iris = p
    unit = 256 / px if px else 1.0
    small = px is not None and px <= 32
    start, curves = TRUE_BODY
    outline = bezier_outline(start, curves, 40)
    body = path_of(start, curves)
    s = header(p, small).replace("a cuttlefish under the night sky", "a common cuttlefish in sepia colours")
    s = s.replace('  </defs>\n', f'''    <linearGradient id="body" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{m0}"/>
      <stop offset="0.55" stop-color="{m1}"/>
      <stop offset="1" stop-color="{m2}"/>
    </linearGradient>
  </defs>
''')
    # Fin all round the mantle, rippling.
    ribbon = fin_ribbon(outline, 96, 10 if small else 7, 2.5 if small else 2.5, 6 if small else 9)
    s += f'  <path d="{polygon_path(ribbon)}" fill="{fin}" stroke="{bands}" stroke-opacity="0.55" ' \
         f'stroke-width="{max(unit * 0.6, 1.6):.2f}" stroke-linejoin="round"/>\n'
    # Arms: held close together and pointing forward, the top pair a little raised; tapered, with dark rims.
    arms = ["M54 102 C40 98 24 98 8 102 C22 106 38 112 52 116 Z",
            "M50 112 C34 114 18 118 2 124 C18 128 34 128 50 128 Z",
            "M50 124 C34 130 20 136 6 144 C22 144 36 142 50 140 Z",
            "M54 136 C42 146 30 154 16 160 C32 160 44 156 58 150 Z"]
    if small:
        arms = ["M56 100 C40 96 22 96 4 102 C20 108 38 114 54 120 Z",
                "M52 116 C36 120 20 126 2 134 C20 138 36 138 52 138 Z",
                "M56 134 C44 146 30 156 12 164 C32 166 46 160 60 152 Z"]
    rim_w = max(unit * 0.6, 1.6)
    s += f'  <g fill="url(#arm)" stroke="{bands}" stroke-opacity="0.6" stroke-width="{rim_w:.2f}" stroke-linejoin="round">\n'
    s += "".join(f'    <path d="{a}"/>\n' for a in arms) + "  </g>\n"
    # Body: head and mantle in one outline, with a dark rim.
    s += f'  <path d="{body}" fill="url(#body)" stroke="{bands}" stroke-width="{max(unit * (1.0 if small else 0.7), 2):.2f}" stroke-linejoin="round"/>\n'
    if px:
        s += mosaic_in(outline, px, 2, 2, 150 if small else 140, 30 if small else 60, unit * 0.5)
    else:
        s += mosaic_in(outline, None, 8.0, 6.4, 136, 70, 4)
    # Zebra bands across the back, from the dorsal edge down, and on the arms.
    bw = max(unit * (1.6 if small else 1.1), 5)
    zebra = ["M108 84 C112 100 110 116 106 130", "M128 77 C134 96 132 116 126 134", "M150 74 C156 94 154 114 148 132"]
    if not px:
        zebra += ["M172 74 C178 92 176 108 170 124", "M194 78 C198 92 196 104 192 116"]
    elif not small:
        zebra += ["M172 74 C178 92 176 108 170 124"]
    s += f'  <g fill="none" stroke="{bands}" stroke-opacity="0.55" stroke-width="{bw:.2f}" stroke-linecap="round">\n'
    s += "".join(f'    <path d="{z}"/>\n' for z in (zebra if not small else zebra[:2]))
    s += "  </g>\n"
    # Eye, high on the head.
    er = 24 if small else 18
    w = (0.9 * unit if px <= 24 else 0.8 * unit) if small else (max(1.0 * unit, 5) if px else 3.2)
    level = 0 if (px and px <= 16) else 1 if px and px < 64 else 2
    s += rich_eye(74, 110 if small else 112, er, er * 0.78, w, bands, level)
    return s + "</svg>\n"


# The common cuttlefish as in a side photo: head raised, body running diagonally down and back, the arm bundle
# curling down and back under the head like a hook, the eye on a bump on top of the head, a band of zebra stripes
# along the back with a speckled band below it (here the Bayer mosaic) edged by a pale line, a pale underside and a
# rippling fin with a pale edge along the bottom. Drawn level, then turned by PHOTO_TURN degrees about the middle.
PHOTO_TURN = 26
PHOTO_MANTLE = ((96, 96), [((140, 82), (212, 86), (246, 112)),     # back
                           ((256, 120), (254, 134), (242, 140)),   # tail
                           ((210, 158), (140, 168), (100, 160))])  # underside
PHOTO_ZEBRA_LOW = ((236, 118), (206, 102), (140, 100), (100, 114))  # lower edge of the zebra band, tail to head
PHOTO_DOTS_LOW = ((238, 134), (204, 132), (142, 134), (102, 148))   # lower edge of the speckled band
PHOTO_COLOURS = {"rim": "#4a2a14", "under0": "#f1e7d6", "under1": "#cbb596", "zebra": "#f8efdf",
                 "stripe": "#5a3418", "line": "#fffaf0", "fin": "#e0cfb5", "head0": "#f6ecdb", "head1": "#cdb38c",
                 "arm0": "#f1e5cf", "arm1": "#c9ab80"}


def cubic(p0, c1, c2, p1, t):
    u = 1 - t
    return (u ** 3 * p0[0] + 3 * u * u * t * c1[0] + 3 * u * t * t * c2[0] + t ** 3 * p1[0],
            u ** 3 * p0[1] + 3 * u * u * t * c1[1] + 3 * u * t * t * c2[1] + t ** 3 * p1[1])


def turned(points, angle, cx=128, cy=128):
    import math
    a = math.radians(angle)
    c, s = math.cos(a), math.sin(a)
    return [(cx + (x - cx) * c - (y - cy) * s, cy + (x - cx) * s + (y - cy) * c) for x, y in points]


def photo_cuttlefish(px=None):
    # px None: the scalable drawing; otherwise the drawing for that pixel size (fewer, bolder parts; the mosaic on
    # the pixel grid, laid out after the turn so its cells stay square to the pixels).
    c = PHOTO_COLOURS
    unit = 256 / px if px else 1.0
    small = px is not None and px <= 32
    rim = max(unit * (0.9 if small else 0.6), 1.8)
    shift = -round(8 / unit) * unit    # whole pixels, to keep the mosaic on the pixel grid
    start, curves = PHOTO_MANTLE
    back = (start, *curves[0])
    tail = (curves[0][2], *curves[1])
    under = (curves[1][2], *curves[2])
    s = f'''<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
  <!-- Cuttlefish{" (" + str(px) + " px)" if px else ""}: a common cuttlefish, head raised, arms curled under, a zebra
       band along its back over a band of Bayer mosaic. No clip paths or masks: Qt SVG (Plasma's icons) does not
       draw them. -->
  <defs>
    <linearGradient id="under" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0.3" stop-color="{c["under0"]}"/>
      <stop offset="1" stop-color="{c["under1"]}"/>
    </linearGradient>
    <linearGradient id="head" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{c["head0"]}"/>
      <stop offset="1" stop-color="{c["head1"]}"/>
    </linearGradient>
    <linearGradient id="arm" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="{c["arm0"]}"/>
      <stop offset="1" stop-color="{c["arm1"]}"/>
    </linearGradient>
    <radialGradient id="iris" cx="0.5" cy="0.45" r="0.55">
      <stop offset="0" stop-color="#ffe49a"/>
      <stop offset="0.6" stop-color="#f5b942"/>
      <stop offset="1" stop-color="#b8700f"/>
    </radialGradient>
  </defs>
  <g transform="translate({shift:.3f} 0)">
  <g transform="rotate({PHOTO_TURN} 128 128)">
'''
    # Fin: from the back near the tail, round the tail and along the underside, rippling, with a pale edge.
    steps = 40
    run = [cubic(*back, k / steps) for k in range(int(steps * 0.7), steps)]
    run += [cubic(*tail, k / steps) for k in range(steps)]
    run += [cubic(*under, k / steps) for k in range(steps + 1)]
    ribbon = fin_ribbon(run, 90, 11 if small else 9, 3 if small else 3, 5 if small else 8)
    outer = ribbon[:len(run)]
    s += f'    <path d="{polygon_path(ribbon)}" fill="{c["fin"]}" stroke="{c["rim"]}" stroke-width="{rim:.2f}" stroke-linejoin="round"/>\n'
    if not small:
        edge = [(x + (ox - x) * 0.72, y + (oy - y) * 0.72) for (x, y), (ox, oy) in zip(run, outer)]
        s += (f'    <path d="M' + " L".join(f"{x:.1f} {y:.1f}" for x, y in edge[3:-3]) +
              f'" fill="none" stroke="{c["line"]}" stroke-width="{max(unit * 0.5, 1.6):.2f}" stroke-linecap="round"/>\n')
    # Mantle, pale underneath.
    s += f'    <path d="{path_of(start, curves)}" fill="url(#under)" stroke="{c["rim"]}" stroke-width="{rim:.2f}" stroke-linejoin="round"/>\n'
    # Zebra band along the back.
    zl = PHOTO_ZEBRA_LOW
    band = (f"M{back[0][0]} {back[0][1]} C{back[1][0]} {back[1][1]} {back[2][0]} {back[2][1]} {back[3][0]} {back[3][1]} "
            f"L{zl[0][0]} {zl[0][1]} C{zl[1][0]} {zl[1][1]} {zl[2][0]} {zl[2][1]} {zl[3][0]} {zl[3][1]} Z")
    s += f'    <path d="{band}" fill="{c["zebra"]}"/>\n'
    count = 7 if small else 15
    width = max(unit * (1.6 if small else 1.0), 4.0 if small else 3.2)
    stripes = []
    for n in range(count):
        t = 0.1 + 0.85 * n / (count - 1)
        a = cubic(*back, t)
        b = cubic(zl[3], zl[2], zl[1], zl[0], t - 0.03)    # the lower edge runs head to tail here
        a = (a[0] + (b[0] - a[0]) * 0.08, a[1] + (b[1] - a[1]) * 0.08)
        b = (a[0] + (b[0] - a[0]) * 0.9, a[1] + (b[1] - a[1]) * 0.9)
        stripes.append(f"M{a[0]:.1f} {a[1]:.1f} L{b[0]:.1f} {b[1]:.1f}")
    s += (f'    <path d="{" ".join(stripes)}" stroke="{c["stripe"]}" stroke-width="{width:.2f}" stroke-linecap="round"/>\n')
    # The back again as a rim over the band.
    s += (f'    <path d="M{back[0][0]} {back[0][1]} C{back[1][0]} {back[1][1]} {back[2][0]} {back[2][1]} {back[3][0]} {back[3][1]}" '
          f'fill="none" stroke="{c["rim"]}" stroke-width="{rim:.2f}" stroke-linecap="round"/>\n')
    s += "  </g>\n"
    # Mosaic: the speckled band between the zebra band and the pale line, laid out after the turn.
    dl = PHOTO_DOTS_LOW
    region = [cubic(zl[3], zl[2], zl[1], zl[0], k / 30) for k in range(31)]
    region += [cubic(*dl, k / 30) for k in range(31)]
    region = turned(region, PHOTO_TURN)
    if px:
        s += mosaic_in(region, px, 2, 2, 0, 1, 0)
    else:
        s += mosaic_in(region, None, 7.0, 5.6, 0, 1, 0.5)
    s += f'  <g transform="rotate({PHOTO_TURN} 128 128)">\n'
    s += (f'    <path d="M{dl[0][0]} {dl[0][1]} C{dl[1][0]} {dl[1][1]} {dl[2][0]} {dl[2][1]} {dl[3][0]} {dl[3][1]}" '
          f'fill="none" stroke="{c["line"]}" stroke-width="{max(unit * 0.7, 2.4):.2f}" stroke-linecap="round"/>\n')
    # Arms: a thick bundle from the front of the head, curling down and back under it, with a second curled tip.
    s += f'''    <path d="M60 96 C34 96 18 116 18 140 C18 164 34 182 62 186 C70 187 74 181 68 177 C50 172 40 160 40 144
             C40 128 50 120 66 122 Z" fill="url(#arm)" stroke="{c["rim"]}" stroke-width="{rim:.2f}" stroke-linejoin="round"/>
'''
    if not small:
        s += f'''    <path d="M64 124 C54 130 50 142 54 154 C58 164 68 170 82 170 C88 170 89 165 84 163 C72 160 66 152 66 144
             C66 136 70 130 76 128 Z" fill="url(#arm)" stroke="{c["rim"]}" stroke-width="{rim:.2f}" stroke-linejoin="round"/>
    <path d="M52 102 C36 108 28 124 28 140 C28 156 38 170 56 178" fill="none" stroke="{c["rim"]}" stroke-opacity="0.35"
          stroke-width="{max(unit * 0.5, 1.4):.2f}" stroke-linecap="round"/>
'''
    # Head, and the eye on a bump on top of it.
    s += f'''    <path d="M54 104 C58 84 78 76 96 80 C108 84 114 96 112 112 C110 130 96 140 78 138 C62 136 50 124 54 104 Z"
          fill="url(#head)" stroke="{c["rim"]}" stroke-width="{rim:.2f}" stroke-linejoin="round"/>
'''
    er = 21 if small else 15
    ex, ey = (86, 92) if small else (88, 92)
    s += f'    <circle cx="{ex}" cy="{ey}" r="{er * 1.3:.2f}" fill="url(#head)" stroke="{c["rim"]}" stroke-width="{rim:.2f}"/>\n'
    w = (0.9 * unit if px <= 24 else 0.8 * unit) if small else (max(1.0 * unit, 4.5) if px else 2.8)
    level = 0 if (px and px <= 16) else 1 if px and px < 64 else 2
    eye = rich_eye(ex, ey, er, er * 0.78, w, c["rim"], level)
    s += eye.replace('  <defs>\n    <radialGradient id="iris"', '  <defs>\n    <radialGradient id="iris-unused"')
    s += "  </g>\n  </g>\n</svg>\n"
    return s


# The emblem: a cuttlefish eye filling the icon: sepia skin round it, a hooding lid over the top, a W-shaped pupil;
# the iris is a Bayer mosaic ("mosaic") or gold with a ring of Bayer cells ("ring").
EMBLEM = {"skin0": "#e2b987", "skin1": "#8a5a30", "rim": "#3e2410", "white": "#fbf3e4", "gold0": "#ffe49a",
          "gold1": "#e0a03a", "gold2": "#9a5a12", "pupil": "#141010"}


def circle_points(cx, cy, r, n=72):
    import math
    return [(cx + r * math.cos(2 * math.pi * k / n), cy + r * math.sin(2 * math.pi * k / n)) for k in range(n)]


def eye_emblem(px=None, style="mosaic"):
    import math
    c = EMBLEM
    unit = 256 / px if px else 1.0
    rim = max(unit * (1.0 if px and px <= 32 else 0.7), 3.0)
    tiny = px is not None and px <= 16
    cx, cy = 128, 128
    skin_r, white_r, iris_r = 120, 94, 72
    s = f'''<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
  <!-- Cuttlefish{" (" + str(px) + " px)" if px else ""}: the eye of a cuttlefish, with its W-shaped pupil{", and a Bayer mosaic for an iris" if style == "mosaic" else ""}.
       No clip paths or masks: Qt SVG (Plasma's icons) does not draw them. -->
  <defs>
    <linearGradient id="skin" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{c["skin0"]}"/>
      <stop offset="1" stop-color="{c["skin1"]}"/>
    </linearGradient>
    <radialGradient id="gold" cx="0.5" cy="0.5" r="0.5">
      <stop offset="0.2" stop-color="{c["gold0"]}"/>
      <stop offset="0.75" stop-color="{c["gold1"]}"/>
      <stop offset="1" stop-color="{c["gold2"]}"/>
    </radialGradient>
  </defs>
  <circle cx="{cx}" cy="{cy}" r="{skin_r - rim / 2:.2f}" fill="url(#skin)" stroke="{c["rim"]}" stroke-width="{rim:.2f}"/>
  <circle cx="{cx}" cy="{cy + 4}" r="{white_r}" fill="{c["white"]}" stroke="{c["rim"]}" stroke-width="{rim * 0.7:.2f}"/>
  <circle cx="{cx}" cy="{cy + 4}" r="{iris_r}" fill="url(#gold)"/>
'''
    icy = cy + 4
    if style == "mosaic":
        region = circle_points(cx, icy, iris_r - (unit * 0.3 if px else 2))
        if px:
            s += mosaic_in(region, px, 2, 2, 0, 1, 0)
        else:
            s += mosaic_in(region, None, 13.0, 11.0, 0, 1, 0)
    else:
        if px:
            ring = [q for q in circle_points(cx, icy, iris_r - unit * 1.2)]
            inner = circle_points(cx, icy, iris_r * 0.62)
            s += mosaic_in(ring + ring[:1] + inner[::-1] + inner[-1:], px, 2, 2, 0, 1, 0)
        else:
            ring = circle_points(cx, icy, iris_r - 3)
            inner = circle_points(cx, icy, iris_r * 0.66)
            s += mosaic_in(ring + ring[:1] + inner[::-1] + inner[-1:], None, 10.0, 8.0, 0, 1, 0)
    s += f'  <circle cx="{cx}" cy="{icy}" r="{iris_r}" fill="none" stroke="{c["gold2"]}" stroke-width="{max(rim, unit * 0.8):.2f}"/>\n'
    # The W pupil as a cuttlefish's is: a dark bowl, smooth below, with a tongue of iris hanging into it from the
    # top middle, which makes the W.
    k = iris_r / 72 * (1.08 if px and px <= 24 else 1.0)
    oy = icy - 2
    def at(x, y):
        return f"{cx + x * k:.1f} {oy + y * k:.1f}"
    d = (f"M{at(-52, -14)} C{at(-48, 46)} {at(48, 46)} {at(52, -14)} "
         f"C{at(44, -4)} {at(34, 2)} {at(22, -2)} C{at(12, -6)} {at(10, 18)} {at(0, 18)} "
         f"C{at(-10, 18)} {at(-12, -6)} {at(-22, -2)} C{at(-34, 2)} {at(-44, -4)} {at(-52, -14)} Z")
    s += f'  <path d="{d}" fill="{c["pupil"]}" stroke="{c["pupil"]}" stroke-width="{max(unit * 0.4, 2):.2f}" stroke-linejoin="round"/>\n'
    # The lid: skin hooding the top of the eye, its edge a little lower in the middle.
    a = math.radians(32)
    lx, ly = cx - white_r * math.cos(a), icy - white_r * math.sin(a)
    rx_, ry_ = cx + white_r * math.cos(a), ly
    low = icy - white_r * 0.66
    s += (f'  <path d="M{lx - 2:.1f} {ly:.1f} A{white_r + 2} {white_r + 2} 0 0 1 {rx_ + 2:.1f} {ry_:.1f} '
          f'Q{cx} {low:.1f} {lx - 2:.1f} {ly:.1f} Z" fill="{c["skin0"]}"/>\n')
    s += (f'  <path d="M{lx:.1f} {ly:.1f} Q{cx} {low:.1f} {rx_:.1f} {ry_:.1f}" fill="none" '
          f'stroke="{c["rim"]}" stroke-opacity="0.7" stroke-width="{rim * 0.7:.2f}" stroke-linecap="round"/>\n')
    # Highlights.
    if not tiny:
        s += f'  <circle cx="{cx + 34}" cy="{icy - 26}" r="{max(11, unit * 1.0):.1f}" fill="#fff"/>\n'
    if not px or px >= 48:
        s += f'  <circle cx="{cx - 36}" cy="{icy + 40}" r="5" fill="#fff" fill-opacity="0.8"/>\n'
    return s + "</svg>\n"


def mirrored(svg):
    # The drawing turned to face right: mirrored about the middle (x -> 256 - x keeps the pixel grid at every size).
    head, body = svg.split("  </defs>\n", 1)
    body = body.replace("</svg>\n", "")
    return f'{head}  </defs>\n  <g transform="matrix(-1 0 0 1 256 0)">\n{body}  </g>\n</svg>\n'


# Colour schemes for the transparent icon, tried against sepia: all mid-toned with a dark rim, to stand on dark and
# light panels. Order as PALETTES; the last two: tentacle club, suckers.
TRANSPARENT_PALETTES = {
    "sepia": SEPIA + ("#c48a52", "#f2dcb8"),
    "moon": ("#000000", "#000000", "#eef2f9", "#b9c6dc", "#7486a8", "#c3cfe3", "#7d8fb0", "#c9d4e6", "#9fb0cc", "#33405c",
             "#ffffff", "#f5b942", "#8ea0c0", "#eef2f9"),
    "pearl": ("#000000", "#000000", "#f6f0f8", "#d9cde2", "#a293b4", "#e2d8ea", "#9c8cb0", "#e4daec", "#c2b2d2", "#4b3424",
              "#ffffff", "#f5b942", "#b4a2c8", "#f6f0f8"),
    "ember": ("#000000", "#000000", "#ffc58a", "#f08a4b", "#a8412d", "#e9844d", "#b9512f", "#f6a868", "#e07a44", "#5a1c10",
              "#fff4e0", "#ffd24a", "#d66a3a", "#ffe0b8"),
    "teal": ("#000000", "#000000", "#8fe8d9", "#34b5ae", "#13707c", "#40bcb4", "#1d8a8f", "#86ded3", "#3aa9a6", "#0a3c45",
             "#f2fffb", "#ffd24a", "#2a9c9c", "#d8fff7"),
    "violet": ("#000000", "#000000", "#e8bff4", "#b06ad0", "#6a3394", "#bb72d8", "#8a49b2", "#e2b4f2", "#a865cc", "#36134f",
               "#fff4ff", "#ffd24a", "#9a58c4", "#f4dcff"),
}


def recoloured(svg, palette):
    # The long-arm drawing's fixed club and sucker colours, swapped for the palette's.
    return svg.replace("#c48a52", palette[12]).replace("#f2dcb8", palette[13])


def icon_in(name, px=None):
    p = TRANSPARENT_PALETTES[name]
    if px:
        return recoloured(mirrored(transparent(side_sized(p[:12], px, True, True), 0)), p)
    return recoloured(mirrored(transparent(detailed_long(p[:12]), 0, (0.9, 100, 144))), p)


# The tilted icon: the right-facing fish turned 45 degrees head down (drawn facing left, so turned anticlockwise
# before the mirror), larger to use the diagonal. TILT: scale and the drawing's centre for each kind.
TILT_ANGLE = -45
TILT = {"detailed": (1.0, (88.7, 142.2)), "medium": (0.95, (98.3, 145.2)), "small": (0.9, (100.0, 141.1))}


def tilted_icon(name, px=None, skin=False, extras=False):
    p = TRANSPARENT_PALETTES[name]
    if px:
        kind = "small" if px <= 32 else "medium"
        scale, centre = TILT[kind]
        svg = transparent(side_sized(p[:12], px, True, True, (scale, TILT_ANGLE, centre), skin), 0)
    else:
        scale, centre = TILT["detailed"]
        svg = transparent(detailed_long(p[:12], -TILT_ANGLE, skin, extras), 0)
        mat = tilt_matrix(scale, TILT_ANGLE, centre)
        svg = svg.replace('<g transform="translate(0 0.000)">',
                          f'<g transform="matrix({" ".join(f"{v:.5f}" for v in mat)})">', 1)
    return recoloured(mirrored(svg), p)


def moon_sky(svg):
    # The "moon" colours of the night sky instead of the sepia ink: night blue, white-blue stars, a blue glow; no ink
    # swirls.
    import re
    svg = svg.replace('''      <stop offset="0" stop-color="#2b1a0e"/>
      <stop offset="0.55" stop-color="#4a2e17"/>
      <stop offset="1" stop-color="#6b4422"/>''', '''      <stop offset="0" stop-color="#0a0f1c"/>
      <stop offset="1" stop-color="#18233a"/>''')
    svg = re.sub(r'  <g fill="none" stroke-linecap="round">\n(    <path d="[^"]*" stroke="#9a6a3a"[^\n]*\n)+  </g>\n', '', svg)
    svg = svg.replace('<g fill="#f6e6c8">', '<g fill="#e8f1ff">')
    svg = svg.replace('stop-color="#ffd9a0"', 'stop-color="#7fd6ff"')
    svg = svg.replace("in sepia-ink water (Sepia is its genus;\n       the pigment came from its ink)", "under the night sky")
    return svg


if __name__ == "__main__" and len(sys.argv) == 2:
    out = sys.argv[1]
    for name, p in PALETTES.items():
        open(f"{out}/cuttlefish-{name}.svg", "w").write(detailed(p))
        open(f"{out}/cuttlefish-{name}-small.svg", "w").write(simple(p))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "front":
    p = PALETTES["moon"]
    open(f"{sys.argv[1]}/cuttlefish-front.svg", "w").write(front_detailed(p))
    open(f"{sys.argv[1]}/cuttlefish-front-small.svg", "w").write(front_simple(p))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "cameras":
    open(f"{sys.argv[1]}/cuttlefish-cameras.svg", "w").write(camera_detailed(PALETTES["moon"]))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "sepia":
    open(f"{sys.argv[1]}/cuttlefish-sepia.svg", "w").write(sepia_detailed(PALETTES["moon"]))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "sepia2":
    open(f"{sys.argv[1]}/cuttlefish-sepia-a.svg", "w").write(sepia_background(PALETTES["moon"]))
    open(f"{sys.argv[1]}/cuttlefish-sepia-b.svg", "w").write(sepia_cloud(PALETTES["moon"]))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "icon":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(moon_sky(front_short(PALETTES["moon"])))
    open(f"{sys.argv[1]}/sepia-cuttlefish-small.svg", "w").write(moon_sky(simple_sepia_small(PALETTES["moon"])))
    open(f"{sys.argv[1]}/sepia-cuttlefish-medium.svg", "w").write(moon_sky(front_short(PALETTES["moon"], True)))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "top":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(top_view(PALETTES["moon"]))
    open(f"{sys.argv[1]}/sepia-cuttlefish-small.svg", "w").write(top_view(PALETTES["moon"], True))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "tilted":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(tilted_front(PALETTES["moon"]))
    open(f"{sys.argv[1]}/sepia-cuttlefish-small.svg", "w").write(tilted_front(PALETTES["moon"], True))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "compare":
    open(f"{sys.argv[1]}/front-short.svg", "w").write(front_short(PALETTES["moon"]))
    open(f"{sys.argv[1]}/steep-tilt.svg", "w").write(steep_tilt(PALETTES["moon"]))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "side":
    p = PALETTES["moon"]
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(detailed(p))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(side_sized(p, px))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "sepia-side":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(transparent(detailed(SEPIA), 0, (1.1, 123.5, 134)))
    for px in (16, 22, 24, 32, 48, 64):
        unit = 256 / px
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(
            transparent(side_sized(SEPIA, px, True), -round(10 / unit) * unit))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "true":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(true_side(SEPIA))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(true_side(SEPIA, px))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "photo":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(photo_cuttlefish())
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(photo_cuttlefish(px))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] in ("eye", "eye-ring"):
    style = "mosaic" if sys.argv[2] == "eye" else "ring"
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(eye_emblem(None, style))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(eye_emblem(px, style))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "sepia-long":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(transparent(detailed_long(SEPIA), 0, (0.9, 100, 144)))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(transparent(side_sized(SEPIA, px, True, True), 0))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "sepia-long-right":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(mirrored(transparent(detailed_long(SEPIA), 0, (0.9, 100, 144))))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(mirrored(transparent(side_sized(SEPIA, px, True, True), 0)))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "colours":
    for name in TRANSPARENT_PALETTES:
        open(f"{sys.argv[1]}/{name}.svg", "w").write(icon_in(name))
        for px in (16, 22, 24, 32, 48, 64):
            open(f"{sys.argv[1]}/{name}-{px}.svg", "w").write(icon_in(name, px))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "tilt":
    for name in ("sepia", "teal", "ember"):
        open(f"{sys.argv[1]}/{name}.svg", "w").write(tilted_icon(name))
        for px in (16, 22, 24, 32, 48, 64):
            open(f"{sys.argv[1]}/{name}-{px}.svg", "w").write(tilted_icon(name, px))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "teal-tilt":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(tilted_icon("teal"))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(tilted_icon("teal", px))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "teal-skin":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(tilted_icon("teal", None, True))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(tilted_icon("teal", px, True))


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[2] == "teal-extras":
    open(f"{sys.argv[1]}/sepia-cuttlefish.svg", "w").write(tilted_icon("teal", None, True, True))
    for px in (16, 22, 24, 32, 48, 64):
        open(f"{sys.argv[1]}/sepia-cuttlefish-{px}.svg", "w").write(tilted_icon("teal", px, True))
