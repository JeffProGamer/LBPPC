#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""LBP3 Reimagined: the loading screen's tips, read out of the player's own game (its English text table) each start.

usage: python loading_tips.py <game folder> --out <out folder> [--update <update folder>]

Writes <out>/loading_tips.txt (UTF-8, one tip a line), which the loading card shows (gpu/shim/lbp3_reimagined.cpp,
LBPPC_REIMAGINED_TIPS). The game's own "Did you know" lines: only their keys are here, the text always comes from the
player's copy and never goes into this repository. Nothing found (another edition, a damaged file): no file, and the
card keeps its own Reimagined tips.

The text table (gamedata/languages/american.trans, else english.trans) is a plain file in a .farc: a big-endian entry
count, then per entry its key and the byte offset of its text, then the texts (UTF-16BE with a byte order mark, each
up to the next offset).
"""
import argparse
import struct
import sys
from pathlib import Path

# The game's "Did you know" lines (LAMS keys of the 1.28 English text table), in the order the table lists them.
TIP_KEYS = (
    2511772182, 1277712209, 2559949879, 1831289613, 2778765381, 1097597309, 3601437016, 3070097606, 2109222907,
    1437204543, 2027889152, 1543571218, 2752116970, 1860645297, 1007768985, 2938821305, 1280195565, 2077687592,
    667397817, 3581690789, 573684395, 1639250291, 1774897595, 783977642, 3988538154, 2472748085, 3364648494,
    1107198501, 3703570940, 51441574, 3798733084, 2892520268, 1087945789, 2449697894,
)
TABLES = (b'gamedata/languages/american.trans', b'gamedata/languages/english.trans')
MAX_TIP = 240  # characters: longer texts are paragraphs, not tips


def map_rows(guid_map):
    """path -> sha1 of a guids.map (big-endian: revision, count, then per entry path, date, size, sha1, guid)."""
    count, = struct.unpack_from('>I', guid_map, 4)
    at, rows = 8, {}
    for _ in range(count):
        length, = struct.unpack_from('>H', guid_map, at)
        path = guid_map[at + 2:at + 2 + length]
        fields = at + 2 + length + 4
        rows[path.lower()] = guid_map[fields + 4:fields + 24]
        at = fields + 4 + 20 + 4
    return rows


def farc_find(path, sha1):
    """The bytes of the entry with this sha1 in a .farc (table at the end: sha1, offset, size; count and 'FARC'), or
    None."""
    with open(path, 'rb') as f:
        f.seek(0, 2)
        size = f.tell()
        if size < 8:
            return None
        f.seek(size - 8)
        count, tag = struct.unpack('>I4s', f.read(8))
        if tag != b'FARC' or count * 28 + 8 > size:
            return None
        f.seek(size - 8 - count * 28)
        table = f.read(count * 28)
        for i in range(count):
            row = table[i * 28:i * 28 + 28]
            if row[:20] == sha1:
                offset, length = struct.unpack('>II', row[20:])
                f.seek(offset)
                return f.read(length)
    return None


def parse_table(data):
    """key -> text of a .trans file."""
    count, = struct.unpack_from('>I', data, 0)
    base = 4 + count * 8
    if base > len(data):
        raise ValueError('not a text table')
    rows = [struct.unpack_from('>II', data, 4 + i * 8) for i in range(count)]
    ends = sorted({offset for _, offset in rows} | {len(data) - base})
    following = {a: b for a, b in zip(ends, ends[1:])}
    texts = {}
    for key, offset in rows:
        raw = data[base + offset:base + following.get(offset, offset)]
        if raw[:2] == b'\xfe\xff':  # each text starts with a byte order mark
            raw = raw[2:]
        text = raw.decode('utf-16-be', errors='replace').split('\0', 1)[0]
        texts[key] = text
    return texts


def tips(game, update=None):
    """The tips (a list of str), or a str saying why there are none."""
    roots = [r for r in (update, game) if r]
    for root in roots:
        guid_map = root / 'output' / 'orbisguids.map'
        if not guid_map.is_file():
            continue
        rows = map_rows(guid_map.read_bytes())
        for table in TABLES:
            sha1 = rows.get(table)
            if not sha1:
                continue
            for farc_root in roots:
                for farc in sorted(farc_root.glob('*.farc')):
                    data = farc_find(farc, sha1)
                    if data is None:
                        continue
                    texts = parse_table(data)
                    found = [' '.join(texts[k].split()) for k in TIP_KEYS if texts.get(k, '').strip()]
                    # A few of these keys hold whole paragraphs that only mention "did you know" (500-1000
                    # characters): not tips, and too long for the card. A tip is a line or two.
                    found = [tip for tip in found if len(tip) <= MAX_TIP]
                    if found:
                        return found
                    return f'{table.decode()} has none of the tips (another version of the game?)'
    return 'no English text table found in the game'


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument('game', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--update', type=Path)
    args = parser.parse_args(argv)
    target = args.out / 'loading_tips.txt'
    try:
        result = tips(args.game, args.update)
    except (OSError, ValueError, struct.error) as error:
        result = f'the text table could not be read ({error})'
    if isinstance(result, str):
        target.unlink(missing_ok=True)
        print(f'Loading tips: the card keeps its own ({result})')
        return 0
    args.out.mkdir(parents=True, exist_ok=True)
    target.write_text('\n'.join(result) + '\n', encoding='utf-8')
    print(f'Loading tips: {len(result)} of the game\'s own tips for the loading card')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
