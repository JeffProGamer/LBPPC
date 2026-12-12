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
import random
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

# The game's timeline (seconds; gpu/shim/lbp3_reimagined.cpp): the card drops in and swings, the medallion pops in, a
# scribble crosses out v1.28, v1.30 springs in, the sticker is slapped on and REIMAGINED stamped one letter at a time;
# at rest the frame fades and the words stay, see-through.
MEDAL_AT = 0.55
SCRIBBLE_AT, SCRIBBLE_TIME = 1.15, 0.35
FLIP_AT, NEW_AT = 1.65, 1.80
STICKER_AT = 2.25
LETTER_AT, LETTER_GAP = 2.40, 0.06
SHINE_AT, SHINE_TIME = 3.30, 0.7
REST_AT = 6.0
REST_SCALE, REST_TEXT_ALPHA = 0.82, 0.7  # the game's words rest at 0.55; the launcher's banner is darker
CARD_W, CARD_H = 360.0, 112.0  # the game's card units (1080p pixels)
MEDAL_R = CARD_H * 0.36
TEXT_LEFT = 14.0 + 2.0 * MEDAL_R + 14.0
TEXT_MID = TEXT_LEFT + (CARD_W - 14.0 - TEXT_LEFT) * 0.5
VERSION_Y, STICKER_Y = CARD_H * 0.34, CARD_H * 0.76
STICKER_TILT = -0.06
FRAME_MS = 33
SS = 2  # supersampling


def back_out(p):
    c1 = 1.70158
    q = p - 1.0
    return 1.0 + (c1 + 1.0) * q * q * q + c1 * q * q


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

    def quiet(self):
        return abs(self.v) < 0.02 and abs(self.x - self.target) < 0.004


