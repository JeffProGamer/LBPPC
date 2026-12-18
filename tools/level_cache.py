#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""LBP3 Reimagined: the archived levels' file cache, with a size cap, pins and a small local index.

The private server never downloads the whole archive (over a terabyte). A level's files are fetched from the archive
when the game asks for them (server/windows/archive_proxy.py) and kept in the level cache folder
(E:\\LBP3 REIMAGINED\\level_cache by default, LBPPC_LEVEL_CACHE to move it), which Refresh serves as its DryArchive.
This module keeps that folder within a size cap:

- Every file the game asks for is noted with the time (the index, level_index.sqlite in the cache folder).
- Past the cap (default 5 GB), the files used longest ago are deleted, never those of a pinned level and never one
  used in the last 15 minutes (a level being played). A deleted file is fetched again the next time it is asked for.
- Pinning a level downloads all of its files now and keeps them through any clean-up: it plays offline.
- The index also holds the levels imported (name, author, game), when each was last played, and favourites, for a fast
  local search without the archive's multi-gigabyte metadata.
- The starter pack: the archive's most hearted levels, imported, fully downloaded and pinned, up to a size budget.

usage: python tools/level_cache.py status | sync | cap <GB> | clean | list [--favourites] | search <words> | history
       python tools/level_cache.py pin <level id> | unpin <level id> | favourite <level id> [--off]
       python tools/level_cache.py starter [--budget <GB>] [--count <levels>]
