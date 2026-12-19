#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Imports archived LittleBigPlanet community levels into the private server on this PC (docs/private-server.md).

The levels come from the archive of LittleBigPlanet's online levels made before Sony's servers closed ("LBP online
levels 2023" on archive.org: every LBP1/2/3 level as of February 2023). A level's details (name, author, description,
icon, its file's hash) are looked up on the archive's search site, zaprit.fish; its files (the level and everything
it uses, by SHA-1) are fetched one at a time from archive.org, checked against their hash, and kept in the private
server's archive folder, where Refresh serves them to the game. The level is then published on the server by an
account of its own (ArchiveImport) and handed to its original author: an account by the author's name, made by this
server for the archive's levels (it isn't the person), with the profile picture the author had (from the archive's
database, dry.db on archive.org, read a few 4 KB pages at a time). Where that can't be done (a name Refresh doesn't
take, or one a player of this server already has), the level stays ArchiveImport's, marked as a re-upload of the
author's level.

usage:
  python tools/archive_import.py search <words>          levels whose name matches, with their ids
  python tools/archive_import.py import <id or URL> ...  imports levels (ids from search, or zaprit.fish/slot/<id>)
  python tools/archive_import.py authors                 hands levels imported before to their authors

The private server must be running (python server/windows/private_server.py start).
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import html
import json
import os
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from xml.sax.saxutils import escape

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / 'server' / 'windows'))
import private_server  # noqa: E402

SEARCH_SITE = 'https://zaprit.fish'
# archive.org serves single files out of the archive's zips: dry23r<first hex digit>/dry<first two>.zip/<01>/<23>/<hash>
MIRROR = 'https://archive.org/download/dry23r{h0}/dry{h01}.zip/{h01}/{h23}/{hash}'
USER_AGENT = 'LBPPC-archive-import/1.0 (private LittleBigPlanet server)'
IMPORTER = 'ArchiveImport'
# Refresh v3.7.2 lets an account publish 15 levels per 15 minutes (hard-coded): when one reaches it, the next of these
# accounts publishes (ArchiveImport2, 3...), made the first time they are needed. Levels still show their original
# author.
PUBLISHERS = 8
MAX_FILES = 20000  # per level; a level that needs more is left alone
# The archive's database: slot and user tables (see the item's readme.txt), read with HTTP range requests.
DRY_DB = 'https://archive.org/download/dry23db/dry.db'
USERNAME = re.compile(r'[A-Za-z0-9_-]{3,16}')  # Refresh's (CommonPatterns.UsernameRegex)
AUTHOR_BIOGRAPHY = ('Levels by {name}, archived from the LittleBigPlanet servers in February 2023. This private server '
                    'made this account for them; it is not {name}\'s own.')

# The PS3 disc title the importer signs in as, per game the level was made in (the search site's "LittleBigPlanet",
# "LittleBigPlanet 2", "LittleBigPlanet 3 PS3", "LittleBigPlanet 3 PS4/PS5"): Refresh files the level under it.
# Refresh has no PS4 game of its own; LBPPC's game counts as LBP3 there and plays all three.
def title_id(game):
    if game.startswith('LittleBigPlanet 3'):
        return 'BCUS98362'
    if game.startswith('LittleBigPlanet 2'):
        return 'BCUS98245'
    return 'BCUS98148'


class ImportError_(Exception):
    pass


class RateLimited(Exception):
    pass


def say(text):
    print(text, flush=True)


def http(url, data=None, headers=None, method=None, timeout=60):
    request = urllib.request.Request(url, data=data, method=method,
                                     headers={'User-Agent': USER_AGENT, **(headers or {})})
    with urllib.request.urlopen(request, timeout=timeout) as reply:
        return reply.read()


# ---- the search site ----

def search(words, sort=None, page_number=0):
    query = {'s': words, **({'sort': sort} if sort else {}), **({'page': page_number} if page_number else {})}
    page = http(f'{SEARCH_SITE}/search?' + urllib.parse.urlencode(query)).decode('utf-8', 'replace')
    rows = re.findall(r'(?s)<tr[^>]*>(.*?)</tr>', page)
    found = []
    for row in rows:
        cells = [html.unescape(re.sub(r'<[^>]+>', '', c)).strip() for c in re.findall(r'(?s)<td[^>]*>(.*?)</td>', row)]
        link = re.search(r'href="/slot/(\d+)"', row)
        if link and len(cells) >= 6:
            hearts = cells[8] if len(cells) >= 9 else ''
            found.append({'id': int(link.group(1)), 'name': cells[2], 'author': cells[3], 'game': cells[5],
                          'hearts': int(hearts) if hearts.isdigit() else 0})
    return found


