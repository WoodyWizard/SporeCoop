#!/usr/bin/env python3
"""Draw the co-op UI images: data/ui/*.png
- coop_icon: main menu item icon (white shape, the game tints it)
- toast_<kind>: notification panels (Spore-like dark blue glass, a coloured edge and icon)
- tooltip_bg: 9-slice dark blue glass tooltip background
- Cosmic Glass fullscreen F9 UI chrome: scrim, shell, cards, buttons, tabs, pill toggles, close, swatch, placeholders"""
import math
import os
from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), 'data', 'ui')
SS = 8  # supersampling


def person(d, cx, head_y, r, body_w, body_top, body_bottom, s, grow=0):
    g = grow
    d.ellipse([(cx - r - g) * s, (head_y - r - g) * s, (cx + r + g) * s, (head_y + r + g) * s], fill=255)
    d.rounded_rectangle([(cx - body_w - g) * s, (body_top - g) * s, (cx + body_w + g) * s, (body_bottom + g) * s],
                        radius=(body_w * 0.9 + g) * s, fill=255)


def coop_icon(size=62):
    s = SS
    mask = Image.new('L', (size * s, size * s), 0)
    d = ImageDraw.Draw(mask)
    person(d, 41, 15, 7, 11, 25, 46, s)                 # friend (back)
    front = (23, 22, 8.5, 14, 34, 58)
    person(d, *front, s, grow=3.5)                      # gap around the player...
    d2 = ImageDraw.Draw(mask)
    cut = Image.new('L', mask.size, 0)
    person(ImageDraw.Draw(cut), *front, s, grow=3.5)
    mask.paste(0, (0, 0), cut)
    person(d2, *front, s)                               # ...and the player (front)
    mask = mask.resize((size, size), Image.LANCZOS)
    img = Image.new('RGBA', (size, size), (255, 255, 255, 0))
    img.putalpha(mask)
    return img


TOASTS = {
    'info': ((92, 186, 255), 'i'),
    'join': ((88, 222, 142), 'plus'),
    'leave': ((244, 174, 78), 'minus'),
    'danger': ((255, 92, 96), 'bang'),
    'good': ((78, 228, 184), 'heart'),
    'vote': ((250, 206, 86), 'star'),
    'chat': ((146, 204, 255), 'bubble'),
}


def glyph(d, kind, cx, cy, r, s, fill):
    if kind == 'plus':
        w = r * 0.22
        d.rectangle([(cx - r * 0.6) * s, (cy - w) * s, (cx + r * 0.6) * s, (cy + w) * s], fill=fill)
        d.rectangle([(cx - w) * s, (cy - r * 0.6) * s, (cx + w) * s, (cy + r * 0.6) * s], fill=fill)
    elif kind == 'minus':
        w = r * 0.22
        d.rectangle([(cx - r * 0.6) * s, (cy - w) * s, (cx + r * 0.6) * s, (cy + w) * s], fill=fill)
    elif kind == 'bang':
        w = r * 0.17
        d.rounded_rectangle([(cx - w) * s, (cy - r * 0.62) * s, (cx + w) * s, (cy + r * 0.2) * s], radius=w * s, fill=fill)
        d.ellipse([(cx - w * 1.2) * s, (cy + r * 0.38) * s, (cx + w * 1.2) * s, (cy + r * 0.62) * s], fill=fill)
    elif kind == 'i':
        w = r * 0.16
        d.ellipse([(cx - w * 1.2) * s, (cy - r * 0.64) * s, (cx + w * 1.2) * s, (cy - r * 0.38) * s], fill=fill)
        d.rounded_rectangle([(cx - w) * s, (cy - r * 0.2) * s, (cx + w) * s, (cy + r * 0.62) * s], radius=w * s, fill=fill)
    elif kind == 'heart':
        pts = []
        for i in range(120):
            t = math.pi * 2 * i / 120
            x = 16 * math.sin(t) ** 3
            y = -(13 * math.cos(t) - 5 * math.cos(2 * t) - 2 * math.cos(3 * t) - math.cos(4 * t))
            pts.append(((cx + x * r / 26) * s, (cy + y * r / 26 + r * 0.05) * s))
        d.polygon(pts, fill=fill)
    elif kind == 'star':
        pts = []
        for i in range(10):
            a = -math.pi / 2 + i * math.pi / 5
            rr = r * (0.68 if i % 2 == 0 else 0.29)
            pts.append(((cx + math.cos(a) * rr) * s, (cy + math.sin(a) * rr) * s))
        d.polygon(pts, fill=fill)
    elif kind == 'bubble':
        d.rounded_rectangle([(cx - r * 0.62) * s, (cy - r * 0.48) * s, (cx + r * 0.62) * s, (cy + r * 0.3) * s],
                            radius=r * 0.25 * s, fill=fill)
        d.polygon([((cx - r * 0.3) * s, (cy + r * 0.2) * s), ((cx - r * 0.42) * s, (cy + r * 0.66) * s),
                   ((cx + r * 0.05) * s, (cy + r * 0.25) * s)], fill=fill)