(level ids are the archive's, as tools/archive_import.py search shows them)
"""
import argparse
import os
from pathlib import Path
import sqlite3
import sys
import threading
import time

REPO = Path(__file__).resolve().parent.parent
DEFAULT_FOLDER = REPO.parent / 'level_cache'
DEFAULT_CAP = 5 * 1000 ** 3       # bytes: 5 GB
IN_USE = 15 * 60                  # seconds: files used this recently are never deleted
STARTER_BUDGET = 1.5 * 1000 ** 3  # bytes
INDEX = 'level_index.sqlite'

SCHEMA = '''
CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS files (sha TEXT PRIMARY KEY, size INTEGER NOT NULL, used REAL NOT NULL);
CREATE TABLE IF NOT EXISTS levels (
    id INTEGER PRIMARY KEY, name TEXT NOT NULL, author TEXT NOT NULL DEFAULT '', game TEXT NOT NULL DEFAULT '',
    root TEXT NOT NULL, added REAL NOT NULL, played REAL, favourite INTEGER NOT NULL DEFAULT 0,
    pinned INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS levels_root ON levels (root);
CREATE TABLE IF NOT EXISTS pins (sha TEXT NOT NULL, level INTEGER NOT NULL, PRIMARY KEY (sha, level));
'''


def folder_default():
    return Path(os.environ.get('LBPPC_LEVEL_CACHE') or DEFAULT_FOLDER)


def file_path(folder, sha):
    """Where a file sits in the cache: <h01>/<h23>/<sha> (Refresh's DryArchive layout)."""
    return Path(folder) / sha[:2] / sha[2:4] / sha


class LevelCache:
    def __init__(self, folder=None):
        self.folder = Path(folder) if folder else folder_default()
        self.folder.mkdir(parents=True, exist_ok=True)
        self.lock = threading.RLock()
        self.db = sqlite3.connect(str(self.folder / INDEX), check_same_thread=False, timeout=30)
        self.db.execute('PRAGMA journal_mode=WAL')
        self.db.executescript(SCHEMA)
        self.db.commit()
        if self.setting('indexed') is None:
            self.reindex()

    # ---- settings ----
    def setting(self, key, default=None):
        row = self.db.execute('SELECT value FROM settings WHERE key = ?', (key,)).fetchone()
        return row[0] if row else default

    def set_setting(self, key, value):
        with self.lock:
            self.db.execute('INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?)', (key, str(value)))
            self.db.commit()

    def cap(self):
        try:
            return max(0, int(float(self.setting('cap_bytes', DEFAULT_CAP))))
        except ValueError:
            return DEFAULT_CAP

    def set_cap(self, cap_bytes):
        self.set_setting('cap_bytes', int(max(0.5 * 1000 ** 3, cap_bytes)))  # at least 0.5 GB

    # ---- files ----
    def reindex(self):
        """Notes every file already in the folder (from before the index existed), as used when last written."""
        rows = []
        for top in self.folder.iterdir():
            if not (top.is_dir() and len(top.name) == 2):
                continue
            for path in top.glob('*/*'):
                if path.is_file() and len(path.name) == 40 and not path.name.endswith('.part'):
                    stat = path.stat()
                    rows.append((path.name, stat.st_size, stat.st_mtime))
        with self.lock:
            self.db.executemany('INSERT OR IGNORE INTO files (sha, size, used) VALUES (?, ?, ?)', rows)
            self.db.execute('INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?)', ('indexed', str(time.time())))
            self.db.commit()
        return len(rows)

    def touch(self, sha):
        """The game used this file now (it is in the folder)."""
        path = file_path(self.folder, sha)
        try:
            size = path.stat().st_size
        except OSError:
            return
        with self.lock:
            self.db.execute('INSERT INTO files (sha, size, used) VALUES (?, ?, ?) '
                            'ON CONFLICT (sha) DO UPDATE SET size = excluded.size, used = excluded.used',
                            (sha, size, time.time()))
            self.db.execute('UPDATE levels SET played = ? WHERE root = ?', (time.time(), sha))
            self.db.commit()

    def used_bytes(self):
        return int(self.db.execute('SELECT COALESCE(SUM(size), 0) FROM files').fetchone()[0])

    def pinned_bytes(self):
        return int(self.db.execute('SELECT COALESCE(SUM(size), 0) FROM files WHERE sha IN (SELECT sha FROM pins)')
                   .fetchone()[0])

    def clean(self, extra=0):
        """Deletes the files used longest ago (unpinned, not in use) until the cache plus `extra` bytes fits its cap.
        Returns (files deleted, bytes freed)."""
        cap, now = self.cap(), time.time()
        deleted = freed = 0
        with self.lock:
            total = self.used_bytes() + extra
            if total <= cap:
                return 0, 0
            rows = self.db.execute('SELECT sha, size FROM files WHERE sha NOT IN (SELECT sha FROM pins) AND used < ? '
                                   'ORDER BY used', (now - IN_USE,)).fetchall()
            gone = []
            for sha, size in rows:
                if total <= cap:
                    break
                try:
                    file_path(self.folder, sha).unlink()
                except FileNotFoundError:
                    pass
                except OSError:
                    continue  # open elsewhere: next time
                gone.append((sha,))
                total -= size
                freed += size
                deleted += 1
            self.db.executemany('DELETE FROM files WHERE sha = ?', gone)
            self.db.commit()
        return deleted, freed

    # ---- levels ----
    def record_level(self, details):
        """An imported level (archive_import.level_details: id, name, author, game, root)."""
        with self.lock:
            self.db.execute(
                'INSERT INTO levels (id, name, author, game, root, added) VALUES (?, ?, ?, ?, ?, ?) '
                'ON CONFLICT (id) DO UPDATE SET name = excluded.name, author = excluded.author, game = excluded.game, '
                'root = excluded.root',
                (int(details['id']), details.get('name') or f'Level {details["id"]}', details.get('author') or '',
                 details.get('game') or '', details['root'], time.time()))
            self.db.commit()

    def level(self, level_id):
        row = self.db.execute('SELECT id, name, author, game, root, added, played, favourite, pinned FROM levels '
                              'WHERE id = ?', (int(level_id),)).fetchone()
        return dict(zip(('id', 'name', 'author', 'game', 'root', 'added', 'played', 'favourite', 'pinned'), row)) \
            if row else None

    def levels(self, words='', favourites=False, order='name', limit=500):
        sql = 'SELECT id, name, author, game, root, added, played, favourite, pinned FROM levels'
        where, params = [], []
        for word in words.split():
            where.append('(name LIKE ? OR author LIKE ?)')
            params += [f'%{word}%', f'%{word}%']
        if favourites:
            where.append('favourite = 1')
        if where:
            sql += ' WHERE ' + ' AND '.join(where)
        sql += {'played': ' ORDER BY played IS NULL, played DESC', 'added': ' ORDER BY added DESC'}.get(
            order, ' ORDER BY name COLLATE NOCASE')
        sql += f' LIMIT {int(limit)}'
        names = ('id', 'name', 'author', 'game', 'root', 'added', 'played', 'favourite', 'pinned')
        return [dict(zip(names, row)) for row in self.db.execute(sql, params)]

    def favourite(self, level_id, on=True):
        with self.lock:
            changed = self.db.execute('UPDATE levels SET favourite = ? WHERE id = ?', (int(on), int(level_id))).rowcount
            self.db.commit()
        return bool(changed)

    def pin(self, level_id, fetcher, progress=print):
        """Downloads all of the level's files now and keeps them through clean-ups. Returns the number of files."""
        level = self.level(level_id)
        if not level:
            raise KeyError(f'level {level_id} is not in the index (import it first)')
        import archive_import  # tools/: the archive's fetcher and dependency reader
        fetcher.level(level['root'])
        closure = self.closure(level['root'], archive_import.dependencies)
        with self.lock:
            self.db.execute('DELETE FROM pins WHERE level = ?', (int(level_id),))
            self.db.executemany('INSERT OR IGNORE INTO pins (sha, level) VALUES (?, ?)',
                                [(sha, int(level_id)) for sha in closure])
            self.db.execute('UPDATE levels SET pinned = 1 WHERE id = ?', (int(level_id),))
            self.db.commit()
        for sha in closure:
            self.touch(sha)
        progress(f'  pinned: {len(closure)} files kept for offline play')
        return len(closure)

    def unpin(self, level_id):
        with self.lock:
            self.db.execute('DELETE FROM pins WHERE level = ?', (int(level_id),))
            changed = self.db.execute('UPDATE levels SET pinned = 0 WHERE id = ?', (int(level_id),)).rowcount
            self.db.commit()
        return bool(changed)

    def closure(self, root, dependencies):
        """The root and every file it depends on that is in the folder."""
        seen, wave = {root}, [root]
        while wave:
            following = []
            for sha in wave:
                try:
                    data = file_path(self.folder, sha).read_bytes()
                except OSError:
                    continue
                for dep in dependencies(data):
                    if dep not in seen:
                        seen.add(dep)
                        following.append(dep)
            wave = following
        return {sha for sha in seen if file_path(self.folder, sha).is_file()}

    def status(self):
        count = self.db.execute('SELECT COUNT(*) FROM files').fetchone()[0]
        levels, pinned, favourites = self.db.execute(
            'SELECT COUNT(*), COALESCE(SUM(pinned), 0), COALESCE(SUM(favourite), 0) FROM levels').fetchone()
        return {'folder': str(self.folder), 'files': count, 'used': self.used_bytes(), 'pinned_bytes': self.pinned_bytes(),
                'cap': self.cap(), 'levels': levels, 'pinned_levels': pinned, 'favourites': favourites}

    def close(self):
        with self.lock:
            self.db.close()


SYNCED_ID = 10 ** 9  # levels known from the server only (imported before the index): their server id + this


def sync(cache, base='http://127.0.0.1:10061', say=print):
    """Adds the private server's levels to the index (those imported before it existed), from Refresh's API. Levels
    already indexed (same level file) are left as they are. Returns the number added."""
    import json
    import urllib.request
    added, skip = 0, 0
    known = {row[0] for row in cache.db.execute('SELECT root FROM levels')}
    while True:
        with urllib.request.urlopen(f'{base}/api/v3/levels/newest?count=100&skip={skip}', timeout=30) as reply:
            page = json.loads(reply.read().decode('utf-8'))
        levels = page.get('data') or []
        for level in levels:
            root = (level.get('rootLevelHash') or '').lower()
            if len(root) != 40 or root in known:
                continue
            original = level.get('originalPublisher') or ''
            author = original if isinstance(original, str) else ''
            cache.record_level({'id': SYNCED_ID + int(level['levelId']), 'name': level.get('title') or '',
                                'author': author, 'game': {0: 'LittleBigPlanet', 1: 'LittleBigPlanet 2',
                                                           2: 'LittleBigPlanet 3'}.get(level.get('gameVersion'), ''),
                                'root': root})
            known.add(root)
            added += 1
        skip += len(levels)
        if not levels or skip >= (page.get('listInfo') or {}).get('totalItems', 0):
            break
    if added:
        say(f'Level index: {added} levels from the server added')
    return added


def gb(value):
    return f'{value / 1000 ** 3:.2f} GB'


def starter(cache, count=40, budget=STARTER_BUDGET, server_url=None, server_dir=None, say=print):
    """Imports the archive's most hearted levels, downloads them in full and pins them, until the budget is used.
    The private server must be running. Returns the number of levels pinned."""
    sys.path.insert(0, str(REPO / 'tools'))
    sys.path.insert(0, str(REPO / 'server' / 'windows'))
    import archive_import
    import private_server
    paths = private_server.Paths(server_dir or os.environ.get('LBPPC_PRIVATE_SERVER_DIR', str(private_server.DEFAULT_DIR)))
    if not private_server.port_open(private_server.REFRESH_PORT):
        raise SystemExit('The private server is not running: python server/windows/private_server.py start')
    server = archive_import.Server(server_url or f'http://127.0.0.1:{private_server.REFRESH_PORT}', paths)
    server.account()
    if cache.cap() < budget + 0.5 * 1000 ** 3:
        cache.set_cap(budget + 1000 ** 3)
        say(f'Cache cap raised to {gb(cache.cap())} to hold the starter pack')
    say(f'Starter pack: the archive\'s most hearted levels, up to {gb(budget)}')
    pinned, start = 0, cache.pinned_bytes()
    for level in archive_import.most_hearted(count):
        if cache.pinned_bytes() - start >= budget:
            break
        fetcher = archive_import.Fetcher(cache.folder)
        try:
            archive_import.import_level(server, fetcher, level['id'], full=True, team_pick=True)
            cache.pin(level['id'], fetcher, say)
            pinned += 1
        except (archive_import.ImportError_, OSError, KeyError) as error:
            say(f'  skipped: {error}')
    say(f'Starter pack: {pinned} levels pinned, {gb(cache.pinned_bytes() - start)}')
    return pinned


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--folder', default=None, help='the cache folder (default: LBPPC_LEVEL_CACHE or %s)' % DEFAULT_FOLDER)
    sub = parser.add_subparsers(dest='command', required=True)
    sub.add_parser('status')
    sub.add_parser('sync', help='add the private server\'s levels to the index')
    cap = sub.add_parser('cap')
    cap.add_argument('gigabytes', type=float)
    sub.add_parser('clean')
    listing = sub.add_parser('list')
    listing.add_argument('--favourites', action='store_true')
    find = sub.add_parser('search')
    find.add_argument('words', nargs='+')
    sub.add_parser('history')
    for name in ('pin', 'unpin'):
        sub.add_parser(name).add_argument('level', type=int)
    fav = sub.add_parser('favourite')
    fav.add_argument('level', type=int)
    fav.add_argument('--off', action='store_true')
    pack = sub.add_parser('starter')
    pack.add_argument('--budget', type=float, default=STARTER_BUDGET / 1000 ** 3, help='GB (default %(default)s)')
    pack.add_argument('--count', type=int, default=40, help='levels to try (default %(default)s)')
    args = parser.parse_args(argv)

    cache = LevelCache(args.folder)
    if args.command == 'status':
        s = cache.status()
        print(f'{s["folder"]}: {gb(s["used"])} of {gb(s["cap"])} ({s["files"]} files; pinned {gb(s["pinned_bytes"])}); '
              f'{s["levels"]} levels indexed, {s["pinned_levels"]} pinned, {s["favourites"]} favourites')
    elif args.command == 'sync':
        print(f'{sync(cache)} levels added')
    elif args.command == 'cap':
        cache.set_cap(args.gigabytes * 1000 ** 3)
        print(f'Cap: {gb(cache.cap())}')
        deleted, freed = cache.clean()
        if deleted:
            print(f'Cleaned up: {deleted} files, {gb(freed)}')
    elif args.command == 'clean':
        deleted, freed = cache.clean()
        print(f'Cleaned up: {deleted} files, {gb(freed)}' if deleted else 'Within the cap: nothing to clean up')
    elif args.command in ('list', 'search', 'history'):
        rows = cache.levels(' '.join(getattr(args, 'words', [])), getattr(args, 'favourites', False),
                            'played' if args.command == 'history' else 'name')
        if args.command == 'history':
            rows = [r for r in rows if r['played']]
        for r in rows:
            marks = ('*' if r['favourite'] else ' ') + ('P' if r['pinned'] else ' ')
            played = time.strftime('%Y-%m-%d %H:%M', time.localtime(r['played'])) if r['played'] else ''
            print(f'{r["id"]:>9} {marks} {r["name"][:40]:<40} {r["author"][:16]:<16} {played}')
        if not rows:
            print('No levels.')
    elif args.command == 'pin':
        sys.path.insert(0, str(REPO / 'tools'))
        sys.path.insert(0, str(REPO / 'server' / 'windows'))
        import archive_import
        cache.pin(args.level, archive_import.Fetcher(cache.folder))
    elif args.command == 'unpin':
        print('Unpinned' if cache.unpin(args.level) else 'Not in the index')
    elif args.command == 'favourite':
        print(('Removed from' if args.off else 'Added to') + ' favourites' if cache.favourite(args.level, not args.off)
              else 'Not in the index')
    elif args.command == 'starter':
        starter(cache, args.count, args.budget * 1000 ** 3)
    cache.close()


if __name__ == '__main__':
    main()
