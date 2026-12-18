#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""LBP3 Reimagined: puts the whole archive of LittleBigPlanet's online levels on the private server at once: every
level (about 10.45 million) and every creator (about 2.1 million) from the archive's database, dry.db
(archive.org/details/dry23db, 2.65 GB), as Refresh's own rows. Only metadata is loaded: a level's files are fetched
from the archive the first time the game asks for them (archive_proxy.py), so the disk holds what is played.

- Every creator gets an account by their name, with the profile they had: picture, planet, yay/boo faces, Earth
  location and the date of their first level; its profile line says the server made it for them. Anyone who signs in
  with that name (a name that matches) has that account and its levels. A player who already has an account here
  with a creator's name gets that creator's levels and profile (what they haven't set themselves) added to it.
- Every level keeps its archive ID, title, description, icon, location on the Earth, game, player counts, dates,
  hearts, plays, thumbs and team pick, and belongs to its creator's account.
- What the archive never had stays out: photos, reviews, comments (only their counts), and story progress (that was
  saved on each console, never on the servers).

The data goes into a database of its own (default refresh_archive, made from the server's database), so the server
keeps running on its own database until it is swapped in. All of it, in one go (the server builds its own archive
database; it is only stopped for the few seconds of the swap):

  python server/windows/archive_catalog.py build

Or step by step:

  python server/windows/archive_catalog.py download  dry.db from archive.org (2.65 GB, resumable, SHA-1 checked)
  python server/windows/archive_catalog.py load [--db <dry.db>] [--into refresh_archive] [--limit N]
  python server/windows/archive_catalog.py swap      refresh <-> refresh_archive (Refresh must be stopped)

The swap keeps the old database as refresh_pre_archive: swapping back is the rollback.
"""
import argparse
import bisect
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import private_server  # noqa: E402

USERNAME = re.compile(r'[A-Za-z0-9_-]{3,16}')  # Refresh's (CommonPatterns.UsernameRegex)
ARCHIVE_DATE = datetime.datetime(2023, 2, 16, tzinfo=datetime.timezone.utc)
BIOGRAPHY = ('{name} on LittleBigPlanet, as archived in February 2023. This server made this account for their '
             'levels; signing in as {name} uses it.')
SERVER_ACCOUNTS = re.compile(r'ArchiveImport\d*')
LEVEL_STATISTICS_VERSION = 4  # Refresh.Database GameDatabaseContext.LevelStatisticsVersion
USER_STATISTICS_VERSION = 2   # ... UserStatisticsVersion
LOCATION = 65535              # dry.db's UINT16 locations, as the game's
# The most hearted levels and creators, and the newest players, sorted by the database (the site and the game).
EXTRA_INDEXES = ('CREATE INDEX IF NOT EXISTS "IX_Reimagined_LevelStatistics_Hearts" ON "GameLevelStatistics" '
                 '("FavouriteCount" DESC) WHERE "FavouriteCount" > 0;\n'
                 'CREATE INDEX IF NOT EXISTS "IX_Reimagined_UserStatistics_Hearts" ON "GameUserStatistics" '
                 '("FavouriteCount" DESC) WHERE "FavouriteCount" > 0;\n'
                 'CREATE INDEX IF NOT EXISTS "IX_Reimagined_GameUsers_JoinDate" ON "GameUsers" ("JoinDate" DESC);\n'
                 # the game's lists (highest rated, most played, thumbs...), its banned-user and active-user checks,
                 # and the statistics job as Refresh writes it (with "OR Version IS NULL")
                 + ''.join(f'CREATE INDEX IF NOT EXISTS "IX_Reimagined_LevelStatistics_{c}" ON "GameLevelStatistics" '
                           f'("{c}" DESC) WHERE "{c}" > 0;\n'
                           for c in ('Karma', 'UniquePlayCount', 'PlayCount', 'YayCount', 'CompletionCount')) +
                 'CREATE INDEX IF NOT EXISTS "IX_Reimagined_GameUsers_Role" ON "GameUsers" ("Role") WHERE "Role" <> 0;\n'
                 'CREATE INDEX IF NOT EXISTS "IX_Reimagined_GameUsers_LastLoginDate" ON "GameUsers" ("LastLoginDate" DESC);\n'
                 'CREATE INDEX IF NOT EXISTS "IX_Reimagined_LevelStatistics_Due2" ON "GameLevelStatistics" ("LevelId") '
                 'WHERE "RecalculateAt" IS NOT NULL OR "Version" <> 4 OR "Version" IS NULL;\n'
                 'CREATE INDEX IF NOT EXISTS "IX_Reimagined_UserStatistics_Due2" ON "GameUserStatistics" ("UserId") '
                 'WHERE "RecalculateAt" IS NOT NULL OR "Version" <> 2 OR "Version" IS NULL;\n')
# PostgreSQL's defaults (128 MB of cache) are far too small for a 10 GB database; these take effect on the next start.
TUNING = ("shared_buffers = '3GB'", "effective_cache_size = '10GB'", "work_mem = '32MB'", "maintenance_work_mem = '512MB'",
          "random_page_cost = 1.1", "jit = off", "max_parallel_workers_per_gather = 4")


def say(text):
    print(time.strftime('[%H:%M:%S] ') + text, flush=True)


def text(value):
    """A value in PostgreSQL's COPY text format."""
    if value is None:
        return '\\N'
    if isinstance(value, bool):
        return 't' if value else 'f'
    value = str(value).replace('\x00', '')
    return value.replace('\\', '\\\\').replace('\t', '\\t').replace('\n', '\\n').replace('\r', '\\r')


def row(*values):
    return '\t'.join(text(v) for v in values) + '\n'


def resource(blob, allow_guid=True):
    """A dry.db resource reference as Refresh writes it: a SHA-1 (hex), g and a GUID, or 0 for none."""
    if isinstance(blob, bytes) and len(blob) == 20 and any(blob):
        return blob.hex()
    if allow_guid and isinstance(blob, bytes) and len(blob) == 4 and int.from_bytes(blob, 'big'):
        return 'g%d' % int.from_bytes(blob, 'big')
    return '0'


def when(milliseconds):
    if not milliseconds:
        return ARCHIVE_DATE
    try:
        return datetime.datetime.fromtimestamp(milliseconds / 1000, datetime.timezone.utc)
    except (OverflowError, OSError, ValueError):
        return ARCHIVE_DATE


def stamp(moment):
    return moment.isoformat()


def count32(value):
    """A count for Refresh's integer columns: the archive has a few impossible ones (4,000,000,000 thumbs)."""
    return max(-2**31, min(2**31 - 1, int(value or 0)))


def object_id(name):
    """A stable 12-byte ObjectId for a creator: the archive's date, then a hash of the name."""
    return '%08x' % int(ARCHIVE_DATE.timestamp()) + hashlib.sha1(('archive:' + name).encode()).hexdigest()[:16]


def game_version(game):
    # dry.db slot.game: 0 LBP1, 1 LBP2, 2 LBP3 (PS3), 3 LBP3 (PS4); Refresh: 0 LBP1, 1 LBP2, 2 LBP3
    return {0: 0, 1: 1}.get(game, 2)


class Postgres:
    def __init__(self, paths):
        self.paths = paths
        self.password = private_server.load_secrets(paths)['postgres_password']

    def query(self, sql, database):
        result = private_server.psql(self.paths, sql, self.password, database)
        if result.returncode != 0:
            raise SystemExit(f'PostgreSQL: {result.stderr.strip()[:500]}')
        return [line.split('|') for line in result.stdout.splitlines() if line]

    def stream(self, database):
        env = dict(os.environ, PGPASSWORD=self.password)
        return subprocess.Popen([self.paths.pg('psql'), '-h', '127.0.0.1', '-p', str(private_server.DB_PORT),
                                 '-U', 'postgres', '-d', database, '-v', 'ON_ERROR_STOP=1', '-q', '-f', '-'],
                                stdin=subprocess.PIPE, env=env, text=True, encoding='utf-8',
                                creationflags=private_server.NO_WINDOW)


def load(paths, args):
    db = Postgres(paths)
    dry = sqlite3.connect(f'file:{Path(args.db).as_posix()}?mode=ro&immutable=1', uri=True)
    dry.text_factory = lambda b: b.decode('utf-8', 'replace')
    limit = f' LIMIT {int(args.limit)}' if args.limit else ''

    if db.query(f"SELECT 1 FROM pg_database WHERE datname='{args.into}'", 'postgres'):
        raise SystemExit(f'{args.into} already exists: drop it first (DROP DATABASE "{args.into}")')
    # A copy of the server's database as it is now (pg_dump works while Refresh runs; what happens on the server
    # after this is not in the copy)
    say(f'Copying the server\'s database into {args.into}')
    db.query(f'CREATE DATABASE "{args.into}" OWNER refresh', 'postgres')
    env = dict(os.environ, PGPASSWORD=db.password)
    connect = ['-h', '127.0.0.1', '-p', str(private_server.DB_PORT), '-U', 'postgres']
    dump = subprocess.Popen([paths.pg('pg_dump'), *connect, '--no-owner', 'refresh'], stdout=subprocess.PIPE, env=env,
                            creationflags=private_server.NO_WINDOW)
    restore = subprocess.run([paths.pg('psql'), *connect, '-q', '-v', 'ON_ERROR_STOP=1', '-d', args.into],
                             stdin=dump.stdout, env=env, capture_output=True, creationflags=private_server.NO_WINDOW)
    dump.stdout.close()
    if dump.wait() != 0 or restore.returncode != 0:
        raise SystemExit(f'Copying the database failed: {restore.stderr.decode("utf-8", "replace")[-400:]}')
    # The copy's tables belong to Refresh's role, as in the original
    db.query("DO $$ DECLARE r record; BEGIN "
             "FOR r IN SELECT c.relname, c.relkind FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace "
             "WHERE n.nspname = 'public' AND c.relkind IN ('r', 'v', 'm') LOOP "
             "EXECUTE format('ALTER %s public.%I OWNER TO refresh', "
             "CASE r.relkind WHEN 'S' THEN 'SEQUENCE' WHEN 'v' THEN 'VIEW' WHEN 'm' THEN 'MATERIALIZED VIEW' "
             "ELSE 'TABLE' END, r.relname); END LOOP; "
             "ALTER SCHEMA public OWNER TO refresh; END $$", args.into)

    # What is there already
    users = {}  # lower name -> (UserId, Username)
    for user_id, name, lower in db.query('SELECT "UserId","Username","UsernameLower" FROM "GameUsers"', args.into):
        users[lower] = (user_id, name)
    made = set(private_server.load_secrets(paths).get('archive_authors', []))
    levels = db.query('SELECT "LevelId","RootResource",coalesce("PublisherUserId",\'\'),'
                      'coalesce("OriginalPublisher",\'\') FROM "GameLevels"', args.into)
    taken_ids = {int(level[0]) for level in levels}
    existing_roots = {level[1]: level for level in levels}
    server_ids = {uid for lower, (uid, name) in users.items() if SERVER_ACCOUNTS.fullmatch(name) or name in made}
    names_by_id = {uid: name for lower, (uid, name) in users.items()}

    # Real dates: levels the archive saved only partly (got = 2) have none, but level IDs were given out in time
    # order, so theirs is estimated from the nearest level before them that has one.
    say('Dating the levels (IDs in time order)')
    marks = []  # (id, firstPublished), rising
    for slot_id, first in dry.execute('SELECT id, firstPublished FROM slot WHERE firstPublished > 0 ORDER BY id'):
        if not marks or (slot_id - marks[-1][0] >= 500 and first >= marks[-1][1]):
            marks.append((slot_id, first))
    mark_ids = [m[0] for m in marks]

    def estimated(slot_id):
        at = bisect.bisect_right(mark_ids, slot_id) - 1
        return marks[max(at, 0)][1] if marks else None

    say('Counting each creator\'s levels')
    per_creator = {}  # name -> (levels, first published, last updated)
    for name, count, first, last, first_id in dry.execute(
            'SELECT npHandle, count(*), min(firstPublished), max(max(coalesce(lastUpdated, 0)), '
            'max(coalesce(firstPublished, 0))), min(id) FROM slot WHERE length(rootLevel) = 20 GROUP BY npHandle'):
        first = first or estimated(first_id)
        per_creator[name] = (count, first, last or first)

    # Creators: accounts by name
    owner = {}       # creator name -> UserId
    merges = []      # (UserId, profile, made by this server, name) for accounts already here
    seen_lower = set()
    skipped_names = new_count = 0
    work = Path(args.work)
    user_rows = open(work / 'users.tsv', 'w', encoding='utf-8', newline='\n')
    user_stats_rows = open(work / 'user_statistics.tsv', 'w', encoding='utf-8', newline='\n')
    say('Creators')
    for (name, icon, planets, yay, boo, x, y, hearts) in dry.execute(
            'SELECT npHandle, icon, planets, yay2, boo2, locationX, locationY, heartCount FROM user' + limit):
        if not name or not USERNAME.fullmatch(name):
            skipped_names += 1
            continue
        lower = name.lower()
        if lower in seen_lower:
            skipped_names += 1
            continue
        seen_lower.add(lower)
        profile = {'IconHash': resource(icon), 'Lbp2PlanetsHash': resource(planets, False),
                   'Lbp3PlanetsHash': resource(planets, False), 'YayFaceHash': resource(yay, False),
                   'BooFaceHash': resource(boo, False), 'LocationX': x or 0, 'LocationY': y or 0}
        if lower in users:
            user_id, here = users[lower]
            if SERVER_ACCOUNTS.fullmatch(here):
                skipped_names += 1
                continue
            owner[name] = user_id
            merges.append((user_id, profile, here in made, name))
            continue
        user_id = object_id(name)
        owner[name] = user_id
        count, first, last = per_creator.get(name, (0, None, None))
        joined, seen = stamp(when(first)), stamp(when(last or first))
        p = profile
        user_stats_rows.write(row(user_id, count32(hearts), 0, count, 0, 0, 0, 0, 0, 0, USER_STATISTICS_VERSION, 0, 0))
        user_rows.write(row(user_id, name, lower, False, False, p['IconHash'], '0', '0', '0', 0, 0,
                            BIOGRAPHY.format(name=name), p['LocationX'], p['LocationY'], joined, '0',
                            p['Lbp2PlanetsHash'], p['Lbp3PlanetsHash'], '0', p['YayFaceHash'], p['BooFaceHash'], '0',
                            False, seen, False, False, False, True, True, user_id))
        new_count += 1
    user_rows.close()
    user_stats_rows.close()
    del per_creator, seen_lower
    say(f'{new_count} new accounts, {len(merges)} accounts already here, {skipped_names} names left without one')

    process = db.stream(args.into)
    out = process.stdin
    out.write('BEGIN;\nSET LOCAL synchronous_commit = off;\n')

    out.write('COPY "GameUserStatistics" ("UserId","FavouriteCount","CommentCount","LevelCount","PhotosByUserCount",'
              '"PhotosWithUserCount","ReviewCount","FavouriteLevelCount","FavouriteUserCount","QueueCount","Version",'
              '"FavouritePlaylistCount","PlaylistCount") FROM STDIN;\n')
    with open(work / 'user_statistics.tsv', encoding='utf-8') as source:
        for line in source:
            out.write(line)
    out.write('\\.\n')

    out.write('COPY "GameUsers" ("UserId","Username","UsernameLower","EmailAddressVerified","ShouldResetPassword",'
              '"IconHash","PspIconHash","VitaIconHash","BetaIconHash","FilesizeQuotaUsage","TimedLevelUploads",'
              '"Description","LocationX","LocationY","JoinDate","BetaPlanetsHash","Lbp2PlanetsHash","Lbp3PlanetsHash",'
              '"VitaPlanetsHash","YayFaceHash","BooFaceHash","MehFaceHash","AllowIpAuthentication","LastLoginDate",'
              '"RpcnAuthenticationAllowed","PsnAuthenticationAllowed","UnescapeXmlSequences","ShowModdedContent",'
              '"ShowReuploadedContent","StatisticsUserId") FROM STDIN;\n')
    with open(work / 'users.tsv', encoding='utf-8') as source:
        for line in source:
            out.write(line)
    out.write('\\.\n')

    for user_id, p, ours, name in merges:
        # Accounts made earlier for a creator: their archived profile. A player's own account: only what's unset.
        sets = []
        for column, value in p.items():
            if column.startswith('Location'):
                if ours:
                    sets.append(f'"{column}" = {int(value)}')
            elif value != '0':
                quoted = value.replace("'", "''")
                sets.append(f'"{column}" = \'{quoted}\'' if ours else
                            f'"{column}" = CASE WHEN "{column}" = \'0\' THEN \'{quoted}\' ELSE "{column}" END')
        if ours:
            sets.append('"Description" = \'' + BIOGRAPHY.format(name=name).replace("'", "''") + "'")
        if sets:
            out.write(f'UPDATE "GameUsers" SET {", ".join(sets)} WHERE "UserId" = \'{user_id}\';\n')

    # Levels
    say('Levels')
    columns = ('id, npHandle, locationX, locationY, game, name, description, rootLevel, icon, initiallyLocked, '
               'isSubLevel, shareable, leveltype, minPlayers, maxPlayers, isAdventurePlanet, heartCount, thumbsup, '
               'thumbsdown, mmpick, reviewCount, commentCount, photoCount, authorPhotoCount, firstPublished, '
               'lastUpdated, playCount, completionCount, uniquePlayCount')
    max_id = max([0, *taken_ids])
    moved_ids, handed, loaded, skipped = 0, [], 0, 0
    level_rows = open(Path(args.work) / 'levels.tsv', 'w', encoding='utf-8', newline='\n')
    stats_rows = open(Path(args.work) / 'level_statistics.tsv', 'w', encoding='utf-8', newline='\n')
    late = []  # levels whose archive ID is taken here: new IDs after the archive's
    for (slot_id, creator, x, y, game, title, description, root, icon, locked, sub, shareable, kind, min_players,
         max_players, adventure, hearts, yays, boos, pick, reviews, comments, photos, author_photos, first, last,
         plays, completions, unique) in dry.execute(f'SELECT {columns} FROM slot ORDER BY id' + limit):
        root_hash = resource(root, False)
        if root_hash == '0':
            skipped += 1
            continue
        user_id = owner.get(creator)
        # A level imported here before is this slot only if the creator matches too: other slots with the same
        # level file are copies others published, each a level of its own.
        here = existing_roots.get(root_hash)
        if here and creator and creator == (here[3] or names_by_id.get(here[2])):
            del existing_roots[root_hash]
            if user_id and (here[2] in server_ids or here[2] == ''):
                handed.append((int(here[0]), user_id, creator))
            continue
        first = first or estimated(slot_id)
        published, updated = when(first), when(max(last or 0, first or 0))
        values = [None, bool(adventure), title or f'Level {slot_id}', resource(icon), description or '',
                  x or 0, y or 0, root_hash, stamp(published), stamp(updated),
                  max(1, min(4, min_players or 1)), max(1, min(4, max_players or 4)), False, False,
                  stamp(published) if pick else None, False, None, 0, bool(locked), bool(sub), bool(shareable),
                  False, float(hearts or 0), user_id, creator, user_id is None, game_version(game),
                  {'versus': 1, 'cutscene': 2}.get((kind or '').lower(), 0), None, '{}']
        hearts, plays, unique, completions, reviews, comments, photos, author_photos, yays, boos = (
            count32(v) for v in (hearts, plays, unique, completions, reviews, comments, photos, author_photos, yays,
                                 boos))
        values[22] = float(hearts)
        stats = [None, hearts, plays, unique, completions, reviews, comments, photos, author_photos, yays, boos, 0,
                 boos, hearts, 0, unique, yays, None, LEVEL_STATISTICS_VERSION, count32(yays - boos), 0, '{}']
        if slot_id in taken_ids or slot_id <= 0:
            late.append((values, stats))
            continue
        values[0] = values[-2] = stats[0] = slot_id
        max_id = max(max_id, slot_id)
        level_rows.write(row(*values))
        stats_rows.write(row(*stats))
        loaded += 1
        if loaded % 1_000_000 == 0:
            say(f'  {loaded} levels')
    for values, stats in late:
        max_id += 1
        values[0] = values[-2] = stats[0] = max_id
        level_rows.write(row(*values))
        stats_rows.write(row(*stats))
        loaded += 1
        moved_ids += 1
    level_rows.close()
    stats_rows.close()
    say(f'{loaded} levels ({moved_ids} with a new ID: theirs is taken here), {skipped} without a level file, '
        f'{len(handed)} already here handed to their creator')

    out.write('COPY "GameLevelStatistics" ("LevelId","FavouriteCount","PlayCount","UniquePlayCount","CompletionCount",'
              '"ReviewCount","CommentCount","PhotoInLevelCount","PhotoByPublisherCount","YayCount","BooCount",'
              '"NeutralCount","BooCountExcludingPublisher","FavouriteCountExcludingPublisher",'
              '"NeutralCountExcludingPublisher","UniquePlayCountExcludingPublisher","YayCountExcludingPublisher",'
              '"RecalculateAt","Version","Karma","ParentPlaylistCount","RecurringLabels") FROM STDIN;\n')
    with open(Path(args.work) / 'level_statistics.tsv', encoding='utf-8') as source:
        for line in source:
            out.write(line)
    out.write('\\.\n')

    say('Writing the levels (the secondary indexes are rebuilt after)')
    indexes = db.query("SELECT indexdef FROM pg_indexes WHERE tablename='GameLevels' AND indexname <> 'PK_GameLevels'",
                       args.into)
    for (definition,) in indexes:
        name = re.search(r'INDEX "?([^" ]+)"? ON', definition).group(1)
        out.write(f'DROP INDEX "{name}";\n')
    out.write('COPY "GameLevels" ("LevelId","IsAdventure","Title","IconHash","Description","LocationX","LocationY",'
              '"RootResource","PublishDate","UpdateDate","MinPlayers","MaxPlayers","EnforceMinMaxPlayers",'
              '"SameScreenGame","DateTeamPicked","IsModded","BackgroundGuid","StoryId","IsLocked","IsSubLevel",'
              '"IsCopyable","RequiresMoveController","CoolRating","PublisherUserId","OriginalPublisher","IsReUpload",'
              '"GameVersion","LevelType","StatisticsLevelId","Labels") FROM STDIN;\n')
    with open(Path(args.work) / 'levels.tsv', encoding='utf-8') as source:
        for line in source:
            out.write(line)
    out.write('\\.\n')
    for (definition,) in indexes:
        out.write(definition + ';\n')

    # Levels imported one by one before: now their creator's
    for level_id, user_id, creator in handed:
        quoted = creator.replace("'", "''")
        out.write(f'UPDATE "GameLevels" SET "PublisherUserId" = \'{user_id}\', "IsReUpload" = false, '
                  f'"OriginalPublisher" = \'{quoted}\' WHERE "LevelId" = {level_id};\n')
    # Accounts that were here already (and the server's import accounts, which handed levels over): level counts
    recount = sorted({user_id for user_id, *_ in merges} | server_ids)
    if recount:
        listed = ','.join(f"'{user_id}'" for user_id in recount)
        out.write(f'UPDATE "GameUserStatistics" s SET "LevelCount" = (SELECT count(*) FROM "GameLevels" l '
                  f'WHERE l."PublisherUserId" = s."UserId") WHERE s."UserId" IN ({listed});\n')
    out.write(f'SELECT setval(\'"GameLevels_LevelId_seq"\', {max_id});\n')

    # What 10 million levels need: the jobs and lists below otherwise read every row
    out.write('CREATE EXTENSION IF NOT EXISTS pg_trgm;\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_Title_trgm" ON "GameLevels" USING gin ("Title" gin_trgm_ops);\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_Description_trgm" ON "GameLevels" '
              'USING gin ("Description" gin_trgm_ops);\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_PublishDate" ON "GameLevels" ("PublishDate" DESC);\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_CoolRating" ON "GameLevels" ("CoolRating" DESC, "LevelId" DESC);\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_TeamPicked" ON "GameLevels" ("DateTeamPicked" DESC) '
              'WHERE "DateTeamPicked" IS NOT NULL;\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_RootResource" ON "GameLevels" ("RootResource");\n'
              'CREATE INDEX "IX_Reimagined_GameLevels_OriginalPublisher" ON "GameLevels" ("OriginalPublisher");\n'
              'CREATE INDEX "IX_Reimagined_GameUsers_UsernameLower" ON "GameUsers" ("UsernameLower");\n'
              + EXTRA_INDEXES +
              f'CREATE INDEX "IX_Reimagined_LevelStatistics_Due" ON "GameLevelStatistics" ("LevelId") '
              f'WHERE "RecalculateAt" IS NOT NULL OR "Version" <> {LEVEL_STATISTICS_VERSION};\n'
              f'CREATE INDEX "IX_Reimagined_UserStatistics_Due" ON "GameUserStatistics" ("UserId") '
              f'WHERE "RecalculateAt" IS NOT NULL OR "Version" <> {USER_STATISTICS_VERSION};\n'
              'COMMIT;\n'
              'ANALYZE;\n')
    out.close()
    if process.wait() != 0:
        raise SystemExit(f'PostgreSQL stopped the load (nothing was kept in {args.into}\'s tables)')
    for name in ('levels.tsv', 'level_statistics.tsv', 'users.tsv', 'user_statistics.tsv'):
        (Path(args.work) / name).unlink(missing_ok=True)
    for setting in TUNING:
        db.query(f'ALTER SYSTEM SET {setting}', 'postgres')
    db.query('SELECT pg_reload_conf()', 'postgres')
    size = db.query(f"SELECT pg_size_pretty(pg_database_size('{args.into}'))", 'postgres')[0][0]
    say(f'Done: {args.into} is {size}. Stop Refresh, then: python server/windows/archive_catalog.py swap')


def swap(paths, args):
    if private_server.port_open(private_server.REFRESH_INTERNAL_PORT):
        raise SystemExit('Stop Refresh first (PostgreSQL must be running): the database is renamed under it')
    db = Postgres(paths)
    names = {row[0] for row in db.query('SELECT datname FROM pg_database', 'postgres')}
    if args.back:
        if 'refresh_pre_archive' not in names:
            raise SystemExit('There is no refresh_pre_archive to go back to')
        db.query('ALTER DATABASE refresh RENAME TO refresh_archive', 'postgres')
        db.query('ALTER DATABASE refresh_pre_archive RENAME TO refresh', 'postgres')
        say('The server\'s database is the one from before the archive again (the archive one: refresh_archive)')
        return
    if args.into not in names:
        raise SystemExit(f'There is no {args.into}: load first')
    if 'refresh_pre_archive' in names:
        raise SystemExit('refresh_pre_archive already exists: drop or rename it first')
    db.query('ALTER DATABASE refresh RENAME TO refresh_pre_archive', 'postgres')
    db.query(f'ALTER DATABASE "{args.into}" RENAME TO refresh', 'postgres')
    say(f'The server now uses the archive database; the one from before is refresh_pre_archive (swap --back)')


DRY_DB_URL = 'https://archive.org/download/dry23db/dry.db'
DRY_DB_SIZE = 2651348992
DRY_DB_SHA1 = 'e104f628619bb224fdbb705d94351ee07f76d23d'  # archive.org's own checksum for the file
USER_AGENT = 'LBPPC-archive-import/1.0 (private LittleBigPlanet server)'


def download(paths, args):
    """dry.db from archive.org, 8 ranges at a time (archive.org slows each connection down), resumable, then checked
    against archive.org's SHA-1. Kept only if it matches."""
    import threading
    import urllib.request
    from concurrent.futures import ThreadPoolExecutor
    target = Path(args.db)
    if target.is_file() and target.stat().st_size == DRY_DB_SIZE:
        say(f'{target} is there already')
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    part, done_file = target.with_name(target.name + '.part'), target.with_name(target.name + '.chunks')
    chunk = 16 << 20
    done = {int(x) for x in done_file.read_text().split()} if done_file.is_file() else set()
    with open(part, 'r+b' if part.exists() else 'w+b') as f:
        f.truncate(DRY_DB_SIZE)
    todo = [i for i in range((DRY_DB_SIZE + chunk - 1) // chunk) if i not in done]
    say(f'Downloading the archive\'s database (2.65 GB) from archive.org: {len(todo)} of '
        f'{(DRY_DB_SIZE + chunk - 1) // chunk} pieces to go')
    lock, url = threading.Lock(), [DRY_DB_URL]

    def fetch(i):
        start, end = i * chunk, min(DRY_DB_SIZE, (i + 1) * chunk) - 1
        for attempt in range(8):
            try:
                request = urllib.request.Request(url[0], headers={'User-Agent': USER_AGENT, 'Range': f'bytes={start}-{end}'})
                with urllib.request.urlopen(request, timeout=120) as reply:
                    data = reply.read()
                    if reply.status == 206 and len(data) == end - start + 1:
                        url[0] = reply.url
                        break
            except OSError:
                pass
            url[0] = DRY_DB_URL
            time.sleep(3 + attempt * 5)
        else:
            raise SystemExit(f'archive.org did not send piece {i}; run it again to go on from here')
        with lock:
            with open(part, 'r+b') as f:
                f.seek(start)
                f.write(data)
            done.add(i)
            with open(done_file, 'a') as d:
                d.write(f'{i}\n')
            if len(done) % 16 == 0:
                say(f'  {len(done) * chunk >> 20} MB')

    with ThreadPoolExecutor(8) as pool:
        list(pool.map(fetch, todo))
    say('Checking it against archive.org\'s SHA-1')
    digest = hashlib.sha1()
    with open(part, 'rb') as f:
        for block in iter(lambda: f.read(8 << 20), b''):
            digest.update(block)
    if digest.hexdigest() != DRY_DB_SHA1:
        part.unlink()
        done_file.unlink(missing_ok=True)
        raise SystemExit('The download does not match archive.org\'s checksum and was deleted; run it again')
    os.replace(part, target)
    done_file.unlink(missing_ok=True)
    say(f'{target}: checked')


def build(paths, args):
    """Everything: download dry.db, load it while the server keeps running, then a short stop to swap it in."""
    download(paths, args)
    load(paths, args)
    running = private_server.port_open(private_server.REFRESH_INTERNAL_PORT)
    if running:
        say('Stopping Refresh for the swap')
        private_server.kill(paths, 'refresh')
        for _ in range(60):
            if not private_server.port_open(private_server.REFRESH_INTERNAL_PORT):
                break
            time.sleep(1)
    swap(paths, args)
    if running:
        say('Starting the server again')
        private_server.start(paths, argparse.Namespace(console=False))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('command', choices=('build', 'download', 'load', 'swap'))
    parser.add_argument('--dir', default=os.environ.get('LBPPC_PRIVATE_SERVER_DIR', str(private_server.DEFAULT_DIR)))
    parser.add_argument('--db', help='dry.db (default: <server folder>/archive-db/dry.db)')
    parser.add_argument('--into', default='refresh_archive')
    parser.add_argument('--limit', type=int, help='only the first N creators and levels (a test)')
    parser.add_argument('--work', help='a folder for the load\'s temporary files (default: the server folder)')
    parser.add_argument('--back', action='store_true', help='swap: back to the database from before')
    args = parser.parse_args()
    paths = private_server.Paths(args.dir)
    args.db = args.db or str(paths.root / 'archive-db' / 'dry.db')
    args.work = args.work or str(paths.root)
    if args.command == 'build':
        build(paths, args)
    elif args.command == 'download':
        download(paths, args)
    elif args.command == 'load':
        if not Path(args.db).is_file():
            raise SystemExit(f'No {args.db}: python server/windows/archive_catalog.py download')
        load(paths, args)
    else:
        swap(paths, args)


if __name__ == '__main__':
    main()