class BadgeAnimation:
    """The game's springs, timeline and particles (gpu/shim/lbp3_reimagined.cpp Timeline / Step)."""

    def __init__(self):
        self.time = 0.0
        self.landed = self.medal_done = self.flipped = self.new_done = self.sticker_done = False
        self.letters_done = 0
        self.scribble = 0.0
        self.shine = -1.0
        self.drop = Spring(-230.0, 0.0, 170.0, 10.0)
        self.swing = Spring(0.34, -0.03, 95.0, 5.5)
        self.squash_x = Spring(1.0, 1.0, 420.0, 16.0)
        self.squash_y = Spring(1.0, 1.0, 420.0, 16.0)
        self.medal = Spring(0.0, 0.0, 260.0, 12.0)
        self.spin = Spring(0.0, 0.0, 110.0, 8.0)
        self.old_text = Spring(1.0, 1.0, 320.0, 18.0)
        self.new_text = Spring(0.0, 0.0, 300.0, 12.0)
        self.sticker = Spring(0.0, 0.0, 380.0, 15.0)
        self.letters = [Spring(0.0, 0.0, 520.0, 17.0) for _ in EDITION]
        self.rest = Spring(0.0, 0.0, 60.0, 11.0)
        self.parts = []  # [kind, x, y, vx, vy, life, max, size, turn]: 0 dust, 1 sparkle, 2 bubble
        self.rng = random.Random(0x5eed)

    def springs(self):
        return [self.drop, self.swing, self.squash_x, self.squash_y, self.medal, self.spin, self.old_text,
                self.new_text, self.sticker, self.rest, *self.letters]

    def add(self, kind, x, y, vx, vy, life, size):
        self.parts.append([kind, x, y, vx, vy, life, life, size, self.rng.uniform(-6, 6)])

    def timeline(self):
        t, r = self.time, self.rng.uniform
        if not self.landed and self.drop.x > -3.0 and self.drop.v > 0.0:
            self.landed = True
            self.squash_y.v -= 5.5
            self.squash_x.v += 3.8
            self.swing.v -= 0.9
            for _ in range(16):
                self.add(0, r(10, CARD_W - 10), CARD_H - 4, r(-160, 160), r(-170, -40), r(0.45, 0.9), r(3, 7))
        if not self.medal_done and t >= MEDAL_AT:
            self.medal_done = True
            self.medal.target, self.medal.v = 1.0, 9.0
            self.spin.target, self.spin.v = 2 * math.pi, 4.0
        self.scribble = min(max((t - SCRIBBLE_AT) / SCRIBBLE_TIME, 0.0), 1.0)
        if not self.flipped and t >= FLIP_AT:
            self.flipped = True
            self.old_text.target, self.old_text.v = 0.0, -3.0
            self.swing.v -= 0.5
        if not self.new_done and t >= NEW_AT:
            self.new_done = True
            self.new_text.target, self.new_text.v = 1.0, 7.0
            self.squash_y.v += 2.5
            self.squash_x.v -= 1.5
            for i in range(12):
                a, speed = i * 2 * math.pi / 12 + r(-0.2, 0.2), r(90, 190)
                self.add(1, TEXT_MID, VERSION_Y, math.cos(a) * speed, math.sin(a) * speed, r(0.5, 0.9), r(6, 12))
            for _ in range(8):
                self.add(2, r(TEXT_LEFT, CARD_W - 10), r(30, CARD_H - 10), r(-20, 20), r(-95, -50), r(1.2, 2.2),
                         r(6, 13))
        if not self.sticker_done and t >= STICKER_AT:
            self.sticker_done = True
            self.sticker.target, self.sticker.v = 1.0, 8.0
        while self.letters_done < len(EDITION) and t >= LETTER_AT + self.letters_done * LETTER_GAP:
            letter = self.letters[self.letters_done]
            letter.target, letter.v = 1.0, 10.0
            self.swing.v += 0.12 if self.letters_done % 2 else -0.12
            self.letters_done += 1
            if self.letters_done == len(EDITION):
                self.squash_y.v -= 3.0
                self.squash_x.v += 2.0
                for _ in range(6):
                    self.add(1, TEXT_MID + r(-80, 80), STICKER_Y + r(-14, 14), r(-60, 60), r(-90, -20), r(0.4, 0.7),
                             r(5, 9))
        if self.shine < 0 and SHINE_AT <= t < SHINE_AT + SHINE_TIME:
            self.shine = 0.0
        if t >= REST_AT and self.rest.target == 0.0:
            self.rest.target, self.rest.v = 1.0, 1.5
            self.swing.v += 0.4

    def advance(self, dt):
        self.time += dt
        self.timeline()
        steps = max(1, int(round(dt * 240)))
        h = dt / steps
        for _ in range(steps):
            for spring in self.springs():
                spring.step(h)
        if self.shine >= 0:
            self.shine += dt / SHINE_TIME
            if self.shine > 1.0:
                self.shine = -2.0  # once in the launcher
        alive = []
        for p in self.parts:
            kind = p[0]
            p[5] -= dt
            if p[5] <= 0:
                continue
            if kind == 0:
                p[4] += 650 * dt
                p[3] *= 1 - 1.5 * dt
            elif kind == 1:
                p[3] *= 1 - 4 * dt
                p[4] *= 1 - 4 * dt
            else:
                p[3] = math.sin(p[5] * 5 + p[8]) * 18
            p[1] += p[3] * dt
            p[2] += p[4] * dt
            alive.append(p)
        self.parts = alive

    def settled(self):
        return self.time > REST_AT + 1.5 and not self.parts and all(s.quiet() for s in self.springs())


def _compose(dst, src, x, y):
    """alpha_composite at (x, y), which may lie partly outside dst (paste with a mask would darken the colours)."""
    left, top = max(0, -x), max(0, -y)
    right, bottom = min(src.width, dst.width - x), min(src.height, dst.height - y)
    if right > left and bottom > top:
        dst.alpha_composite(src.crop((left, top, right, bottom)), (x + left, y + top))