def most_hearted(count, game=None):
    """The archive's most hearted levels (game: '1', '2' or '3' for one game's). The search site needs words: levels
    with an e or an a in their name, which is nearly all of them, merged by hearts."""
    found = {}
    for words in ('e', 'a'):
        taken = 0
        for number in range(40):  # 50 levels a page
            page = search(words, 'hearts', number)
            for level in page:
                if not game or level_game(level['game']) == game:
                    found.setdefault(level['id'], level)
                    taken += 1
            if not page or taken >= count:
                break
    return sorted(found.values(), key=lambda l: -l['hearts'])[:count]


def level_game(name):
    return '3' if name.startswith('LittleBigPlanet 3') else '2' if name.startswith('LittleBigPlanet 2') else '1'


def slot_id(text):
    match = re.fullmatch(r'\s*(?:https?://[^/]+/slot/)?(\d+)\s*/?\s*', text)
    if not match:
        raise ImportError_(f'"{text}" is not a level id or a {SEARCH_SITE}/slot/<id> address')
    return int(match.group(1))


def level_details(level_id):
    try:
        page = http(f'{SEARCH_SITE}/slot/{level_id}').decode('utf-8', 'replace')
    except urllib.error.HTTPError as error:
        raise ImportError_(f'level {level_id}: the search site answered HTTP {error.code}') from None

    def find(pattern, default=''):
        match = re.search(pattern, page, re.S)
        return html.unescape(match.group(1)).strip() if match else default

    root = find(r'<span class="code">\s*([0-9a-f]{40})\s*</span>')
    if not root:
        raise ImportError_(f'level {level_id}: no level file on its page (not archived, or the page changed)')
    return {
        'id': level_id,
        'name': find(r'<h1 class="header">(.*?)</h1>', f'Level {level_id}'),
        'author': find(r'<a href="/user/[^"]*">(.*?)</a>'),
        'root': root,
        'icon': find(r'<img src="/icon/([0-9a-fA-F]+)" alt="Level Icon"'),
        'description': find(r'<p class="description">(.*?)</p>'),
        'game': find(r'Uploaded in: </td><td>(.*?)</td>', 'LittleBigPlanet'),
    }


# ---- the level's files ----

def dependencies(data):
    """The SHA-1s a resource file names in its dependency table (binary resources from revision 0x109 on)."""
    if len(data) < 12 or data[3:4] != b'b':
        return []
    revision, table = struct.unpack('>II', data[4:12])
    if revision < 0x109 or table + 4 > len(data):
        return []
    count = struct.unpack('>I', data[table:table + 4])[0]
    found, pos = [], table + 4
    for _ in range(count):
        if pos >= len(data):
            break
        flags = data[pos]
        pos += 1
        if flags & 2:  # a GUID: one of the game's own files, which it has
            pos += 4
        if flags & 1:
            found.append(data[pos:pos + 20].hex())
            pos += 20
        pos += 4  # the resource's type
    return found


class Fetcher:
    def __init__(self, archive):
        self.archive = archive
        self.lock = threading.Lock()
        self.missing = set()  # hashes the archive doesn't have (404/410), not asked for again
        self.fetched = 0

    def path(self, sha):
        return self.archive / sha[:2] / sha[2:4] / sha

    def get(self, sha):
        """The file's bytes, from the archive folder or the mirror (checked against its SHA-1); None if missing."""
        path = self.path(sha)
        if path.is_file():
            return path.read_bytes()
        url = MIRROR.format(hash=sha, h0=sha[0], h01=sha[:2], h23=sha[2:4])
        gone = False
        for attempt in range(3):
            try:
                data = http(url, timeout=60)
            except urllib.error.HTTPError as error:
                if error.code in (403, 404, 410):
                    gone = True
                    break
                time.sleep(2 + attempt * 3)
                continue
            except OSError:
                time.sleep(2 + attempt * 3)
                continue
            if hashlib.sha1(data).hexdigest() != sha:
                gone = True
                break
            path.parent.mkdir(parents=True, exist_ok=True)
            partial = path.with_name(sha + '.part')
            partial.write_bytes(data)
            partial.replace(path)
            with self.lock:
                self.fetched += 1
            return data
        if gone:
            with self.lock:
                self.missing.add(sha)
        return None

    def level(self, root, extra=()):
        """The root file and every file it depends on, fetched 8 at a time. The number of files."""
        seen = {root, *extra}
        wave = [root, *extra]
        with ThreadPoolExecutor(8) as pool:
            while wave:
                if len(seen) > MAX_FILES:
                    raise ImportError_(f'more than {MAX_FILES} files: left alone')
                following = []
                for data in pool.map(self.get, wave):
                    for sha in dependencies(data or b''):
                        if sha not in seen:
                            seen.add(sha)
                            following.append(sha)
                wave = following
                say(f'  {len(seen)} files so far ({self.fetched} downloaded)')
        return len(seen)


