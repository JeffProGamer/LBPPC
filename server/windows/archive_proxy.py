#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The private server's front door (docs/private-server.md): the game talks to this on 127.0.0.1:10061 and it passes
every request on to Refresh (127.0.0.1:10062), with two changes:

- Level files on demand. When the game asks for a file (/lbp/r/<hash>) that isn't in the archive folder yet, it is
  fetched from the archive on archive.org first (checked against its SHA-1) and kept there; then Refresh serves it.
  The files that file names are fetched in the background, so the rest of the level is ready when the game asks.
  Imported levels take almost no space until they are played. Files listed in "FOR PS4/manifest.json" are never
  looked for in the archive: Refresh serves those itself.
- The activity feed. Refresh v3.7.2 fails (HTTP 500) on the game's Recent Activity request when it leaves out the
  player's friends or the player (it filters on users it never loaded); the Pod then waited on it. Those two filters
  are dropped from the request, so the feed answers.

Started and stopped by private_server.py; usage: python archive_proxy.py <server folder>
"""
from concurrent.futures import ThreadPoolExecutor
import http.client
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import sys
import threading
import time
import urllib.parse

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / 'tools'))
import private_server  # noqa: E402
import archive_import  # noqa: E402
import level_cache  # noqa: E402  (LBP3 Reimagined: the cache's size cap, pins and index)

RESOURCE = re.compile(r'^/lbp/r/([0-9a-f]{40})$')
# LBP3 Reimagined: the website's pictures (level icons, profile pictures) come from the archive on demand too
API_IMAGE = re.compile(r'^/api/v3/assets/([0-9a-f]{40})/image$')
# LBP3 Reimagined: the website asks for a level's bigger preview image (the archive's "thumbnail", a still image that
# ~163k levels have); this returns its SHA1 (then the site shows it through the normal image route), or null.
THUMB = re.compile(r'^/reimagined/thumb/(\d+)$')
DROPPED_STREAM_FILTERS = ('excludeFriends', 'excludeMyself')
HOP_BY_HOP = {'connection', 'keep-alive', 'proxy-connection', 'transfer-encoding', 'te', 'trailer', 'upgrade',
              'content-length'}


def log(text):
    print(time.strftime('[%H:%M:%S] ') + text, flush=True)


class ManifestHashes:
    """LBP3 Reimagined: the hashes listed in "FOR PS4/manifest.json", which Refresh serves itself (its manifest store,
    set up in refresh/reimagined.json). The archive is not asked for them: it doesn't have them, and asking costs the
    game a long wait on every request. The manifest is read again when it changes (looked at every 2 s at most)."""

    HASH = re.compile(r'"([0-9a-fA-F]{40})"')
    DEFAULT = HERE.parents[2] / 'FOR PS4' / 'manifest.json'

    def __init__(self, refresh_folder):
        self.config = Path(refresh_folder) / 'reimagined.json'
        self.lock = threading.Lock()
        self.hashes = frozenset()
        self.stamp = None
        self.checked = 0.0

    def manifest(self):
        try:
            config = json.loads(self.config.read_text(encoding='utf-8-sig'))
        except (OSError, ValueError):
            config = {}
        if config.get('ManifestEnabled', True) is False:
            return None
        return Path(config.get('ManifestPath') or self.DEFAULT)

    def __contains__(self, sha):
        now = time.monotonic()
        if now - self.checked >= 2:
            with self.lock:
                if now - self.checked >= 2:
                    self.checked = now
                    self.reload()
        return sha in self.hashes

    def reload(self):
        path = self.manifest()
        try:
            stamp = (str(path), path.stat().st_mtime_ns) if path else None
        except OSError:
            stamp = None
        if stamp == self.stamp:
            return
        hashes = frozenset()
        if stamp:
            try:
                hashes = frozenset(h.lower() for h in self.HASH.findall(path.read_text(encoding='utf-8-sig')))
            except OSError as error:
                log(f'Manifest not read ({error}); its files are looked for in the archive too')
        self.stamp, self.hashes = stamp, hashes
        if stamp:
            log(f'Manifest: {len(hashes)} files served by Refresh, not looked for in the archive ({path})')


class Archive:
    """Level files by hash: fetched once, one fetch per hash at a time; dependencies in the background."""

    def __init__(self, folder, manifest=()):
        self.manifest = manifest  # hashes the archive isn't asked for (ManifestHashes)
        self.fetcher = archive_import.Fetcher(folder)
        # LBP3 Reimagined: every file used is noted; past the cap, the files used longest ago go (level_cache.py)
        self.cache = level_cache.LevelCache(folder)
        self.cleaning = threading.Lock()
        self.last_clean = 0.0
        self.locks = {}
        self.locks_lock = threading.Lock()
        self.background = ThreadPoolExecutor(6)
        self.queued = set()

    def lock(self, sha):
        with self.locks_lock:
            return self.locks.setdefault(sha, threading.Lock())

    def ensure(self, sha, follow=True):
        """Makes sure the file is in the folder (False if the archive doesn't have it either)."""
        path = self.fetcher.path(sha)
        if not path.is_file():
            if sha in self.fetcher.missing or sha in self.manifest:
                return False
            with self.lock(sha):
                if not path.is_file():
                    started = time.monotonic()
                    data = self.fetcher.get(sha)
                    if data is None:
                        log(f'{sha}: not in the archive')
                        return False
                    log(f'{sha}: fetched from the archive ({len(data)} bytes, {time.monotonic() - started:.1f} s)')
                    self.clean_soon()
        self.cache.touch(sha)
        if follow:
            self.prefetch(sha)
        return True

    def clean_soon(self):
        """Keeps the cache within its cap, in the background and at most every 30 seconds (files in use stay)."""
        now = time.monotonic()
        if now - self.last_clean < 30 or not self.cleaning.acquire(blocking=False):
            return
        self.last_clean = now

        def run():
            try:
                deleted, freed = self.cache.clean()
                if deleted:
                    log(f'Level cache over its cap: {deleted} files used longest ago removed ({freed / 1e6:.0f} MB)')
            except Exception as error:  # the cache never stops the game's requests
                log(f'Level cache clean-up failed: {error}')
            finally:
                self.cleaning.release()
        self.background.submit(run)

    def prefetch(self, sha):
        """Fetches what the file names, and what those name, in the background."""
        try:
            data = self.fetcher.path(sha).read_bytes()
        except OSError:
            return
        for dep in archive_import.dependencies(data):
            if dep not in self.queued and dep not in self.manifest and not self.fetcher.path(dep).is_file():
                self.queued.add(dep)
                self.background.submit(self.ensure, dep, True)


class Proxy(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    archive: Archive = None
    dry_db: Path = None  # the archive's database (archive-db/dry.db), for a level's bigger preview image
    upstream = ('127.0.0.1', private_server.REFRESH_INTERNAL_PORT)

    def serve_thumbnail(self, level_id):
        """The level's archived "thumbnail" (a still preview image) SHA1, or null. The site then shows it through the
        normal image route; the level's own id is the archive slot id (a primary-key lookup, so this is instant)."""
        import sqlite3
        thumbnail = None
        try:
            if self.dry_db and self.dry_db.is_file():
                connection = sqlite3.connect(f'file:{self.dry_db.as_posix()}?mode=ro&immutable=1', uri=True, timeout=5)
                try:
                    row = connection.execute('SELECT thumbnail FROM slot WHERE id = ?', (level_id,)).fetchone()
                finally:
                    connection.close()
                if row and isinstance(row[0], (bytes, bytearray)) and len(row[0]) == 20:
                    thumbnail = row[0].hex()
        except Exception:  # a preview is a nicety; never error the page
            thumbnail = None
        payload = json.dumps({'thumbnail': thumbnail}).encode()
        self.send_response(200)
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Content-Type', 'application/json')
        self.send_header('Cache-Control', 'max-age=86400')
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(payload)

    def log_message(self, *_args):
        pass

    def body(self):
        if self.headers.get('Transfer-Encoding', '').lower() == 'chunked':
            data = b''
            while True:
                size = int(self.rfile.readline().split(b';')[0].strip() or b'0', 16)
                if not size:
                    self.rfile.readline()
                    return data
                data += self.rfile.read(size)
                self.rfile.readline()
        length = int(self.headers.get('Content-Length') or 0)
        return self.rfile.read(length) if length else b''

    def forward(self):
        body = self.body()
        target = self.path
        parts = urllib.parse.urlsplit(target)
        match = RESOURCE.match(parts.path)
        image = API_IMAGE.match(parts.path)
        if self.command == 'OPTIONS' and (parts.path.startswith('/api/v3/') or parts.path.startswith('/reimagined/')):
            # A browser's preflight, from the LBP3 Reimagined website: reading the API from a page on the internet
            # is allowed (it is read-only to it), including this PC's address (Private Network Access)
            self.send_response(204)
            self.send_header('Access-Control-Allow-Origin', '*')
            self.send_header('Access-Control-Allow-Methods', 'GET, HEAD, OPTIONS')
            self.send_header('Access-Control-Allow-Headers', 'Content-Type')
            self.send_header('Access-Control-Allow-Private-Network', 'true')
            self.send_header('Access-Control-Max-Age', '600')
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        thumb = THUMB.match(parts.path)
        if thumb and self.command in ('GET', 'HEAD'):
            self.serve_thumbnail(int(thumb.group(1)))
            return
        if match and self.command in ('GET', 'HEAD'):
            self.archive.ensure(match.group(1))
        elif image and self.command in ('GET', 'HEAD'):
            self.archive.ensure(image.group(1), follow=False)
        elif parts.path == '/lbp/stream' and parts.query:
            query = [(k, v) for k, v in urllib.parse.parse_qsl(parts.query, keep_blank_values=True)
                     if k not in DROPPED_STREAM_FILTERS]
            target = urllib.parse.urlunsplit(('', '', parts.path, urllib.parse.urlencode(query), ''))
        headers = {k: v for k, v in self.headers.items() if k.lower() not in HOP_BY_HOP}
        if body or self.command in ('POST', 'PUT', 'PATCH'):
            headers['Content-Length'] = str(len(body))
        try:
            connection = http.client.HTTPConnection(*self.upstream, timeout=120)
            connection.request(self.command, target, body=body or None, headers=headers)
            reply = connection.getresponse()
            data = reply.read()
        except OSError as error:
            log(f'{self.command} {parts.path}: Refresh did not answer ({error})')
            self.send_response(502)
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        self.send_response_only(reply.status, reply.reason)
        for key, value in reply.getheaders():
            if key.lower() not in HOP_BY_HOP:
                self.send_header(key, value)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(data)
        connection.close()

    do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = do_HEAD = do_OPTIONS = forward


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    paths = private_server.Paths(sys.argv[1])
    paths.archive.mkdir(parents=True, exist_ok=True)
    Proxy.archive = Archive(paths.archive, ManifestHashes(paths.refresh))
    Proxy.dry_db = paths.root / 'archive-db' / 'dry.db'
    Proxy.archive.clean_soon()

    def index_server_levels():  # levels imported before the index: added once Refresh answers
        time.sleep(3)
        try:
            cache = level_cache.LevelCache(paths.archive)
            try:
                level_cache.sync(cache, f'http://127.0.0.1:{private_server.REFRESH_INTERNAL_PORT}', say=log)
            finally:
                cache.close()
        except Exception as error:
            log(f'Level index: the server\'s levels not added ({error})')
    threading.Thread(target=index_server_levels, daemon=True).start()
    server = ThreadingHTTPServer(('127.0.0.1', private_server.REFRESH_PORT), Proxy)
    server.daemon_threads = True
    log(f'Listening on 127.0.0.1:{private_server.REFRESH_PORT}; Refresh on 127.0.0.1:'
        f'{private_server.REFRESH_INTERNAL_PORT}; level files in {paths.archive}')
    server.serve_forever()


if __name__ == '__main__':
    main()