def _fade(img, alpha):
    if alpha >= 0.999:
        return img
    img = img.copy()
    img.putalpha(img.getchannel('A').point(lambda v: int(v * max(alpha, 0.0))))
    return img


class BadgeArt:
    """The badge's pieces, drawn once at a logical height h (the game's card is 360 x 112), supersampled."""

    def __init__(self, w=270, h=84):
        self.w, self.h = w, h
        self.u = h * SS / CARD_H  # supersampled pixels per card unit
        u = self.u
        self.letters = _font('Core Bandi Face.TTF', int(46 * u))
        self.stamp_font = _font('Core Bandi Face.TTF', int(22 * u))
        self.icons_path = find_font('Popit.TTF')
        self.icons = ImageFont.truetype(str(self.icons_path), int(MEDAL_R * 2.3 * u)) if self.icons_path else None
        self.card = self._card(int(CARD_W * u), int(CARD_H * u))
        self.medal = self._medal(int(MEDAL_R * 2 * u))
        self.version = {text: self._ink_text(text, self.letters, fill, int(3 * u), (int(3 * u), int(4 * u))) for
                        text, fill in ((GAME_VERSION, PAPER), (SHOWN_VERSION, ORANGE_LIGHT))}
        self.glyphs = [self._ink_text(c, self.stamp_font, PAPER, int(2 * u), (0, 0), RED_DEEP) for c in EDITION]
        box = ImageDraw.Draw(Image.new('RGBA', (1, 1))).textbbox((0, 0), EDITION, font=self.stamp_font)
        self.edition_w = box[2] - box[0]
        self.sticker_img = self._sticker(int(self.edition_w + 30 * u), int(34 * u))

    @staticmethod
    def _ink_text(text, font, fill, stroke, shadow, ink=INK):
        box = ImageDraw.Draw(Image.new('RGBA', (1, 1))).textbbox((0, 0), text, font=font, stroke_width=stroke)
        w, h = box[2] - box[0] + shadow[0] + 4, box[3] - box[1] + shadow[1] + 4
        img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        origin = (-box[0] + 2, -box[1] + 2)
        if shadow != (0, 0):
            d.text((origin[0] + shadow[0], origin[1] + shadow[1]), text, font=font, fill=SHADOW, stroke_width=stroke,
                   stroke_fill=SHADOW)
        d.text(origin, text, font=font, fill=fill, stroke_width=stroke, stroke_fill=ink)
        return img

    def _card(self, W, H):
        u = self.u
        img = Image.new('RGBA', (W + int(8 * u), H + int(9 * u)), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        r = int(16 * u)
        d.rounded_rectangle((6 * u, 7 * u, W + 6 * u - 1, H + 7 * u - 1), r, fill=SHADOW)  # hard drop shadow
        d.rounded_rectangle((0, 0, W - 1, H - 1), r, fill=INK)                          # chunky ink outline
        o = int(4 * u)
        d.rounded_rectangle((o, o, W - 1 - o, H - 1 - o), r - o, fill=CARD)
        d.rounded_rectangle((o + 2, H * 0.55, W - 1 - o - 2, H - 1 - o), r - o, fill=CARD_DARK)
        rng = 1130
        for _ in range(int(W * H / (9 * u) ** 2)):
            rng = (rng * 1103515245 + 12345) & 0x7FFFFFFF
            x, y = o + rng % (W - 2 * o), o + (rng >> 8) % (H - 2 * o)
            d.point((x, y), fill=(255, 240, 210, 90) if rng & 1 else (120, 90, 50, 90))
        self._stitches(d, 0, 0, W, H, r, 7 * u, 7 * u, 5 * u, PAPER, 2.2 * u)
        return img

    @staticmethod
    def _stitches(d, x0, y0, W, H, r, inset, dash, gap, colour, width):
        left, top, right, bottom = x0 + inset, y0 + inset, x0 + W - 1 - inset, y0 + H - 1 - inset
        for (ax, ay, bx, by) in ((left + r / 2, top, right - r / 2, top), (left + r / 2, bottom, right - r / 2, bottom),
                                 (left, top + r / 2, left, bottom - r / 2), (right, top + r / 2, right, bottom - r / 2)):
            length = math.hypot(bx - ax, by - ay)
            n = 0.0
            while length > 0 and n < length:
                a, b = n / length, min(n + dash, length) / length
                d.line((ax + (bx - ax) * a, ay + (by - ay) * a, ax + (bx - ax) * b, ay + (by - ay) * b), fill=colour,
                       width=max(1, int(width)))
                n += dash + gap

    def _medal(self, size):
        u = self.u
        pad = int(10 * u)
        img = Image.new('RGBA', (size + 2 * pad, size + 2 * pad), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        c, r = size / 2 + pad, size / 2
        e = 3.5 * u
        d.ellipse((c - r - e + 4 * u, c - r - e + 5 * u, c + r + e + 4 * u, c + r + e + 5 * u), fill=SHADOW)
        d.ellipse((c - r - e, c - r - e, c + r + e, c + r + e), fill=INK)
        d.ellipse((c - r, c - r, c + r, c + r), fill=ORANGE)
        d.ellipse((c - r * 0.86, c - r * 0.86 + r * 0.18, c + r * 0.86, c + r * 0.86 + r * 0.18), fill=ORANGE_DARK)
        d.ellipse((c - r * 0.8, c - r * 0.85, c + r * 0.8, c + r * 0.75), fill=ORANGE_LIGHT)
        for i in range(18):
            a0 = i * 2 * math.pi / 18
            a1 = a0 + math.pi / 30
            rr = r - 4 * u
            d.line((c + math.cos(a0) * rr, c + math.sin(a0) * rr, c + math.cos(a1) * rr, c + math.sin(a1) * rr),
                   fill=PAPER, width=max(1, int(2 * u)))
        if self.icons:
            d.text((c, c + r * 0.04), 'A', font=self.icons, fill=PAPER, anchor='mm', stroke_width=int(2.2 * u),
                   stroke_fill=INK)
        else:
            hr = r * 0.55
            d.ellipse((c - hr, c - hr, c + hr, c + hr), fill=CARD[:3], outline=INK, width=int(2.5 * u))
            for side in (-1, 1):
                ex = c + side * r * 0.18
                d.ellipse((ex - r * 0.09, c - r * 0.17, ex + r * 0.09, c + r * 0.01), fill=INK)
            d.arc((c - r * 0.26, c - r * 0.21, c + r * 0.26, c + r * 0.31), 36, 144, fill=INK, width=int(2.5 * u))
        return img

    def _sticker(self, w, h):
        u = self.u
        pad = int(8 * u)
        img = Image.new('RGBA', (w + 2 * pad, h + 2 * pad), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle((pad + 4 * u, pad + 5 * u, pad + w + 4 * u, pad + h + 5 * u), 7 * u, fill=SHADOW)
        d.rounded_rectangle((pad - 3 * u, pad - 3 * u, pad + w + 3 * u, pad + h + 3 * u), 9 * u, fill=INK)
        d.rounded_rectangle((pad, pad, pad + w, pad + h), 7 * u, fill=RED)
        self._stitches(d, pad, pad, w, h, 7 * u, 4 * u, 5 * u, 4 * u, (255, 220, 200, 255), 1.5 * u)
        return img.rotate(-math.degrees(STICKER_TILT), resample=Image.BICUBIC, expand=True)

    @staticmethod
    def _put(canvas, piece, sx, sy, x, y, turn=0.0, alpha=1.0):
        """`piece` scaled by sx / sy, turned (radians) and faded, centred on (x, y)."""
        if sx <= 0.02 or sy <= 0.02 or alpha <= 0.01:
            return
        p = piece.resize((max(1, int(piece.width * sx)), max(1, int(piece.height * sy))), Image.BICUBIC)
        if turn:
            p = p.rotate(-math.degrees(turn), resample=Image.BICUBIC, expand=True)
        p = _fade(p, alpha)
        canvas.alpha_composite(p, (int(x - p.width / 2), int(y - p.height / 2)))

    def frame(self, a):
        """The badge as animation `a` stands, on a transparent canvas a little larger than it (logical pixels)."""
        u, P = self.u, int(40 * self.u)  # P: room around the card for particles and the swing
        CW, CH = int(CARD_W * u), int(CARD_H * u)
        C = Image.new('RGBA', (CW + 2 * P, CH + 2 * P), (0, 0, 0, 0))
        settled = min(max(a.rest.x, 0.0), 1.0)
        frame_alpha, words_alpha = 1.0 - settled, 1.0 - (1.0 - REST_TEXT_ALPHA) * settled
        at = lambda x, y: (P + x * u, P + y * u)  # noqa: E731
        if frame_alpha > 0.01:
            card = self.card
            if a.shine >= 0:  # a slanted light band over the card, inside its outline
                card = card.copy()
                band = Image.new('RGBA', card.size, (0, 0, 0, 0))
                x = -60 * u + (card.width + 120 * u) * a.shine
                ImageDraw.Draw(band).polygon(
                    [(x - 13 * u + 34 * u, 0), (x + 13 * u + 34 * u, 0), (x + 13 * u - 34 * u, CH), (x - 13 * u - 34 * u, CH)],
                    fill=(255, 250, 230, int(85 * math.sin(math.pi * a.shine))))
                band.putalpha(Image.composite(band.getchannel('A'), Image.new('L', card.size, 0),
                                              card.getchannel('A').point(lambda v: 255 if v > 200 else 0)))
                card.alpha_composite(band)
            C.alpha_composite(_fade(card, frame_alpha), (P, P))
            if a.medal.x > 0.02:
                turn = math.sin(a.spin.x) * 0.35 + math.sin(a.time * 2.2) * 0.10
                self._put(C, self.medal, a.medal.x, a.medal.x, *at(14 + MEDAL_R, CARD_H * 0.5), turn, frame_alpha)
        slide = -(TEXT_LEFT - 20.0) * settled
        vx, vy = at(TEXT_MID + slide, VERSION_Y)
        if a.old_text.x > 0.02:
            old = self.version[GAME_VERSION]
            if a.scribble > 0:
                old = old.copy()
                d = ImageDraw.Draw(old)
                pts = []
                n = 14
                for i in range(max(1, int(a.scribble * n)) + 1):
                    pts.append((old.width * (-0.08 + 1.16 * i / n),
                                old.height * (0.5 + (-0.16 if i % 2 else 0.16)) + math.sin(i) * 2 * u))
                d.line(pts, fill=RED_DEEP, width=int(5 * u), joint='curve')
            o = max(a.old_text.x, 0.0)
            self._put(C, old, o, 1.0 + (1.0 - min(o, 1.0)) * 0.25, vx, vy, alpha=words_alpha)
        if a.new_text.x > 0.02:
            n = a.new_text.x
            self._put(C, self.version[SHOWN_VERSION], n, 2.0 - min(n, 1.3), vx, vy, alpha=words_alpha)
        if a.sticker.x > 0.02:
            st = a.sticker.x
            grow = st * (1.0 + max(0.0, 1.0 - st) * 0.6)
            sx, sy = at(TEXT_MID + slide, STICKER_Y)
            self._put(C, self.sticker_img, grow, grow, sx, sy, alpha=frame_alpha)
            cursor = sx - self.edition_w / 2
            c, sn = math.cos(STICKER_TILT), math.sin(STICKER_TILT)
            for i, ch in enumerate(EDITION):
                adv = self.stamp_font.getlength(ch)
                dx = cursor + adv / 2 - sx
                cursor += adv
                lx = a.letters[i].x
                if lx <= 0.02:
                    continue
                big = 1.0 + max(0.0, 1.0 - lx) * 1.8
                turn = STICKER_TILT + (1.0 - min(lx, 1.0)) * (0.6 if i % 2 else -0.6)
                self._put(C, self.glyphs[i], big, big, sx + dx * c, sy + dx * sn, turn, words_alpha)
        layer = Image.new('RGBA', C.size, (0, 0, 0, 0))  # its own layer: PIL fills replace pixels, compose blends
        d = ImageDraw.Draw(layer)
        for kind, x, y, _vx, _vy, life, life_max, size, turn in a.parts:
            f = life / life_max
            px, py = at(x, y)
            if kind == 0:
                r = size * u * (0.5 + 0.5 * f)
                d.ellipse((px - r, py - r, px + r, py + r), fill=(184, 146, 90, int(255 * f)))
            elif kind == 1:
                r = size * u * (0.4 + 0.6 * f)
                colour = (*ORANGE_LIGHT[:3], int(255 * min(1.0, f * 1.5)))
                for arm in range(2):
                    t = turn + a.time * 3 + arm * math.pi / 2
                    ca, sa = math.cos(t), math.sin(t)
                    d.polygon([(px + ca * r, py + sa * r), (px - sa * r * 0.22, py + ca * r * 0.22),
                               (px - ca * r, py - sa * r), (px + sa * r * 0.22, py - ca * r * 0.22)], fill=colour)
            else:
                r = size * u
                al = min(1.0, f * 1.6)
                d.ellipse((px - r, py - r, px + r, py + r), fill=(150, 210, 255, int(70 * al)),
                          outline=(255, 255, 255, int(170 * al)), width=max(1, int(r * 0.09)))
                d.ellipse((px - r * 0.56, py - r * 0.58, px - r * 0.16, py - r * 0.18), fill=(255, 255, 255, int(230 * al)))
        C.alpha_composite(layer)
        # Squash from the bottom middle, swing (and a slow breath) from the top middle, then the resting size from
        # the top-left corner and the drop from above.
        bx, by = at(CARD_W / 2, CARD_H)
        sqx, sqy = max(a.squash_x.x, 0.05), max(a.squash_y.x, 0.05)
        squashed = C.resize((max(1, int(C.width * sqx)), max(1, int(C.height * sqy))), Image.BICUBIC)
        C2 = Image.new('RGBA', C.size, (0, 0, 0, 0))
        _compose(C2, squashed, int(bx * (1 - sqx)), int(by * (1 - sqy)))
        breath = math.sin(a.time * 1.4) * 0.012 if a.time > 3.6 else 0.0
        C2 = C2.rotate(-math.degrees(a.swing.x + breath), resample=Image.BICUBIC, center=at(CARD_W / 2, 0))
        s = 1.0 - (1.0 - REST_SCALE) * min(max(a.rest.x, -0.2), 1.2)
        rested = C2.resize((max(1, int(C2.width * s)), max(1, int(C2.height * s))), Image.BICUBIC)
        out = Image.new('RGBA', (int((self.w + 60) * SS), int((self.h + 60) * SS)), (0, 0, 0, 0))
        ox = int(12 * SS - P * s)
        oy = int(12 * SS - P * s + a.drop.x * u)
        _compose(out, rested, ox, oy)
        return out.resize((out.width // SS, out.height // SS), Image.LANCZOS)


class BadgePreview:
    """Plays the badge on a launcher Scene (Scene.image) at (x, y); stays on its last frame afterwards."""

    KEY = 'reimagined:badge'

    def __init__(self, scene, x, y, w=270, h=84):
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
        self.after_id = None if self.anim.settled() else \
            self.scene.after(FRAME_MS, self._tick)


if __name__ == '__main__':  # python launcher/reimagined_badge.py <out.png>: the settled badge, for a look
    anim = BadgeAnimation()
    for _ in range(int(9.0 / (FRAME_MS / 1000))):
        anim.advance(FRAME_MS / 1000)
    BadgeArt().frame(anim).save(sys.argv[1] if len(sys.argv) > 1 else 'badge.png')