def vgrad(w, h, top_rgba, bot_rgba):
    col = Image.new('RGBA', (1, h))
    for y in range(h):
        t = y / max(1, h - 1)
        rgba = tuple(int(round(top_rgba[i] + (bot_rgba[i] - top_rgba[i]) * t)) for i in range(4))
        col.putpixel((0, y), rgba)
    return col.resize((w, h), Image.NEAREST)


def glass_rect(w, h, rad, top_rgba, bot_rgba, border_rgba, inner_rgba=None,
               sheen_alpha=28, inset=1.5, border_w=1.5, bottom_bar_rgba=None, outer_glow_rgba=None):
    """Draw a supersampled 9-slice-ready Cosmic Glass rounded panel."""
    s = SS
    W, H = w * s, h * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    pad = int(round(inset * s))
    box = [pad, pad, W - pad - 1, H - pad - 1]
    r_px = int(round(rad * s))

    if outer_glow_rgba is not None:
        glow = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        ImageDraw.Draw(glow).rounded_rectangle(
            [max(0, pad - s), max(0, pad - s), min(W - 1, W - pad + s - 1), min(H - 1, H - pad + s - 1)],
            radius=r_px + s, outline=outer_glow_rgba, width=int(2.2 * s))
        glow = glow.filter(ImageFilter.GaussianBlur(radius=1.8 * s))
        img.alpha_composite(glow)

    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle(box, radius=r_px, fill=255)
    fill = vgrad(W, H, top_rgba, bot_rgba)
    panel = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    panel.paste(fill, (0, 0), mask)
    img.alpha_composite(panel)

    if sheen_alpha > 0:
        sheen = vgrad(W, H // 2, (215, 242, 255, sheen_alpha), (215, 242, 255, 0))
        sheen_full = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        sheen_full.paste(sheen, (0, 0))
        sheen_masked = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        sheen_masked.paste(sheen_full, (0, 0), mask)
        img.alpha_composite(sheen_masked)

    if bottom_bar_rgba is not None:
        bar_h = int(3.2 * s)
        bar = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        ImageDraw.Draw(bar).rectangle([pad, H - pad - bar_h, W - pad - 1, H - pad - 1], fill=bottom_bar_rgba)
        bar_masked = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        bar_masked.paste(bar, (0, 0), mask)
        img.alpha_composite(bar_masked)

    d = ImageDraw.Draw(img)
    if inner_rgba is not None:
        in_pad = pad + int(round((border_w + 0.8) * s))
        d.rounded_rectangle([in_pad, in_pad, W - in_pad - 1, H - in_pad - 1],
                            radius=max(2, r_px - int(border_w * s)),
                            outline=inner_rgba, width=max(1, int(1.0 * s)))
    if border_rgba is not None and border_w > 0:
        d.rounded_rectangle(box, radius=r_px, outline=border_rgba, width=max(1, int(round(border_w * s))))

    return img.resize((w, h), Image.LANCZOS)


def dock_glass_card(accent_rgba, border_rgba=None, top_rgba=(8, 19, 38, 166), bot_rgba=(4, 11, 24, 184),
                    size=64, rad=10, accent_w=3.5, left_wash_alpha=22):
    """9-slice Cosmic Glass dock/notification card (64x64, 0.25 border slices = 16 px).
    The thin left accent bar and subtle ambient tint stay cleanly inside the 16 px left border slice so
    9-slice scaling preserves razor-sharp corners and bar thickness at any card width or height."""
    s = SS
    W = H = size * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    pad = int(round(1.0 * s))
    box = [pad, pad, W - pad - 1, H - pad - 1]
    r_px = int(round(rad * s))

    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle(box, radius=r_px, fill=255)
    fill = vgrad(W, H, top_rgba, bot_rgba)
    panel = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    panel.paste(fill, (0, 0), mask)
    img.alpha_composite(panel)

    # Whisper-light top glass sheen (top 36% only, never milky over dark Space)
    sheen_h = max(1, int(H * 0.36))
    sheen = vgrad(W, sheen_h, (200, 236, 255, 11), (200, 236, 255, 0))
    sheen_full = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    sheen_full.paste(sheen, (0, 0))
    sheen_masked = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    sheen_masked.paste(sheen_full, (0, 0), mask)
    img.alpha_composite(sheen_masked)

    # Soft semantic ambient tint fading to 0 within the 16 px left slice (never stretches across center)
    ar, ag, ab, aa = accent_rgba
    if left_wash_alpha > 0:
        wash_w = int(round(15.0 * s))
        wash_row = Image.new('RGBA', (wash_w, 1))
        for x in range(wash_w):
            t = 1.0 - (x / max(1, wash_w - 1))
            a = int(round(left_wash_alpha * (t ** 1.8)))
            wash_row.putpixel((x, 0), (ar, ag, ab, a))
        wash_strip = wash_row.resize((wash_w, H), Image.NEAREST)
        wash_full = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        wash_full.paste(wash_strip, (pad, 0))
        wash_masked = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        wash_masked.paste(wash_full, (0, 0), mask)
        img.alpha_composite(wash_masked)

    # Crisp left rounded accent stripe clipped to the glass silhouette
    if accent_w > 0 and aa > 0:
        bar_full = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        bx1 = pad + int(round(accent_w * s))
        ImageDraw.Draw(bar_full).rectangle([pad, pad, bx1, H - pad - 1], fill=(ar, ag, ab, aa))
        bar_masked = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        bar_masked.paste(bar_full, (0, 0), mask)
        img.alpha_composite(bar_masked)

    d = ImageDraw.Draw(img)
    in_pad = pad + int(round(1.5 * s))
    d.rounded_rectangle([in_pad, in_pad, W - in_pad - 1, H - in_pad - 1],
                        radius=max(2, r_px - int(1.0 * s)),
                        outline=(198, 235, 255, 14), width=max(1, int(0.8 * s)))
    rim = border_rgba if border_rgba is not None else (112, 188, 246, 76)
    d.rounded_rectangle(box, radius=r_px, outline=rim, width=max(1, int(round(1.05 * s))))
    return img.resize((size, size), Image.LANCZOS)


def toast(kind):
    (ar, ag, ab), _ = TOASTS[kind]
    if kind == 'danger':
        rim = (255, 112, 118, 148)
        top = (28, 13, 22, 206)
        bot = (16, 7, 14, 220)
        wash = 30
    elif kind == 'vote':
        rim = (248, 206, 94, 138)
        top = (20, 24, 42, 202)
        bot = (11, 14, 28, 216)
        wash = 26
    else:
        rim = (116, 192, 250, 88)
        top = (8, 19, 38, 196)
        bot = (4, 11, 24, 212)
        wash = 20
    return dock_glass_card((ar, ag, ab, 236), border_rgba=rim, top_rgba=top, bot_rgba=bot,
                           size=64, rad=10, accent_w=3.5, left_wash_alpha=wash)


def toast_icon(kind, size=22):
    """Crisp frosted micro-badge icon rendered separately from the 9-slice background so it never stretches."""
    (ar, ag, ab), g = TOASTS[kind]
    s = SS
    W = H = size * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    cx = cy = size / 2.0
    r = size * 0.42
    glow = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([(cx - r - 1.2) * s, (cy - r - 1.2) * s, (cx + r + 1.2) * s, (cy + r + 1.2) * s],
                                 fill=(ar, ag, ab, 55))
    glow = glow.filter(ImageFilter.GaussianBlur(radius=1.1 * s))
    img.alpha_composite(glow)
    d = ImageDraw.Draw(img)
    d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s],
              fill=(ar, ag, ab, 64), outline=(ar, ag, ab, 215), width=max(1, int(round(1.3 * s))))
    glyph(d, g, cx, cy, r * 0.88, s, (245, 250, 255, 250))
    return img.resize((size, size), Image.LANCZOS)