# ---- the archive's database (authors' profile pictures) ----

class DryDb:
    """The archive's SQLite database (dry.db, 2.65 GB), read without downloading it: the few 4 KB pages a lookup needs
    are fetched with HTTP range requests and kept in a folder, so a page is fetched once. Read-only; only what an
    author lookup needs (a table b-tree by rowid, a unique index on text) is implemented."""

    def __init__(self, folder):
        self.folder = Path(folder)
        self.url = DRY_DB
        self.lock = threading.Lock()
        self.memory = {}
        first = self.page(1, size=4096)
        self.page_size = struct.unpack('>H', first[16:18])[0] or 65536
        self.usable = self.page_size - first[20]
        if self.page_size != 4096:
            first = self.page(1)
        self.roots = {row[1]: row[3] for _, row in self.rows(1)}
        if 'user' not in self.roots or 'sqlite_autoindex_user_1' not in self.roots:
            raise ImportError_('the archive\'s database has no user table (it changed)')
        self.authors = {}

    def page(self, number, size=None):
        size = size or self.page_size
        if number in self.memory:
            return self.memory[number]
        path = self.folder / str(number)
        try:
            data = path.read_bytes()
        except OSError:
            data = b''
        if len(data) != size:
            start = (number - 1) * size
            for attempt in range(3):
                request = urllib.request.Request(self.url, headers={'User-Agent': USER_AGENT,
                                                                    'Range': f'bytes={start}-{start + size - 1}'})
                try:
                    with urllib.request.urlopen(request, timeout=60) as reply:
                        data = reply.read()
                        if reply.status == 206 and len(data) == size:
                            self.url = reply.url  # archive.org's redirect: straight to the file next time
                            break
                except OSError:
                    pass
                self.url = DRY_DB
                time.sleep(2 + attempt * 3)
            else:
                raise ImportError_(f'could not read page {number} of the archive\'s database')
            self.folder.mkdir(parents=True, exist_ok=True)
            partial = path.with_name(f'{number}.part')
            partial.write_bytes(data)
            partial.replace(path)
        self.memory[number] = data
        return data

    @staticmethod
    def varint(data, pos):
        value = 0
        for k in range(9):
            byte = data[pos + k]
            if k == 8:
                return (value << 8) | byte, pos + 9
            value = (value << 7) | (byte & 0x7f)
            if not byte & 0x80:
                return value, pos + k + 1

    def payload(self, data, pos, size, index):
        """A cell's record bytes, following overflow pages (SQLite file format, section 1.6)."""
        most = self.usable - 35 if not index else (self.usable - 12) * 64 // 255 - 23
        if size <= most:
            return data[pos:pos + size]
        least = (self.usable - 12) * 32 // 255 - 23
        local = least + (size - least) % (self.usable - 4)
        local = local if local <= most else least
        out = bytearray(data[pos:pos + local])
        following = struct.unpack('>I', data[pos + local:pos + local + 4])[0]
        while len(out) < size and following:
            page = self.page(following)
            following = struct.unpack('>I', page[:4])[0]
            out += page[4:4 + min(self.usable - 4, size - len(out))]
        return bytes(out)

    def record(self, data):
        header, pos = self.varint(data, 0)
        types = []
        while pos < header:
            kind, pos = self.varint(data, pos)
            types.append(kind)
        values, pos = [], header
        for kind in types:
            if kind == 0:
                values.append(None)
            elif 1 <= kind <= 6:
                width = (1, 2, 3, 4, 6, 8)[kind - 1]
                values.append(int.from_bytes(data[pos:pos + width], 'big', signed=True))
                pos += width
            elif kind == 7:
                values.append(struct.unpack('>d', data[pos:pos + 8])[0])
                pos += 8
            elif kind in (8, 9):
                values.append(kind - 8)
            elif kind >= 12:
                width = (kind - 12) // 2
                value = data[pos:pos + width]
                pos += width
                values.append(bytes(value) if kind % 2 == 0 else value.decode('utf-8', 'replace'))
        return values

    def cells(self, number):
        data = self.page(number)
        start = 100 if number == 1 else 0
        kind = data[start]
        count = struct.unpack('>H', data[start + 3:start + 5])[0]
        header = 12 if kind in (2, 5) else 8
        pointers = [struct.unpack('>H', data[start + header + 2 * k:start + header + 2 * k + 2])[0]
                    for k in range(count)]
        right = struct.unpack('>I', data[start + 8:start + 12])[0] if header == 12 else None
        return kind, data, pointers, right

    def rows(self, root):
        """Every row of a table b-tree (only used for the schema, on page 1)."""
        kind, data, pointers, right = self.cells(root)
        if kind == 0x0d:
            for pointer in pointers:
                size, pos = self.varint(data, pointer)
                rowid, pos = self.varint(data, pos)
                yield rowid, self.record(self.payload(data, pos, size, False))
        else:
            for pointer in pointers:
                yield from self.rows(struct.unpack('>I', data[pointer:pointer + 4])[0])
            yield from self.rows(right)

    def index_rowid(self, root, key):
        """The rowid a unique text index gives for key (compared as SQLite's BINARY collation does); None if none."""
        wanted = key.encode('utf-8')
        number = root
        while number:
            kind, data, pointers, right = self.cells(number)
            following = right if kind == 0x02 else None
            for pointer in pointers:
                pos = pointer + (4 if kind == 0x02 else 0)
                size, pos = self.varint(data, pos)
                values = self.record(self.payload(data, pos, size, True))
                found = values[0].encode('utf-8') if isinstance(values[0], str) else (values[0] or b'')
                if found == wanted:
                    return values[-1]
                if wanted < found:
                    following = struct.unpack('>I', data[pointer:pointer + 4])[0] if kind == 0x02 else None
                    break
            number = following
        return None

    def row(self, root, rowid):
        number = root
        while True:
            kind, data, pointers, right = self.cells(number)
            if kind == 0x0d:
                for pointer in pointers:
                    size, pos = self.varint(data, pointer)
                    found, pos = self.varint(data, pos)
                    if found == rowid:
                        return self.record(self.payload(data, pos, size, False))
                return None
            following = right
            for pointer in pointers:
                key, _ = self.varint(data, pointer + 4)
                if rowid <= key:
                    following = struct.unpack('>I', data[pointer:pointer + 4])[0]
                    break
            number = following

    def author_icon(self, name):
        """The author's profile picture as the game names it (a SHA-1, or g and a GUID for one of the game's own);
        None if the archive has no picture for them."""
        with self.lock:
            if name not in self.authors:
                rowid = self.index_rowid(self.roots['sqlite_autoindex_user_1'], name)
                row = self.row(self.roots['user'], rowid) if rowid is not None else None
                icon = row[1] if row and len(row) > 1 else None
                if isinstance(icon, bytes) and len(icon) == 20:
                    self.authors[name] = icon.hex()
                elif isinstance(icon, bytes) and len(icon) == 4 and int.from_bytes(icon, 'big'):
                    self.authors[name] = 'g%d' % int.from_bytes(icon, 'big')
                else:
                    self.authors[name] = None
            return self.authors[name]


