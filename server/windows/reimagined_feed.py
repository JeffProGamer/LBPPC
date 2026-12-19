#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""LBP3 Reimagined: the giveaway level from "FOR PS4/manifest.json" on the private server, featured.

The manifest names the giveaway level by its file's SHA-1 (giveaway_level), which Refresh's manifest store serves.
This makes sure it is a level on the server, published by the server's own account (LBP3Reimagined), and a Team
Pick, so it shows in Team Picks and in the game's news (Refresh builds the news from Team Picks). A giveaway level
the manifest no longer names loses its Team Pick. Run by private_server.py start; also by hand:

  python server/windows/reimagined_feed.py
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from xml.sax.saxutils import escape

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / 'tools'))
import private_server  # noqa: E402
import archive_import  # noqa: E402

ACCOUNT = 'LBP3Reimagined'
TITLE = 'LBP3 Reimagined: Sticker Giveaway'
DESCRIPTION = ('Pop the prize bubbles to collect the LBP3 Reimagined stickers. '
               'A gift from the LBP3 Reimagined project.')


def say(text):
    print(text, flush=True)


def manifest_path(paths):
    try:
        config = json.loads((paths.refresh / 'reimagined.json').read_text(encoding='utf-8-sig'))
    except (OSError, ValueError):
        config = {}
    if config.get('ManifestEnabled', True) is False:
        return None
    return Path(config.get('ManifestPath') or HERE.parents[2] / 'FOR PS4' / 'manifest.json')


def ensure_account(server, paths):
    """The server's own account, made once with Refresh's --new-user (no password: nobody signs in to it)."""
    if server.user(ACCOUNT):
        return server.user(ACCOUNT)
    result = subprocess.run([str(paths.refresh_exe), '--new-user', '-u', ACCOUNT,
                             '-e', f'{ACCOUNT.lower()}@reimagined.lbppc.invalid'],
                            cwd=paths.refresh, capture_output=True, text=True,
                            creationflags=private_server.NO_WINDOW, timeout=180)
    user = server.user(ACCOUNT)
    if not user:
        raise SystemExit(f'Could not make the {ACCOUNT} account: '
                         f'{(result.stdout + result.stderr).strip().splitlines()[-1:]}')
    say(f'Made the server account {ACCOUNT}')
    return user


def publish(server, root):
    slot = ('<slot type="user">'
            f'<name>{escape(TITLE)}</name><description>{escape(DESCRIPTION)}</description>'
            f'<icon>0</icon><rootLevel>{root}</rootLevel>'
            '<location><x>0</x><y>0</y></location>'
            '<minPlayers>1</minPlayers><maxPlayers>4</maxPlayers><shareable>0</shareable>'
            '</slot>').encode()
    token = server.game(archive_import.title_id('LittleBigPlanet 3'), ACCOUNT)
    reply = server.lbp('publish', slot, token).decode('utf-8', 'replace')
    match = re.search(r'<id>(\d+)</id>', reply)
    if not match:
        raise SystemExit(f'The server did not publish the giveaway level: {reply[:200]}')
    return int(match.group(1))


def main():
    paths = private_server.Paths(os.environ.get('LBPPC_PRIVATE_SERVER_DIR', str(private_server.DEFAULT_DIR)))
    path = manifest_path(paths)
    if not path or not path.is_file():
        say('No manifest: nothing to feature')
        return
    giveaway = (json.loads(path.read_text(encoding='utf-8-sig')).get('giveaway_level') or '').lower()
    if not re.fullmatch(r'[0-9a-f]{40}', giveaway):
        say('The manifest names no giveaway level')
        return
    server = archive_import.Server(f'http://127.0.0.1:{private_server.REFRESH_PORT}', paths)
    server.account()  # ArchiveImport: a Curator, which may set Team Picks
    ensure_account(server, paths)

    level = server.level_by_hash(giveaway)
    if level is None:
        level_id = publish(server, giveaway)
        say(f'Published the giveaway level as level {level_id}')
        level = server.api(f'levels/id/{level_id}', method='GET').get('data') or {'levelId': level_id}
    if not level.get('teamPicked'):
        reply = server.api(f'admin/levels/id/{level["levelId"]}/teamPick', {})
        if not reply.get('success'):
            raise SystemExit(f'Could not make it a Team Pick: {reply.get("error", reply)}')
    say(f'Giveaway level {level["levelId"]} is a Team Pick (and in the news)')

    # Earlier giveaway levels of the account that the manifest no longer names (their file is gone from the manifest,
    # so the old level can't be downloaded): removed if the account may, otherwise just unfeatured.
    earlier = server.api(f'levels/byUser?u={ACCOUNT}&count=100', method='GET').get('data') or []
    for old in earlier:
        if old.get('rootLevelHash') == giveaway:
            continue
        deleted = server.api(f'admin/levels/id/{old["levelId"]}', method='DELETE')
        if deleted.get('success'):
            say(f'Removed the superseded giveaway level {old["levelId"]}')
        else:
            if old.get('teamPicked'):
                server.api(f'admin/levels/id/{old["levelId"]}/removeTeamPick', {})
            say(f'Level {old["levelId"]} is no longer featured (superseded; not removed: {deleted.get("error", "no permission")})')


if __name__ == '__main__':
    try:
        main()
    except archive_import.ImportError_ as error:
        raise SystemExit(f'Giveaway level not featured: {error}')