def hud_dot(size=18):
    """Crisp white glowing status pip tinted dynamically via IWindow::SetShadeColor."""
    s = SS
    W = H = size * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    cx = cy = size / 2.0
    halo = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    hr = size * 0.44
    ImageDraw.Draw(halo).ellipse([(cx - hr) * s, (cy - hr) * s, (cx + hr) * s, (cy + hr) * s],
                                 fill=(255, 255, 255, 130))
    halo = halo.filter(ImageFilter.GaussianBlur(radius=1.4 * s))
    img.alpha_composite(halo)
    d = ImageDraw.Draw(img)
    r = size * 0.30
    d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s], fill=(255, 255, 255, 255))
    # Subtle bright core highlight so darker player colors (blue/purple) stay legible over dark sapphire glass
    cr = size * 0.14
    d.ellipse([(cx - cr - 0.5) * s, (cy - cr - 0.6) * s, (cx + cr - 0.5) * s, (cy + cr - 0.6) * s],
              fill=(255, 255, 255, 150))
    return img.resize((size, size), Image.LANCZOS)


def tooltip_bg(size=48):
    """9-slice Spore-style dark blue glass tooltip background (BUG-0874, StdDrawable 0.25 margins)."""
    return glass_rect(
        size, size, rad=10,
        top_rgba=(22, 42, 78, 242), bot_rgba=(11, 22, 46, 246),
        border_rgba=(135, 205, 255, 215), inner_rgba=(205, 238, 255, 68),
        sheen_alpha=24, inset=1.0, border_w=1.5)