# ---- the server ----

def ticket(name, title_id, user_id):
    """A PS3-style PSN login ticket (version 2.1) for the name. Unsigned: the private server doesn't check tickets
    (UseTicketVerification false), as for LBPPC's own game."""
    def item(kind, value):
        return struct.pack('>HH', kind, len(value)) + value
    now = int(time.time() * 1000)
    body = b''.join([
        item(8, secrets.token_bytes(20)),                         # serial
        item(1, struct.pack('>I', 0x100)),                        # issuer: PSN (PS3)
        item(7, struct.pack('>Q', now)), item(7, struct.pack('>Q', now + 3600 * 1000)),
        item(2, struct.pack('>Q', user_id)),
        item(4, name.encode().ljust(32, b'\0')),
        item(8, b'us\0\0'), item(4, b'un\0\0'),
        item(8, f'UP9000-{title_id}_00'.encode().ljust(24, b'\0')),
        item(1, struct.pack('>I', 0)), item(0, b''), item(0, b''),  # status, two empty fields
    ])
    footer = item(8, b'\x71\x9f\x1d\x4a') + item(8, bytes(56))
    sections = b'\x30\x00' + struct.pack('>H', len(body)) + body + b'\x30\x02' + struct.pack('>H', len(footer)) + footer
    return bytes([0x21, 0x01]) + bytes(4) + struct.pack('>H', len(sections)) + sections


