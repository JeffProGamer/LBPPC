# SPDX-License-Identifier: GPL-3.0-or-later
"""LBP3 Reimagined: the launcher's copy of the game's top-left version badge (gpu/shim/lbp3_reimagined.cpp): a
stitched cardboard cut-out with a chunky ink outline and a hard drop shadow, a Popit pod medallion (Popit.TTF 'A',
Sackboy), and v1.28 squashing away for v1.30 + a REIMAGINED stamp, on the same damped springs as the game's.

Only what is shown changes: the game and its servers keep version 1.28 (Refresh and shadNet expect it).

Fonts: Core Bandi Face.TTF (the lettering) and Popit.TTF, looked for in LBPPC_REIMAGINED_FONTS, ./fonts next to the
launcher, then the workspace's Fonts/LittleBigPlanet (E:/LBP3 REIMAGINED/Fonts/LittleBigPlanet). Without them the
launcher's Fredoka and a drawn pod are used.
"""
import math
import os
from pathlib import Path
import sys

from PIL import Image, ImageDraw, ImageFont

GAME_VERSION, SHOWN_VERSION, EDITION = 'v1.28', 'v1.30', 'REIMAGINED'
TITLE = 'LBP3 Reimagined'

INK = (43, 29, 16, 255)
CARD = (217, 183, 126, 255)
CARD_DARK = (203, 167, 110, 255)  # card shaded toward its lower half (opaque: PIL does not blend fills)
PAPER = (251, 246, 234, 255)
ORANGE = (243, 154, 43, 255)
ORANGE_LIGHT = (255, 182, 84, 255)
ORANGE_DARK = (200, 111, 14, 255)
RED = (216, 69, 47, 255)
RED_DEEP = (140, 36, 20, 255)
SHADOW = (0, 0, 0, 160)

# The game's timeline (seconds): the flip, the stamp. The launcher's badge stays after its intro.
FLIP_AT, STAMP_AT = 1.35, 1.75
FRAME_MS = 33
SS = 2  # supersampling


def _here():
    return Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))


def font_folders():
    folders = []
    if os.environ.get('LBPPC_REIMAGINED_FONTS'):
        folders.append(Path(os.environ['LBPPC_REIMAGINED_FONTS']))
    here = _here()
    exe = Path(sys.executable).resolve().parent if getattr(sys, 'frozen', False) else here.parent
    folders += [exe / 'fonts', here / 'fonts', Path('fonts'), exe.parent / 'Fonts' / 'LittleBigPlanet',
                here.parent.parent / 'Fonts' / 'LittleBigPlanet', Path('E:/LBP3 REIMAGINED/Fonts/LittleBigPlanet')]
    return folders


def find_font(name):
    for folder in font_folders():
        path = folder / name
        if path.is_file():
            return path
    return None


def _font(name, size, fallback='Fredoka.ttf'):
    path = find_font(name) or (_here() / 'fonts' / fallback)
    try:
        return ImageFont.truetype(str(path), size)
    except OSError:
        return ImageFont.load_default()


class Spring:
    """x'' = -k (x - target) - c x', stepped at 240 Hz (as the game's)."""

    def __init__(self, x=0.0, target=0.0, stiffness=260.0, damping=14.0):
        self.x, self.v, self.target, self.k, self.c = x, 0.0, target, stiffness, damping

    def step(self, dt):
        self.v += (-self.k * (self.x - self.target) - self.c * self.v) * dt
        self.x += self.v * dt