def glass_scrim(size=256):
    """Fullscreen translucent dark cosmic vignette with a subtle sapphire nebula wash."""
    img = Image.new('RGBA', (size, size))
    px = img.load()
    cx, cy = size * 0.5, size * 0.42
    max_r = math.hypot(size * 0.55, size * 0.6)
    for y in range(size):
        for x in range(size):
            dx = (x - cx) / max_r
            dy = (y - cy) / max_r
            d = min(1.0, math.hypot(dx, dy))
            # Subtle sapphire glow near top-center, deep obsidian edges
            neb = max(0.0, 1.0 - math.hypot((x - size * 0.5) / (size * 0.55), (y - size * 0.16) / (size * 0.35))) ** 2
            r = int(round(5 + 16 * neb + 2 * (1 - d)))
            g = int(round(11 + 38 * neb + 6 * (1 - d)))
            b = int(round(24 + 78 * neb + 14 * (1 - d)))
            a = int(round(196 + 44 * (d ** 1.35)))
            px[x, y] = (r, g, b, min(244, a))
    return img


def glass_divider(w=128, h=6):
    img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    px = img.load()
    for x in range(w):
        u = abs((x / max(1, w - 1)) * 2.0 - 1.0)
        fade = max(0.0, 1.0 - u * u) ** 1.4
        # Slight gold-cyan tint near center
        gold = max(0.0, 1.0 - u * 2.4)
        r = int(round(105 + 135 * gold))
        g = int(round(196 + 20 * gold))
        b = int(round(255 - 120 * gold))
        for y in range(h):
            vy = 1.0 - abs((y + 0.5) / h * 2.0 - 1.0)
            a = int(round(180 * fade * (vy ** 1.8)))
            px[x, y] = (r, g, b, a)
    return img