class Server:
    def __init__(self, base, paths):
        self.base = base.rstrip('/')
        self.paths = paths
        self.api_token = None
        self.game_tokens = {}
        self.current = 0  # which import account publishes (see PUBLISHERS)

    def api(self, route, body=None, method='POST', token=True):
        headers = {'Content-Type': 'application/json'}
        if token and self.api_token:
            headers['Authorization'] = self.api_token
        data = json.dumps(body).encode() if body is not None else None
        # A bodyless call with the default method is a read (GET); an explicit method (GET, DELETE, PUT...) is kept.
        verb = 'GET' if (data is None and method == 'POST') else method
        try:
            reply = http(f'{self.base}/api/v3/{route}', data, headers, verb)
        except urllib.error.HTTPError as error:
            reply = error.read()
        try:
            return json.loads(reply or b'{}')
        except ValueError:
            return {'error': reply[:200].decode('utf-8', 'replace')}

    def account(self):
        """Signs in as the importer account, made (with the Curator role, to mark re-uploads) the first time."""
        values = private_server.load_secrets(self.paths)
        importer = values.get('importer')
        if not importer:
            importer = {'name': IMPORTER, 'password': secrets.token_urlsafe(18),
                        'email': f'{IMPORTER.lower()}@lbppc.invalid'}
            digest = hashlib.sha512(importer['password'].encode()).hexdigest()
            reply = self.api('register', {'username': importer['name'], 'emailAddress': importer['email'],
                                          'passwordSha512': digest}, token=False)
            if not reply.get('success'):
                raise ImportError_(f'could not make the {IMPORTER} account: {reply.get("error", reply)}')
            values['importer'] = importer
            private_server.save_secrets(self.paths, values)
            say(f'Made the server account {IMPORTER}, which publishes the imported levels')
        if not importer.get('curator'):
            result = subprocess.run([str(self.paths.refresh_exe), '--set-curator', '-u', importer['name']],
                                    cwd=self.paths.refresh, capture_output=True, text=True,
                                    creationflags=private_server.NO_WINDOW, timeout=180)
            if 'completed successfully' not in result.stdout:
                say(f'  (could not give {IMPORTER} the Curator role; levels will show {IMPORTER} as their author)')
            else:
                importer['curator'] = True
                values['importer'] = importer
                private_server.save_secrets(self.paths, values)
        digest = hashlib.sha512(importer['password'].encode()).hexdigest()
        reply = self.api('login', {'emailAddress': importer['email'], 'passwordSha512': digest}, token=False)
        if not reply.get('success'):
            raise ImportError_(f'could not sign in as {IMPORTER}: {reply.get("error", reply)}')
        self.api_token = reply['data']['tokenData']
        self.user_id = int(hashlib.sha1(importer['name'].encode()).hexdigest()[:12], 16)
        self.name = importer['name']

    def game(self, title_id, name=None):
        name = name or self.name
        if (name, title_id) not in self.game_tokens:
            user_id = int(hashlib.sha1(name.encode()).hexdigest()[:12], 16)
            reply = self.lbp('login', ticket(name, title_id, user_id), auth=False)
            match = re.search(rb'MM_AUTH=([^<\s]+)', reply)
            if not match:
                raise ImportError_(f'the server refused the game login: {reply[:200]!r}')
            self.game_tokens[(name, title_id)] = match.group(1).decode()
        return self.game_tokens[(name, title_id)]

    def publisher(self, number):
        """The name of import account number (0: ArchiveImport), made on the server the first time."""
        if number == 0:
            return self.name
        name = f'{IMPORTER}{number + 1}'
        values = private_server.load_secrets(self.paths)
        made = values.setdefault('publishers', [])
        if name not in made:
            password = secrets.token_urlsafe(18)
            reply = self.api('register', {'username': name, 'emailAddress': f'{name.lower()}@lbppc.invalid',
                                          'passwordSha512': hashlib.sha512(password.encode()).hexdigest()},
                             token=False)
            if not reply.get('success') and 'taken' not in str(reply.get('error', '')):
                raise ImportError_(f'could not make the account {name}: {reply.get("error", reply)}')
            made.append(name)
            private_server.save_secrets(self.paths, values)
        return name

    def lbp(self, route, body, token=None, auth=True):
        headers = {'Content-Type': 'text/xml', 'User-Agent': 'MM CHTTPClient LBP2 01.00'}
        if auth:
            headers['Cookie'] = f'MM_AUTH={token}'
        try:
            return http(f'{self.base}/lbp/{route}', body, headers, 'POST')
        except urllib.error.HTTPError as error:
            if error.code == 429:
                raise RateLimited() from None
            raise ImportError_(f'/lbp/{route}: HTTP {error.code} {error.read()[:200]!r}') from None

    def level_by_hash(self, root):
        reply = self.api(f'levels/hash/{root}', method='GET')
        return reply.get('data') if reply.get('success') else None

    def user(self, name):
        reply = self.api(f'users/name/{urllib.parse.quote(name)}', method='GET')
        return reply.get('data') if reply.get('success') else None

    def author_account(self, name):
        """The account standing for an archived author, made the first time (Refresh's own --new-user, which has no
        hourly limit; no password: nobody signs in to it on the website). None when the name isn't one Refresh
        takes, or when a player of this server already has it: that account is theirs and is never touched."""
        values = private_server.load_secrets(self.paths)
        made = values.setdefault('archive_authors', [])
        user = self.user(name)
        if user is not None:
            return user if user.get('username') in made else None
        if not USERNAME.fullmatch(name):
            return None
        email = f'{name.lower()}@archive.lbppc.invalid'
        result = subprocess.run([str(self.paths.refresh_exe), '--new-user', '-u', name, '-e', email],
                                cwd=self.paths.refresh, capture_output=True, text=True,
                                creationflags=private_server.NO_WINDOW, timeout=180)
        user = self.user(name)
        if user is None:
            tail = (result.stdout + result.stderr).strip().splitlines()[-1:] or ['no output']
            say(f'  (could not make an account for {name}: {tail[0][:160]})')
            return None
        values = private_server.load_secrets(self.paths)
        values.setdefault('archive_authors', []).append(user['username'])
        private_server.save_secrets(self.paths, values)
        say(f'  made the account {user["username"]} for the archived author')
        return user

    def set_profile(self, user, icon):
        """The author account's profile picture and a line saying what the account is, as the game sets them."""
        name = user['username']
        body = ('<updateUser>' + (f'<icon>{escape(icon)}</icon>' if icon else '') +
                f'<biography>{escape(AUTHOR_BIOGRAPHY.format(name=name))}</biography></updateUser>').encode()
        token = self.game(title_id('LittleBigPlanet 3'), name)
        self.lbp('updateUser', body, token)

    def give_to_author(self, level_id, author, dry, fetcher):
        """Makes the archived author the level's owner (see author_account). False when the level stays the
        importer's."""
        user = self.author_account(author) if author else None
        if user is None:
            return False
        icon = None
        try:
            icon = dry.author_icon(user['username']) if dry else None
        except (ImportError_, OSError, ValueError, IndexError, struct.error) as error:
            say(f'  ({author}\'s profile picture not looked up: {error})')
        if icon and not icon.startswith('g') and not fetcher.get(icon):
            say(f'  ({author}\'s profile picture is not in the archive)')
            icon = None
        if (icon and user.get('iconHash') != icon) or not user.get('description'):
            try:
                self.set_profile(user, icon)
            except RateLimited:
                say(f'  ({author}\'s profile picture not set now: the server\'s login limit; run again later)')
            except ImportError_ as error:
                say(f'  ({author}\'s profile picture not set: {error})')
        reply = self.api(f'admin/levels/id/{level_id}/setAuthor', {'authorId': user['userId']})
        if not reply.get('success'):
            say(f'  (not handed to {author}: {reply.get("error", reply)})')
            return False
        reply = self.api(f'admin/levels/id/{level_id}', {'isReUpload': False}, 'PATCH')
        if not reply.get('success'):
            say(f'  (still marked as a re-upload: {reply.get("error", reply)})')
        return True

    def publish(self, details, icon):
        slot = ('<slot type="user">'
                f'<name>{escape(details["name"])}</name>'
                f'<description>{escape(details["description"])}</description>'
                f'<icon>{icon}</icon><rootLevel>{details["root"]}</rootLevel>'
                '<location><x>0</x><y>0</y></location>'
                '<minPlayers>1</minPlayers><maxPlayers>4</maxPlayers><shareable>0</shareable>'
                '</slot>').encode()
        # Only publish: the game's startPublish before it is optional, and has a limit of its own.
        while True:
            try:
                token = self.game(title_id(details['game']), self.publisher(self.current))
                reply = self.lbp('publish', slot, token).decode('utf-8', 'replace')
                break
            except RateLimited:
                self.current += 1
                if self.current >= PUBLISHERS:
                    say('  every import account reached the server\'s limit (15 levels per 15 minutes): '
                        'waiting 5 minutes')
                    time.sleep(300)
                    self.current = 0
        match = re.search(r'<id>(\d+)</id>', reply)
        if not match:
            raise ImportError_(f'the server did not publish it: {reply[:200]}')
        level_id = int(match.group(1))
        if details['author']:
            reply = self.api(f'admin/levels/id/{level_id}', {'isReUpload': True,
                                                             'originalPublisher': details['author']}, 'PATCH')
            if not reply.get('success'):
                say(f'  (not marked as {details["author"]}\'s: {reply.get("error", reply)})')
        return level_id