class BadgeAnimation:
    """The springs and the timeline; frame() draws the badge as it stands."""

    def __init__(self):
        self.time = 0.0
        self.flipped = self.stamped = False
        self.scale = Spring(0.0, 1.0, 210.0, 11.0)
        self.scale.v = 2.0
        self.tilt = Spring(-0.10, -0.035, 170.0, 8.0)
        self.tilt.v = 1.6
        self.old_text = Spring(1.0, 1.0, 320.0, 18.0)
        self.new_text = Spring(0.0, 0.0, 300.0, 12.0)
        self.stamp = Spring(0.0, 0.0, 380.0, 15.0)
        self.spin = Spring(0.0, 0.0, 120.0, 9.0)

    def advance(self, dt):
        self.time += dt
        if not self.flipped and self.time >= FLIP_AT:
            self.flipped = True
            self.old_text.target, self.old_text.v = 0.0, -3.0
            self.new_text.target, self.new_text.v = 1.0, 6.0
            self.spin.target = 2 * math.pi
            self.tilt.v -= 1.4
            self.scale.v += 1.4
        if not self.stamped and self.time >= STAMP_AT:
            self.stamped = True
            self.stamp.target, self.stamp.v = 1.0, 9.0
            self.tilt.v += 1.1
            self.scale.v -= 1.6
        steps = max(1, int(round(dt * 240)))
        for _ in range(steps):
            for spring in (self.scale, self.tilt, self.old_text, self.new_text, self.stamp, self.spin):
                spring.step(dt / steps)

    def settled(self):
        return self.stamped and all(abs(s.v) < 0.02 and abs(s.x - s.target) < 0.004 for s in
                                    (self.scale, self.tilt, self.new_text, self.stamp, self.spin))