def close_btn(state='n', size=36):
    s = SS
    W = H = size * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    pad = int(2 * s)
    box = [pad, pad, W - pad - 1, H - pad - 1]
    if state == 'h':
        top, bot = (165, 48, 60, 232), (108, 24, 34, 240)
        rim = (255, 148, 152, 235)
        xcol = (255, 255, 255, 255)
    elif state == 'p':
        top, bot = (118, 28, 38, 238), (78, 16, 24, 245)
        rim = (230, 110, 118, 210)
        xcol = (235, 235, 240, 240)
    else:
        top, bot = (26, 52, 92, 210), (14, 28, 54, 224)
        rim = (120, 195, 250, 170)
        xcol = (218, 236, 252, 235)
    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).ellipse(box, fill=255)
    panel = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    panel.paste(vgrad(W, H, top, bot), (0, 0), mask)
    img.alpha_composite(panel)
    d = ImageDraw.Draw(img)
    d.ellipse(box, outline=rim, width=int(1.6 * s))
    # Crisp antialiased X
    m = int(11.5 * s)
    lw = int(2.6 * s)
    d.line([(m, m), (W - m, H - m)], fill=xcol, width=lw)
    d.line([(W - m, m), (m, H - m)], fill=xcol, width=lw)
    return img.resize((size, size), Image.LANCZOS)


def pill_toggle(on, hover=False, disabled=False, w=68, h=28):
    s = SS
    W, H = w * s, h * s
    rad = (h - 3) / 2.0
    if disabled:
        top, bot = (34, 42, 56, 200), (24, 30, 42, 215)
        rim = (95, 112, 134, 130)
        knob_rgba = (125, 138, 155, 190)
        knob_right = on
    elif on:
        if hover:
            top, bot = (42, 178, 138, 240), (24, 126, 98, 246)
            rim = (145, 255, 220, 245)
        else:
            top, bot = (30, 142, 112, 228), (18, 98, 78, 238)
            rim = (102, 232, 192, 210)
        knob_rgba = (232, 255, 246, 245)
        knob_right = True
    else:
        if hover:
            top, bot = (38, 62, 98, 228), (22, 38, 66, 238)
            rim = (135, 198, 248, 215)
        else:
            top, bot = (22, 36, 62, 214), (13, 22, 42, 228)
            rim = (88, 126, 168, 165)
        knob_rgba = (158, 186, 214, 215)
        knob_right = False

    base = glass_rect(w, h, rad=rad, top_rgba=top, bot_rgba=bot, border_rgba=rim,
                      inner_rgba=(210, 240, 255, 45), sheen_alpha=24, inset=1.0, border_w=1.4)
    hi = base.resize((W, H), Image.LANCZOS)
    d = ImageDraw.Draw(hi)
    # Subtle glowing indicator pip near right (ON) or left (OFF), leaving center spacious for text
    kr = int(4.4 * s)
    kx = int((w - 11.5) * s) if knob_right else int(11.5 * s)
    ky = H // 2
    if on and not disabled:
        glow = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        ImageDraw.Draw(glow).ellipse([kx - kr * 2, ky - kr * 2, kx + kr * 2, ky + kr * 2],
                                     fill=(110, 255, 212, 95))
        glow = glow.filter(ImageFilter.GaussianBlur(radius=1.6 * s))
        hi.alpha_composite(glow)
        d = ImageDraw.Draw(hi)
    d.ellipse([kx - kr, ky - kr, kx + kr, ky + kr], fill=knob_rgba)
    return hi.resize((w, h), Image.LANCZOS)


def swatch_chip(w=36, h=22):
    """White rounded glass swatch chip tinted dynamically with IWindow::SetShadeColor."""
    return glass_rect(
        w, h, rad=6,
        top_rgba=(255, 255, 255, 250), bot_rgba=(212, 218, 228, 246),
        border_rgba=(255, 255, 255, 255), inner_rgba=(255, 255, 255, 160),
        sheen_alpha=75, inset=1.5, border_w=1.3)