def imported_by_us(level):
    """Whether a server level is one this import published and hasn't handed to its author yet."""
    publisher = (level.get('publisher') or {}).get('username') or ''
    return re.fullmatch(IMPORTER + r'\d*', publisher) is not None and bool(level.get('originalPublisher'))


def import_level(server, fetcher, level_id, full=False, team_pick=False, dry=None):
    details = level_details(level_id)
    say(f'{details["name"]} by {details["author"] or "?"} ({details["game"]}), level {level_id}')
    existing = server.level_by_hash(details['root'])
    if existing:
        say(f'  already on the server as level {existing.get("levelId")}')
        if imported_by_us(existing) and server.give_to_author(existing['levelId'], existing['originalPublisher'],
                                                              dry, fetcher):
            say(f'  now {existing["originalPublisher"]}\'s')
        if full:
            fetcher.level(details['root'])  # pinning an imported level: all of its files now
        record(fetcher, details)
        return
    icon_hash = details['icon'].lower() if re.fullmatch(r'[0-9a-fA-F]{40}', details['icon']) else None
    if full:
        count = fetcher.level(details['root'], [icon_hash] if icon_hash else [])
        if fetcher.missing:
            say(f'  {len(fetcher.missing)} of its {count} files are not in the archive (parts of it may be missing)')
    else:
        # Only what the server checks at publishing: the rest is fetched when the game loads the level
        # (server/windows/archive_proxy.py).
        for sha in [details['root']] + ([icon_hash] if icon_hash else []):
            fetcher.get(sha)
    if not fetcher.path(details['root']).is_file():
        raise ImportError_('the archive does not have its level file')
    if icon_hash and fetcher.path(icon_hash).is_file():
        icon = icon_hash
    elif re.fullmatch(r'[0-9a-fA-F]{1,8}', details['icon']):
        icon = 'g%d' % int(details['icon'], 16)
    else:
        icon = '0'
    try:
        new_id = server.publish(details, icon)
    except ImportError_:
        if icon == '0':
            raise
        new_id = server.publish(details, '0')  # an icon the server doesn't take: none
    if team_pick:
        reply = server.api(f'admin/levels/id/{new_id}/teamPick', {})
        if not reply.get('success'):
            say(f'  (not made a team pick: {reply.get("error", reply)})')
    owner = details['author'] if server.give_to_author(new_id, details['author'], dry, fetcher) else server.name
    say(f'  imported: level {new_id} on the server ("{details["name"]}", {owner}\'s)')
    record(fetcher, details)