class BadgeArt:
    """The badge's pieces, drawn once at a logical size (w x h), supersampled."""

    def __init__(self, w=300, h=84):
        self.w, self.h = w, h
        W, H = w * SS, h * SS
        self.letters = _font('Core Bandi Face.TTF', int(h * 0.42 * SS))
        self.stamp_font = _font('Core Bandi Face.TTF', int(h * 0.20 * SS))
        self.icons_path = find_font('Popit.TTF')
        self.icons = ImageFont.truetype(str(self.icons_path), int(h * 0.92 * SS)) if self.icons_path else None
        self.card = self._card(W, H)
        self.version = {text: self._ink_text(text, self.letters, fill) for text, fill in
                        ((GAME_VERSION, PAPER), (SHOWN_VERSION, ORANGE_LIGHT))}
        self.stamp_img = self._stamp()
        self.medal = self._medal(int(H * 0.72))

    @staticmethod
    def _ink_text(text, font, fill, stroke=3 * SS, shadow=(3 * SS, 4 * SS)):
        box = ImageDraw.Draw(Image.new('RGBA', (1, 1))).textbbox((0, 0), text, font=font, stroke_width=stroke)
        w, h = box[2] - box[0] + shadow[0] + 4, box[3] - box[1] + shadow[1] + 4
        img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        origin = (-box[0] + 2, -box[1] + 2)
        d.text((origin[0] + shadow[0], origin[1] + shadow[1]), text, font=font, fill=SHADOW, stroke_width=stroke,
               stroke_fill=SHADOW)
        d.text(origin, text, font=font, fill=fill, stroke_width=stroke, stroke_fill=INK)
        return img

    def _card(self, W, H):
        pad = 10 * SS
        img = Image.new('RGBA', (W + pad, H + pad), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        r = 16 * SS
        d.rounded_rectangle((6 * SS, 7 * SS, W + 6 * SS - 1, H + 7 * SS - 1), r, fill=SHADOW)  # hard drop shadow
        d.rounded_rectangle((0, 0, W - 1, H - 1), r, fill=INK)                                 # chunky ink outline
        o = 4 * SS
        d.rounded_rectangle((o, o, W - 1 - o, H - 1 - o), r - o, fill=CARD)
        d.rounded_rectangle((o + 2, H * 0.55, W - 1 - o - 2, H - 1 - o), r - o, fill=CARD_DARK)
        # cardboard fibres, the same every time
        rng = 1130
        for _ in range(int(W * H / (9 * SS) ** 2)):
            rng = (rng * 1103515245 + 12345) & 0x7FFFFFFF
            x, y = o + rng % (W - 2 * o), o + (rng >> 8) % (H - 2 * o)
            d.point((x, y), fill=(255, 240, 210, 90) if rng & 1 else (120, 90, 50, 90))
        # dashed stitches just inside the edge
        inset = 7 * SS
        left, top, right, bottom = inset, inset, W - 1 - inset, H - 1 - inset
        dash, gap = 7 * SS, 5 * SS
        for (x0, y0, x1, y1) in ((left + r // 2, top, right - r // 2, top), (left + r // 2, bottom, right - r // 2, bottom),
                                 (left, top + r // 2, left, bottom - r // 2), (right, top + r // 2, right, bottom - r // 2)):
            length = math.hypot(x1 - x0, y1 - y0)
            n = 0.0
            while n < length:
                a, b = n / length, min(n + dash, length) / length
                d.line((x0 + (x1 - x0) * a, y0 + (y1 - y0) * a, x0 + (x1 - x0) * b, y0 + (y1 - y0) * b), fill=PAPER,
                       width=int(2.2 * SS))
                n += dash + gap
        return img

    def _medal(self, size):
        img = Image.new('RGBA', (size + 10 * SS, size + 10 * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        c, r = size / 2, size / 2 - 4 * SS
        d.ellipse((c - r - 3.5 * SS + 4 * SS, c - r - 3.5 * SS + 5 * SS, c + r + 3.5 * SS + 4 * SS,
                   c + r + 3.5 * SS + 5 * SS), fill=SHADOW)
        d.ellipse((c - r - 3.5 * SS, c - r - 3.5 * SS, c + r + 3.5 * SS, c + r + 3.5 * SS), fill=INK)
        d.ellipse((c - r, c - r, c + r, c + r), fill=ORANGE)
        d.ellipse((c - r * 0.86, c - r * 0.86 + r * 0.18, c + r * 0.86, c + r * 0.86 + r * 0.18), fill=ORANGE_DARK)
        d.ellipse((c - r * 0.8, c - r * 0.85, c + r * 0.8, c + r * 0.75), fill=ORANGE_LIGHT)
        for i in range(18):
            a0 = i * 2 * math.pi / 18
            a1 = a0 + math.pi / 30
            rr = r - 4 * SS
            d.line((c + math.cos(a0) * rr, c + math.sin(a0) * rr, c + math.cos(a1) * rr, c + math.sin(a1) * rr),
                   fill=PAPER, width=2 * SS)
        if self.icons:
            d.text((c, c + r * 0.04), 'A', font=self.icons, fill=PAPER, anchor='mm', stroke_width=int(2.2 * SS),
                   stroke_fill=INK)
        else:
            hr = r * 0.55
            d.ellipse((c - hr, c - hr, c + hr, c + hr), fill=CARD[:3], outline=INK, width=int(2.5 * SS))
            for side in (-1, 1):
                ex = c + side * r * 0.18
                d.ellipse((ex - r * 0.09, c - r * 0.17, ex + r * 0.09, c + r * 0.01), fill=INK)
            d.arc((c - r * 0.26, c - r * 0.21, c + r * 0.26, c + r * 0.31), 36, 144, fill=INK, width=int(2.5 * SS))
        return img

    def _stamp(self):
        text = self._ink_text(EDITION, self.stamp_font, PAPER, stroke=2 * SS, shadow=(0, 0))
        w, h = text.width + 22 * SS, text.height + 12 * SS
        img = Image.new('RGBA', (w + 8 * SS, h + 8 * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle((4 * SS, 5 * SS, w + 4 * SS, h + 5 * SS), 7 * SS, fill=SHADOW)
        d.rounded_rectangle((0, 0, w, h), 7 * SS, fill=INK)
        d.rounded_rectangle((3 * SS, 3 * SS, w - 3 * SS, h - 3 * SS), 5 * SS, fill=RED)
        img.alpha_composite(text, ((w - text.width) // 2, (h - text.height) // 2))
        return img.rotate(3.4, resample=Image.BICUBIC, expand=True)

    def frame(self, anim):
        """The badge as `anim` stands, on a transparent canvas a little larger than the badge (logical pixels)."""
        W, H = self.w * SS, self.h * SS
        img = self.card.copy()
        # the medallion, turning
        medal = self.medal.rotate(-math.degrees(math.sin(anim.spin.x)) * 0.35, resample=Image.BICUBIC)  # upright at rest
        my = (H - medal.height) // 2 + 3 * SS
        img.alpha_composite(medal, (8 * SS, my))
        text_left = 8 * SS + medal.width + 4 * SS
        text_w = W - 14 * SS - text_left
        cx, cy = text_left + text_w // 2, int(H * 0.36)

        def put(piece, sx, sy, x, y):
            if sx <= 0.02 or sy <= 0.02:
                return
            p = piece.resize((max(1, int(piece.width * sx)), max(1, int(piece.height * sy))), Image.BICUBIC)
            img.alpha_composite(p, (int(x - p.width / 2), int(y - p.height / 2)))

        old = max(anim.old_text.x, 0.0)
        put(self.version[GAME_VERSION], old, 1.0 + (1.0 - min(old, 1.0)) * 0.25, cx, cy)
        new = anim.new_text.x
        put(self.version[SHOWN_VERSION], new, 2.0 - min(new, 1.3), cx, cy)
        st = anim.stamp.x
        if st > 0.02:
            drop = 1.0 + max(0.0, 1.0 - st) * 1.6
            put(self.stamp_img, drop, drop, cx, int(H * 0.76))
        # the whole card springs from its top-left corner and wobbles
        s = max(anim.scale.x, 0.0)
        out = Image.new('RGBA', (int((self.w + 60) * SS), int((self.h + 60) * SS)), (0, 0, 0, 0))
        if s > 0.02:
            scaled = img.resize((max(1, int(img.width * s)), max(1, int(img.height * s))), Image.BICUBIC)
            turned = scaled.rotate(-math.degrees(anim.tilt.x), resample=Image.BICUBIC, expand=True,
                                   center=(0, 0))
            turned = turned.crop((0, 0, min(turned.width, out.width - 12 * SS),
                                  min(turned.height, out.height - 12 * SS)))
            out.alpha_composite(turned, (12 * SS, 12 * SS))
        return out.resize((out.width // SS, out.height // SS), Image.LANCZOS)


class BadgePreview:
    """Plays the badge on a launcher Scene (Scene.image) at (x, y); stays on its last frame afterwards."""

    KEY = 'reimagined:badge'

    def __init__(self, scene, x, y, w=300, h=84):
        self.scene, self.x, self.y = scene, x, y
        self.art = None
        self.size = (w, h)
        self.anim = None
        self.after_id = None
        self.item = None

    def play(self):
        if self.art is None:
            self.art = BadgeArt(*self.size)
        if self.after_id:
            self.scene.after_cancel(self.after_id)
        self.anim = BadgeAnimation()
        self._tick()

    def hide(self):
        if self.after_id:
            self.scene.after_cancel(self.after_id)
            self.after_id = None
        if self.item:
            self.scene.itemconfigure(self.item, state='hidden')

    def _tick(self):
        self.anim.advance(FRAME_MS / 1000.0)
        self.item = self.scene.image(self.KEY, self.art.frame(self.anim), self.x - 12, self.y - 12)
        self.scene.itemconfigure(self.item, state='normal')
        self.scene.tag_raise(self.item)
        self.after_id = None if self.anim.settled() and self.anim.time > 3.0 else \
            self.scene.after(FRAME_MS, self._tick)


if __name__ == '__main__':  # python launcher/reimagined_badge.py <out.png>: the settled badge, for a look
    anim = BadgeAnimation()
    for _ in range(int(4.0 / (FRAME_MS / 1000))):
        anim.advance(FRAME_MS / 1000)
    BadgeArt().frame(anim).save(sys.argv[1] if len(sys.argv) > 1 else 'badge.png')