def thumb_world(size=96):
    """Stylized cosmic planet emblem for 'World's own species' / default model card."""
    s = SS
    W = H = size * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    cx, cy = W / 2, H / 2
    r = size * 0.34 * s
    # Atmospheric halo
    halo = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(halo).ellipse([cx - r * 1.24, cy - r * 1.24, cx + r * 1.24, cy + r * 1.24],
                                 fill=(80, 188, 255, 90))
    halo = halo.filter(ImageFilter.GaussianBlur(radius=3.5 * s))
    img.alpha_composite(halo)
    # Planet sphere gradient
    sphere = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    sphere.paste(vgrad(W, H, (92, 206, 255, 255), (24, 72, 148, 255)), (0, 0), mask)
    # Stylized emerald/gold continents
    land = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    ld = ImageDraw.Draw(land)
    ld.ellipse([cx - r * 0.72, cy - r * 0.55, cx + r * 0.15, cy + r * 0.12], fill=(82, 212, 152, 215))
    ld.ellipse([cx + r * 0.05, cy - r * 0.1, cx + r * 0.82, cy + r * 0.58], fill=(112, 224, 142, 200))
    ld.ellipse([cx - r * 0.45, cy + r * 0.35, cx + r * 0.1, cy + r * 0.75], fill=(238, 204, 108, 175))
    land_m = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    land_m.paste(land, (0, 0), mask)
    sphere.alpha_composite(land_m)
    # Rim highlight
    d = ImageDraw.Draw(sphere)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=(175, 232, 255, 220), width=int(1.8 * s))
    img.alpha_composite(sphere)
    # Orbital ring
    ring = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    rd = ImageDraw.Draw(ring)
    rd.arc([cx - r * 1.38, cy - r * 0.42, cx + r * 1.38, cy + r * 0.42],
           start=-25, end=205, fill=(255, 218, 112, 215), width=int(2.4 * s))
    ring = ring.rotate(-18, resample=Image.BICUBIC, center=(cx, cy))
    img.alpha_composite(ring)
    return img.resize((size, size), Image.LANCZOS)


def thumb_empty(size=96):
    """Clean translucent cosmic star/dna placeholder when a creation has no PNG card."""
    s = SS
    W = H = size * s
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    cx, cy = size / 2.0, size / 2.0
    r = size * 0.30
    d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s],
              fill=(24, 48, 86, 150), outline=(110, 185, 245, 165), width=int(1.6 * s))
    glyph(d, 'star', cx, cy, r * 0.72, s, (170, 222, 255, 215))
    return img.resize((size, size), Image.LANCZOS)