def hand_over_all(server, paths, dry):
    """Every level this import published before authors had accounts, handed to its author."""
    levels, skip = [], 0
    while True:
        page = server.api(f'levels/newest?skip={skip}&count=100', method='GET').get('data') or []
        levels += page
        skip += 100
        if len(page) < 100:
            break
    waiting = [level for level in levels if imported_by_us(level)]
    say(f'{len(waiting)} of the server\'s {len(levels)} levels are waiting for their author')
    handed = 0
    for level in waiting:
        author = level['originalPublisher']
        say(f'{level["title"]} (level {level["levelId"]}) by {author}')
        if server.give_to_author(level['levelId'], author, dry, Fetcher(paths.archive)):
            handed += 1
        else:
            say(f'  stays {level["publisher"]["username"]}\'s, marked as {author}\'s')
    say(f'{handed} of {len(waiting)} levels handed to their authors')
    return len(waiting) - handed


def record(fetcher, details):
    """LBP3 Reimagined: the level in the level cache's local index (search, history, favourites, pins)."""
    try:
        import level_cache
        cache = level_cache.LevelCache(fetcher.archive)
        try:
            cache.record_level(details)
            for sha in [details['root']] + ([details['icon'].lower()] if re.fullmatch(r'[0-9a-fA-F]{40}', details['icon'])
                                            else []):
                cache.touch(sha)
        finally:
            cache.close()
    except Exception as error:  # the index is a convenience: never fails an import
        say(f'  (not added to the local level index: {error})')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = parser.add_subparsers(dest='command', required=True)
    find = sub.add_parser('search', help='find levels by name')
    find.add_argument('words', nargs='+')
    add = sub.add_parser('import', help='import levels by id (from search) or zaprit.fish/slot/<id> address')
    add.add_argument('levels', nargs='+')
    top = sub.add_parser('top', help='import the archive\'s most hearted levels')
    top.add_argument('count', type=int)
    top.add_argument('--game', choices=('1', '2', '3'), help='only levels made in LBP1, LBP2 or LBP3')
    for each in (add, top):
        each.add_argument('--full', action='store_true',
                          help='download all of each level\'s files now (by default only its main file and icon; '
                               'the rest when the game loads it)')
        each.add_argument('--team-pick', action='store_true', default=None,
                          help='show the levels in Team Picks (the default for top)')
    authors = sub.add_parser('authors', help='hand the levels imported before to their authors (accounts with the '
                                             'authors\' archived profile pictures)')
    for each in (find, add, top, authors):
        each.add_argument('--server', default=f'http://127.0.0.1:{private_server.REFRESH_PORT}')
        each.add_argument('--dir', default=os.environ.get('LBPPC_PRIVATE_SERVER_DIR', str(private_server.DEFAULT_DIR)),
                          help='the private server\'s folder (default: %(default)s)')
    args = parser.parse_args()

    if args.command == 'search':
        found = search(' '.join(args.words))
        if not found:
            say('No levels found.')
        for level in found:
            say(f'{level["id"]:>9}  {level["name"][:40]:<40}  {level["author"][:16]:<16}  {level["game"]}')
        return

    paths = private_server.Paths(args.dir)
    if not private_server.port_open(private_server.REFRESH_PORT):
        raise SystemExit('The private server is not running: python server/windows/private_server.py start')
    server = Server(args.server, paths)
    failed = 0
    try:
        server.account()
    except ImportError_ as error:
        raise SystemExit(str(error))
    try:
        dry = DryDb(paths.root / 'dry-db-pages')
    except (ImportError_, OSError, ValueError, IndexError, struct.error) as error:
        say(f'The archive\'s database can\'t be read now ({error}): authors get no profile picture')
        dry = None
    if args.command == 'authors':
        left = hand_over_all(server, paths, dry)
        if left:
            raise SystemExit(f'{left} level{"s" if left != 1 else ""} not handed to their author')
        return
    if args.command == 'top':
        say(f'Finding the archive\'s {args.count} most hearted levels')
        levels = [level['id'] for level in most_hearted(args.count, args.game)]
        team_pick = args.team_pick is not False
    else:
        levels = [slot_id(text) for text in args.levels]
        team_pick = bool(args.team_pick)
    for level_id in levels:
        fetcher = Fetcher(paths.archive)
        try:
            import_level(server, fetcher, level_id, args.full, team_pick, dry)
        except (ImportError_, OSError) as error:
            failed += 1
            say(f'  not imported: {error}')
    if failed:
        raise SystemExit(f'{failed} level{"s" if failed != 1 else ""} not imported')


if __name__ == '__main__':
    main()
