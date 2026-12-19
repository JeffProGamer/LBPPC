#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A private LittleBigPlanet server on this PC for LBPPC: Refresh (levels, profiles) with its PostgreSQL database,
reachable from this PC only (127.0.0.1). Archived community levels are added with tools/archive_import.py.
docs/private-server.md says how to use it.

usage: python server/windows/private_server.py setup|start|stop|status [--dir <folder>]
       python server/windows/private_server.py player <online name>   (the player's account, once)

The server's files (Refresh, PostgreSQL, the database, imported level files) live in one folder outside the
repository, by default LBPPC-private-server beside it.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import sys
import time
import urllib.request
import zipfile

REPO = Path(__file__).resolve().parents[2]
DEFAULT_DIR = REPO.parent / 'LBPPC-private-server'

REFRESH_PORT = 10061           # what the game talks to: archive_proxy.py, which passes requests on to Refresh
REFRESH_INTERNAL_PORT = 10062  # Refresh itself
DB_PORT = 54329  # not PostgreSQL's usual 5432, so another PostgreSQL on this PC is left alone
DB_NAME = DB_USER = 'refresh'

# What setup downloads (the versions this was tested with), checked against these SHA-256s.
DOWNLOADS = {
    'refresh': ('https://github.com/LittleBigRefresh/Refresh/releases/download/v3.7.2/Refresh_for_Windows_x64.zip',
                'Refresh_for_Windows_x64.zip',
                '16e417a26631200d3efb4d6fdce274c82203c42ecd35992c779f812bbc60e09d'),
    'pgsql': ('https://get.enterprisedb.com/postgresql/postgresql-17.7-1-windows-x64-binaries.zip',
              'postgresql-17.7-1-windows-x64-binaries.zip',
              '2aacc055d9bac49763ac0164759c13866bc0235123d7ffdbb6a6aaa20dc25d9a'),
}

NO_WINDOW = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0


class Paths:
    def __init__(self, root):
        self.root = Path(root).resolve()
        self.downloads = self.root / 'downloads'
        self.refresh = self.root / 'refresh'
        self.refresh_exe = self.refresh / ('Refresh.GameServer.exe' if os.name == 'nt' else 'Refresh.GameServer')
        self.pgsql = self.root / 'pgsql'
        self.pgbin = self.pgsql / 'bin'
        self.pgdata = self.root / 'pgdata'
        # Level files from the archive, by hash (Refresh's DryArchive): LBP3 Reimagined's level cache
        # (tools/level_cache.py: a size cap, pins, a local index), beside the checkout unless LBPPC_LEVEL_CACHE says.
        self.archive = Path(os.environ.get('LBPPC_LEVEL_CACHE') or REPO.parent / 'level_cache').resolve()
        self.old_archive = self.root / 'archive'  # where it was before: moved on the next start
        self.logs = self.root / 'logs'
        self.secrets = self.root / 'server.json'  # the database password and the importer account

    def pg(self, name):
        return str(self.pgbin / (name + ('.exe' if os.name == 'nt' else '')))


def say(text):
    print(text, flush=True)


def port_open(port, host='127.0.0.1'):
    with socket.socket() as sock:
        sock.settimeout(0.5)
        return sock.connect_ex((host, port)) == 0


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as file:
        for block in iter(lambda: file.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def fetch(paths, key):
    url, name, expected = DOWNLOADS[key]
    target = paths.downloads / name
    if target.is_file() and sha256(target) == expected:
        return target
    paths.downloads.mkdir(parents=True, exist_ok=True)
    say(f'Downloading {url}')
    partial = target.with_suffix('.part')
    with urllib.request.urlopen(url, timeout=60) as reply, open(partial, 'wb') as out:
        shutil.copyfileobj(reply, out, 1 << 20)
    if sha256(partial) != expected:
        partial.unlink()
        raise SystemExit(f'{name}: the download is not the file this was tested with (SHA-256 differs); stopped.')
    partial.replace(target)
    return target


def extract(zip_path, target, prefixes=('',)):
    """Unpacks the zip's files under these prefixes into target, leaving files already there at the same size (a
    resumed unpack: an antivirus may still hold a freshly written .exe)."""
    with zipfile.ZipFile(zip_path) as archive:
        for info in archive.infolist():
            if info.is_dir() or not info.filename.startswith(prefixes):
                continue
            path = target / info.filename
            if path.is_file() and path.stat().st_size == info.file_size:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(info) as source, open(path, 'wb') as out:
                shutil.copyfileobj(source, out, 1 << 20)


def unpack(paths):
    marker = paths.root / '.unpacked'
    if marker.is_file():
        return
    extract(fetch(paths, 'refresh'), paths.refresh)
    # Only PostgreSQL's server and its tools: not pgAdmin, the docs or the debug symbols.
    extract(fetch(paths, 'pgsql'), paths.root, ('pgsql/bin/', 'pgsql/lib/', 'pgsql/share/'))
    marker.write_text('Refresh v3.7.2, PostgreSQL 17.7\n', encoding='utf-8')


def load_secrets(paths):
    try:
        return json.loads(paths.secrets.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}


def save_secrets(paths, values):
    paths.secrets.write_text(json.dumps(values, indent=2), encoding='utf-8')


def write_json(path, values):
    """Merges values into a Refresh config file (keeping keys Refresh added)."""
    try:
        current = json.loads(path.read_text(encoding='utf-8-sig'))
    except (OSError, ValueError):
        current = {}
    current.update(values)
    path.write_text(json.dumps(current, indent=2), encoding='utf-8')


def write_refresh_config(paths, db_password):
    base = f'http://127.0.0.1:{REFRESH_PORT}'
    write_json(paths.refresh / 'bunkum.json', {
        'Version': 4, 'ExternalUrl': base, 'ListenHost': '127.0.0.1', 'ListenPort': REFRESH_INTERNAL_PORT,
        'ThreadCount': 4, 'UseForwardedIp': False})
    write_json(paths.refresh / 'db.json', {
        'Version': 1, 'PreferConnectionStringEnvironmentVariable': False,
        'ConnectionString': f'Database={DB_NAME};Username={DB_USER};Password={db_password};'
                            f'Host=127.0.0.1;Port={DB_PORT}'})
    # The settings LBPPC's game needs (docs/online.md): its login tickets are not signed by Sony, it has no Patchwork,
    # and it signs requests with the community servers' key.
    game = json.loads((REPO / 'server' / 'linux' / 'refresh' / 'refreshGameServer.json').read_text(encoding='utf-8'))
    game.update({
        'InstanceName': 'LBPPC private server',
        'InstanceDescription': 'A private LittleBigPlanet server on this PC, with levels from the archive.',
        'WebExternalUrl': base, 'GameConfigStorageUrl': base + '/lbp',
        'UseTicketVerification': False, 'EnforcePatchwork': False, 'RequireGameLoginToRegister': False,
        'RegistrationEnabled': True, 'PermitShowingOnlineUsers': True})
    write_json(paths.refresh / 'refreshGameServer.json', game)
    # Archived levels' files: kept in the level cache, <cache>/<h01>/<h23>/<hash> (tools/level_cache.py).
    write_json(paths.refresh / 'dry.json', {
        'Version': 1, 'Enabled': True, 'Location': str(paths.archive).replace('\\', '/') + '/',
        'UseFolderNames': False})


def psql(paths, sql, password, database='postgres'):
    env = dict(os.environ, PGPASSWORD=password)
    return subprocess.run([paths.pg('psql'), '-h', '127.0.0.1', '-p', str(DB_PORT), '-U', 'postgres', '-d', database,
                           '-v', 'ON_ERROR_STOP=1', '-tAc', sql], env=env, capture_output=True, text=True,
                          creationflags=NO_WINDOW)


def start_database(paths):
    if port_open(DB_PORT):
        return
    paths.logs.mkdir(parents=True, exist_ok=True)
    say('Starting PostgreSQL (127.0.0.1:%d)' % DB_PORT)
    subprocess.run([paths.pg('pg_ctl'), 'start', '-w', '-D', str(paths.pgdata), '-l', str(paths.logs / 'postgres.log'),
                    '-o', f'-p {DB_PORT} -c listen_addresses=127.0.0.1'], check=True, creationflags=NO_WINDOW,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)  # the server
    # keeps whatever handles pg_ctl had: never this script's own output, or a pipe reading it never ends.


def setup(paths, _args):
    paths.root.mkdir(parents=True, exist_ok=True)
    unpack(paths)
    values = load_secrets(paths)
    if not (paths.pgdata / 'PG_VERSION').is_file():
        values['postgres_password'] = secrets.token_urlsafe(18)
        values['db_password'] = secrets.token_hex(16)  # letters and digits only: it goes in a connection string
        pwfile = paths.root / 'pwfile.tmp'
        pwfile.write_text(values['postgres_password'], encoding='utf-8')
        try:
            say('Creating the database')
            subprocess.run([paths.pg('initdb'), '-D', str(paths.pgdata), '-U', 'postgres', '-E', 'UTF8',
                            '--auth=scram-sha-256', f'--pwfile={pwfile}', '--locale=C'], check=True,
                           creationflags=NO_WINDOW, stdout=subprocess.DEVNULL)
        finally:
            pwfile.unlink(missing_ok=True)
        save_secrets(paths, values)
    start_database(paths)
    if psql(paths, f"SELECT 1 FROM pg_roles WHERE rolname='{DB_USER}'", values['postgres_password']).stdout.strip() != '1':
        for sql in (f"CREATE USER {DB_USER} WITH PASSWORD '{values['db_password']}'",
                    f'CREATE DATABASE {DB_NAME} OWNER {DB_USER}'):
            result = psql(paths, sql, values['postgres_password'])
            if result.returncode:
                raise SystemExit(f'PostgreSQL: {result.stderr.strip()}')
    paths.archive.mkdir(parents=True, exist_ok=True)
    write_refresh_config(paths, values['db_password'])
    say(f'Set up in {paths.root}. Start it with: python server/windows/private_server.py start')


def read_pid(paths, name):
    try:
        return int((paths.root / f'{name}.pid').read_text())
    except (OSError, ValueError):
        return None


def kill(paths, name):
    pid = read_pid(paths, name)
    if not pid:
        return False
    if os.name == 'nt':
        subprocess.run(['taskkill', '/PID', str(pid), '/T', '/F'], capture_output=True, creationflags=NO_WINDOW)
    else:
        try:
            os.kill(pid, 15)
        except OSError:
            pass
    (paths.root / f'{name}.pid').unlink(missing_ok=True)
    return True


def launch(paths, name, command, cwd, console, env=None):
    paths.logs.mkdir(parents=True, exist_ok=True)
    if console and os.name == 'nt':
        process = subprocess.Popen(command, cwd=cwd, env=env, creationflags=subprocess.CREATE_NEW_CONSOLE)
    else:
        log = open(paths.logs / f'{name}.log', 'ab')
        process = subprocess.Popen(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT,
                                   stdin=subprocess.DEVNULL, creationflags=NO_WINDOW)
    (paths.root / f'{name}.pid').write_text(str(process.pid))
    return process


def wait_for(process, port, name, paths, seconds=120):
    for _ in range(seconds):
        if port_open(port):
            return
        if process.poll() is not None:
            raise SystemExit(f'{name} stopped (exit code {process.returncode}); see {paths.logs / (name + ".log")}')
        time.sleep(1)
    raise SystemExit(f'{name} did not open its port within {seconds} s; see {paths.logs / (name + ".log")}')


def move_old_archive(paths):
    """A server set up before the level cache kept its files in <dir>/archive: they move into the cache folder (only
    files the cache doesn't have yet; the old folder is removed once empty)."""
    old = paths.old_archive
    if not old.is_dir() or old.resolve() == paths.archive:
        return
    paths.archive.mkdir(parents=True, exist_ok=True)
    moved = 0
    for path in old.glob('*/*/*'):
        if path.is_file() and len(path.name) == 40:
            target = paths.archive / path.relative_to(old)
            if target.exists():
                path.unlink()
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.move(str(path), str(target))
            moved += 1
    for folder in sorted((p for p in old.rglob('*') if p.is_dir()), key=lambda p: -len(p.parts)):
        try:
            folder.rmdir()
        except OSError:
            pass
    try:
        old.rmdir()
    except OSError:
        pass
    if moved:
        say(f'Moved {moved} archived level files into the level cache ({paths.archive})')


def start(paths, args):
    if not paths.refresh_exe.is_file() or not (paths.pgdata / 'PG_VERSION').is_file():
        raise SystemExit('Not set up yet: python server/windows/private_server.py setup')
    (paths.root / 'keeper.paused').unlink(missing_ok=True)  # the keeper (if any) looks after it again
    values = load_secrets(paths)
    move_old_archive(paths)
    write_refresh_config(paths, values['db_password'])  # a server set up before the proxy: Refresh moves to its port
    start_database(paths)
    if not port_open(REFRESH_INTERNAL_PORT):
        say(f'Starting Refresh (127.0.0.1:{REFRESH_INTERNAL_PORT})')
        # A Refresh built with lbppc-refresh-security.patch accepts no game login unless shadNet can vouch for the
        # player, and no shadNet runs with this local server: the check is off. That is only safe because Refresh,
        # the proxy and PostgreSQL listen on 127.0.0.1. Stock Refresh ignores the variable.
        env = dict(os.environ)
        env.setdefault('LBPPC_SHADNET_CHECK_URL', 'off')
        wait_for(launch(paths, 'refresh', [str(paths.refresh_exe)], paths.refresh, args.console, env),
                 REFRESH_INTERNAL_PORT, 'refresh', paths)
    if not port_open(REFRESH_PORT):
        say(f'Starting the archive proxy (http://127.0.0.1:{REFRESH_PORT})')
        python = Path(sys.executable)
        quiet = python.with_name('pythonw.exe')
        command = [str(quiet if quiet.is_file() and not args.console else python), '-u',
                   str(Path(__file__).with_name('archive_proxy.py')), str(paths.root)]
        wait_for(launch(paths, 'proxy', command, Path(__file__).parent, args.console), REFRESH_PORT, 'proxy', paths, 30)
    # LBP3 Reimagined: the manifest's giveaway level, published and a Team Pick (never stops the start)
    try:
        feed = subprocess.run([sys.executable, str(Path(__file__).with_name('reimagined_feed.py'))],
                              capture_output=True, text=True, timeout=600, creationflags=NO_WINDOW)
        lines = (feed.stdout + feed.stderr).strip().splitlines()
        if lines:
            say(lines[-1])
    except (OSError, subprocess.SubprocessError) as error:
        say(f'Giveaway level not featured: {error}')
    say(f'Ready: http://127.0.0.1:{REFRESH_PORT}. In LBPPC: lbppc.ini private_server=http://127.0.0.1:{REFRESH_PORT} '
        '(docs/private-server.md).')


def keep(paths, args):
    """LBP3 Reimagined: keeps the server running (Task Scheduler starts this at sign-in, outside any app): every minute,
    any part that isn't answering is started again. `stop` pauses it (keeper.paused) until the next `start`."""
    import datetime
    lock = paths.root / 'keeper.pid'
    try:
        other = int(lock.read_text())
        if other != os.getpid() and subprocess.run(['tasklist', '/FI', f'PID eq {other}', '/NH'], capture_output=True,
                                                   text=True, creationflags=NO_WINDOW).stdout.count(str(other)):
            raise SystemExit('Another keeper is running')
    except (OSError, ValueError):
        pass
    lock.write_text(str(os.getpid()))
    paths.logs.mkdir(parents=True, exist_ok=True)

    def note(text):
        with open(paths.logs / 'keeper.log', 'a', encoding='utf-8') as log:
            log.write(datetime.datetime.now().strftime('[%Y-%m-%d %H:%M:%S] ') + text + '\n')

    note(f'Keeper started (pid {os.getpid()})')
    while True:
        if not (paths.root / 'keeper.paused').exists():
            down = [name for name, port in (('PostgreSQL', DB_PORT), ('Refresh', REFRESH_INTERNAL_PORT),
                                            ('proxy', REFRESH_PORT)) if not port_open(port)]
            if down:
                note(f'Not answering: {", ".join(down)}; starting')
                try:
                    start(paths, argparse.Namespace(console=False, keeper=True))
                    note('Running again')
                except (SystemExit, Exception) as error:  # try again next minute
                    note(f'Start failed: {error}')
        time.sleep(60)


def stop(paths, _args):
    (paths.root / 'keeper.paused').write_text('stopped with private_server.py stop; start resumes the keeper\n')
    if kill(paths, 'proxy'):
        say('Archive proxy stopped')
    if kill(paths, 'refresh'):
        say('Refresh stopped')
    if (paths.pgdata / 'postmaster.pid').is_file():
        subprocess.run([paths.pg('pg_ctl'), 'stop', '-w', '-m', 'fast', '-D', str(paths.pgdata)],
                       creationflags=NO_WINDOW, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)
        say('PostgreSQL stopped')


def status(paths, _args):
    def state(port):
        return 'running' if port_open(port) else 'stopped'
    say(f'Folder:     {paths.root}')
    say(f'PostgreSQL: {state(DB_PORT)} (127.0.0.1:{DB_PORT})')
    say(f'Refresh:    {state(REFRESH_INTERNAL_PORT)} (127.0.0.1:{REFRESH_INTERNAL_PORT})')
    say(f'Proxy:      {state(REFRESH_PORT)} (http://127.0.0.1:{REFRESH_PORT}, what the game uses)')
    files = [p for p in paths.archive.rglob('*') if p.is_file()] if paths.archive.is_dir() else []
    size = sum(p.stat().st_size for p in files) / 1e6
    say(f'Archive:    {len(files)} level files, {size:.1f} MB, in {paths.archive}')


def player(paths, args):
    """The player's account on the server: the name LBPPC signs in with (lbppc.ini private_server_name, or the
    launcher's online name). Its password is for Refresh's website only; the game needs none here."""
    if not args.name:
        raise SystemExit('usage: private_server.py player <online name>')
    if not port_open(REFRESH_PORT):
        raise SystemExit('Start the server first: python server/windows/private_server.py start')
    sys.path.insert(0, str(REPO / 'scripts'))
    import online_accounts
    if not __import__('re').fullmatch(online_accounts.NAME_PATTERN, args.name):
        raise SystemExit('An online name is 3 to 16 letters, digits, - or _.')
    password = secrets.token_urlsafe(12)
    try:
        online_accounts.create_refresh_account(f'http://127.0.0.1:{REFRESH_PORT}', args.name, password,
                                               online_accounts.placeholder_email(args.name))
    except online_accounts.AccountError as error:
        raise SystemExit(f'Not made: {error}')
    values = load_secrets(paths)
    values.setdefault('players', {})[args.name] = password
    save_secrets(paths, values)
    say(f'Made {args.name}. In lbppc.ini: private_server=http://127.0.0.1:{REFRESH_PORT} and '
        f'private_server_name={args.name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('command', choices=('setup', 'start', 'stop', 'status', 'player', 'keep'))
    parser.add_argument('name', nargs='?', help='player: the online name')
    parser.add_argument('--dir', default=os.environ.get('LBPPC_PRIVATE_SERVER_DIR', str(DEFAULT_DIR)),
                        help='the server\'s folder (default: %(default)s)')
    parser.add_argument('--console', action='store_true', help='start: show Refresh\'s log in a window of its own')
    args = parser.parse_args()
    paths = Paths(args.dir)
    {'setup': setup, 'start': start, 'stop': stop, 'status': status, 'player': player,
     'keep': keep}[args.command](paths, args)


if __name__ == '__main__':
    main()