def build_all():
    os.makedirs(OUT, exist_ok=True)
    assets = {}
    assets['coop_icon.png'] = coop_icon()
    assets['tooltip_bg.png'] = tooltip_bg()
    for k in TOASTS:
        assets[f'toast_{k}.png'] = toast(k)
        assets[f'toast_icon_{k}.png'] = toast_icon(k)
    assets['hud_dock_host.png'] = dock_glass_card(
        (246, 202, 86, 234), border_rgba=(118, 194, 250, 92),
        top_rgba=(8, 19, 38, 196), bot_rgba=(4, 11, 24, 212),
        size=64, rad=10, accent_w=3.5, left_wash_alpha=20)
    assets['hud_dock_guest.png'] = dock_glass_card(
        (92, 198, 255, 234), border_rgba=(118, 194, 250, 92),
        top_rgba=(8, 19, 38, 196), bot_rgba=(4, 11, 24, 212),
        size=64, rad=10, accent_w=3.5, left_wash_alpha=20)
    assets['hud_dot.png'] = hud_dot()

    # Fullscreen Cosmic Glass chrome
    assets['glass_scrim.png'] = glass_scrim(256)
    assets['glass_divider.png'] = glass_divider(128, 6)
    assets['glass_shell.png'] = glass_rect(
        96, 96, rad=18,
        top_rgba=(13, 28, 56, 228), bot_rgba=(7, 15, 32, 240),
        border_rgba=(102, 188, 255, 190), inner_rgba=(185, 232, 255, 58),
        sheen_alpha=24, inset=2.5, border_w=1.8, outer_glow_rgba=(60, 160, 255, 85))
    assets['glass_card.png'] = glass_rect(
        64, 64, rad=12,
        top_rgba=(18, 40, 76, 184), bot_rgba=(11, 24, 48, 204),
        border_rgba=(106, 188, 252, 118), inner_rgba=(195, 234, 255, 34),
        sheen_alpha=18, inset=1.5, border_w=1.2)
    assets['glass_card_gold.png'] = glass_rect(
        64, 64, rad=12,
        top_rgba=(34, 48, 76, 218), bot_rgba=(20, 28, 48, 232),
        border_rgba=(255, 212, 92, 240), inner_rgba=(255, 232, 150, 95),
        sheen_alpha=32, inset=1.5, border_w=2.0, outer_glow_rgba=(255, 198, 66, 115))
    assets['glass_card_hover.png'] = glass_rect(
        64, 64, rad=12,
        top_rgba=(26, 62, 114, 216), bot_rgba=(15, 38, 74, 230),
        border_rgba=(115, 224, 255, 235), inner_rgba=(205, 244, 255, 80),
        sheen_alpha=30, inset=1.5, border_w=1.8, outer_glow_rgba=(78, 206, 255, 105))
    assets['glass_card_locked.png'] = glass_rect(
        64, 64, rad=12,
        top_rgba=(22, 34, 56, 206), bot_rgba=(14, 22, 38, 222),
        border_rgba=(76, 106, 138, 155), inner_rgba=(138, 174, 210, 32),
        sheen_alpha=10, inset=1.5, border_w=1.3)
    assets['glass_input.png'] = glass_rect(
        48, 48, rad=9,
        top_rgba=(6, 14, 30, 232), bot_rgba=(10, 22, 44, 238),
        border_rgba=(98, 176, 244, 155), inner_rgba=(155, 214, 255, 35),
        sheen_alpha=10, inset=1.0, border_w=1.2)

    # Primary Gold CTA button (4 states) - deep burnished amber-bronze achieving >= 4.5:1 WCAG AA contrast with white text
    assets['btn_gold_n.png'] = glass_rect(
        48, 48, rad=11,
        top_rgba=(148, 86, 12, 248), bot_rgba=(106, 56, 6, 252),
        border_rgba=(250, 210, 106, 236), inner_rgba=(255, 236, 178, 72),
        sheen_alpha=20, inset=1.0, border_w=1.4)
    assets['btn_gold_h.png'] = glass_rect(
        48, 48, rad=11,
        top_rgba=(174, 106, 18, 250), bot_rgba=(126, 70, 10, 252),
        border_rgba=(255, 236, 168, 250), inner_rgba=(255, 248, 210, 100),
        sheen_alpha=30, inset=1.0, border_w=1.6, outer_glow_rgba=(255, 198, 76, 118))
    assets['btn_gold_p.png'] = glass_rect(
        48, 48, rad=11,
        top_rgba=(148, 88, 12, 244), bot_rgba=(104, 58, 6, 248),
        border_rgba=(232, 186, 88, 215), inner_rgba=(255, 222, 145, 45),
        sheen_alpha=18, inset=1.0, border_w=1.4)
    assets['btn_gold_d.png'] = glass_rect(
        48, 48, rad=11,
        top_rgba=(58, 66, 82, 195), bot_rgba=(40, 46, 60, 210),
        border_rgba=(108, 120, 140, 125), inner_rgba=(160, 175, 195, 28),
        sheen_alpha=14, inset=1.0, border_w=1.2)

    # Secondary Cosmic Cyan-Blue button (4 states)
    assets['btn_blue_n.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(28, 68, 124, 220), bot_rgba=(16, 40, 78, 234),
        border_rgba=(108, 192, 255, 180), inner_rgba=(190, 232, 255, 60),
        sheen_alpha=34, inset=1.0, border_w=1.3)
    assets['btn_blue_h.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(44, 106, 182, 238), bot_rgba=(24, 66, 124, 244),
        border_rgba=(152, 230, 255, 245), inner_rgba=(220, 246, 255, 105),
        sheen_alpha=52, inset=1.0, border_w=1.6, outer_glow_rgba=(84, 206, 255, 115))
    assets['btn_blue_p.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(18, 46, 88, 236), bot_rgba=(12, 30, 62, 244),
        border_rgba=(104, 184, 244, 195), inner_rgba=(165, 218, 255, 38),
        sheen_alpha=14, inset=1.0, border_w=1.3)
    assets['btn_blue_d.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(32, 42, 60, 180), bot_rgba=(22, 30, 44, 196),
        border_rgba=(84, 102, 128, 110), inner_rgba=(140, 160, 186, 22),
        sheen_alpha=10, inset=1.0, border_w=1.1)

    # Danger Ruby-Coral button (4 states)
    assets['btn_red_n.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(132, 38, 52, 226), bot_rgba=(84, 20, 32, 238),
        border_rgba=(242, 120, 128, 195), inner_rgba=(255, 195, 198, 65),
        sheen_alpha=32, inset=1.0, border_w=1.3)
    assets['btn_red_h.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(178, 52, 68, 242), bot_rgba=(118, 28, 42, 248),
        border_rgba=(255, 165, 168, 245), inner_rgba=(255, 220, 222, 105),
        sheen_alpha=48, inset=1.0, border_w=1.6, outer_glow_rgba=(255, 92, 108, 115))
    assets['btn_red_p.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(94, 24, 34, 240), bot_rgba=(62, 14, 22, 248),
        border_rgba=(215, 105, 112, 200), inner_rgba=(255, 175, 178, 36),
        sheen_alpha=14, inset=1.0, border_w=1.3)
    assets['btn_red_d.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(56, 36, 42, 180), bot_rgba=(40, 24, 30, 196),
        border_rgba=(118, 86, 92, 110), inner_rgba=(160, 128, 134, 20),
        sheen_alpha=10, inset=1.0, border_w=1.1)

    # Header navigation tabs
    assets['tab_on.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(36, 86, 152, 236), bot_rgba=(20, 52, 98, 244),
        border_rgba=(138, 220, 255, 232), inner_rgba=(215, 244, 255, 90),
        sheen_alpha=46, inset=1.0, border_w=1.5, bottom_bar_rgba=(255, 210, 92, 250))
    assets['tab_off_n.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(16, 34, 66, 155), bot_rgba=(11, 24, 48, 175),
        border_rgba=(92, 158, 224, 95), inner_rgba=(170, 214, 255, 25),
        sheen_alpha=14, inset=1.0, border_w=1.1)
    assets['tab_off_h.png'] = glass_rect(
        48, 48, rad=10,
        top_rgba=(28, 66, 118, 210), bot_rgba=(18, 44, 84, 224),
        border_rgba=(126, 208, 255, 200), inner_rgba=(205, 240, 255, 62),
        sheen_alpha=32, inset=1.0, border_w=1.3)

    # Pill toggle switches (68x28)
    assets['toggle_on_n.png'] = pill_toggle(True, False, False)
    assets['toggle_on_h.png'] = pill_toggle(True, True, False)
    assets['toggle_off_n.png'] = pill_toggle(False, False, False)
    assets['toggle_off_h.png'] = pill_toggle(False, True, False)
    assets['toggle_dis.png'] = pill_toggle(False, False, True)

    # Close button, swatch chip, creation placeholders
    assets['btn_close_n.png'] = close_btn('n')
    assets['btn_close_h.png'] = close_btn('h')
    assets['btn_close_p.png'] = close_btn('p')
    assets['swatch_chip.png'] = swatch_chip()
    assets['thumb_world.png'] = thumb_world()
    assets['thumb_empty.png'] = thumb_empty()

    for name, im in assets.items():
        p = os.path.join(OUT, name)
        im.save(p, optimize=True)
        print('wrote', p)


if __name__ == '__main__':
    build_all()
