# A private server with archived levels

A LittleBigPlanet server on your own PC, for you alone, filled with community levels from the archive of
LittleBigPlanet's online levels. Nothing is opened to the internet: the server listens on 127.0.0.1 only.

- **Server:** [Refresh](https://github.com/LittleBigRefresh/Refresh) v3.7.2, the same server LBPPC already plays
  online with ([online.md](online.md)), with its database, PostgreSQL 17.7. (LBP3 Reimagined runs it built from
  source with LBPPC's patches and its manifest store: `LBPPC-private-server/DEPLOY-PATCHED-REFRESH.md`.) Both run
  from one folder, without an installer or a Windows service.
- **Levels:** "LBP online levels 2023" on archive.org ([dry23db](https://archive.org/details/dry23db)): every
  LittleBigPlanet 1, 2 and 3 level (PS3 and PS4) as of February 2023. Levels are found on its search site,
  [zaprit.fish](https://zaprit.fish) ([source](https://github.com/Zaprit/LBPSearch)), and each level's files are
  fetched one by one from archive.org, so the archive (about 1.2 TB) is never downloaded whole. An imported level
  takes only its main file and icon (about 0.1 MB); the rest is fetched the first time the game loads it.

The game talks to `server/windows/archive_proxy.py` on 127.0.0.1:10061, which passes everything on to Refresh
(127.0.0.1:10062). When the game asks for a level file that isn't stored yet, the proxy fetches it from archive.org
(checked against its SHA-1) and keeps it, and fetches the files it names in the background. It also drops two filters
from the game's Recent Activity request that make Refresh v3.7.2 fail with an error, which froze the Pod.

Why Refresh: it is open source (AGPL-3.0), maintained, already works with LBPPC's game (its login, its key for
signing requests, LBP3's endpoints), and it can serve levels from a folder laid out like the archive (its
DryArchive store). Project Lighthouse is the other self-hostable server, but LBPPC is not set up for it.

The game's network version stays 1.28: nothing in the game changes; only where its server requests go.

## Setting it up (once)

From the LBPPC folder, with Python 3:

```powershell
python server/windows/private_server.py setup
```

It downloads Refresh (51 MB, GitHub) and PostgreSQL (331 MB, EnterpriseDB), checks them against the SHA-256s in the
script, and makes the server folder, `LBPPC-private-server` beside the LBPPC folder (another folder:
`--dir <folder>`, or `LBPPC_PRIVATE_SERVER_DIR`). In it:

| | |
|---|---|
| `refresh/` | Refresh and its settings (`bunkum.json`, `refreshGameServer.json`, `db.json`, `dry.json`) |
| `pgsql/`, `pgdata/` | PostgreSQL and the database (port 54329, 127.0.0.1 only, a password of its own) |
| `archive/` | the imported levels' files, by hash (`ab/cd/abcd…`) |
| `logs/` | `refresh.log`, `proxy.log` (each file fetched on demand), `postgres.log` |
| `server.json` | the generated passwords; keep it to yourself |

Then start it and make your player's account (the name the game signs in with):

```powershell
python server/windows/private_server.py start
```

```powershell
python server/windows/private_server.py player Player
```

## The whole archive at once (LBP3 Reimagined)

`server/windows/archive_catalog.py` puts every archived level (about 10.45 million) and every creator (about 2.1
million) on the server in one go, from the archive's database `dry.db` (2.65 GB, kept in
`LBPPC-private-server/archive-db/`, checked against archive.org's SHA-1). Only the levels' details go into the
database (roughly 15–20 GB); their files still come from archive.org the first time the game asks for them.

- Every creator has an account by their name with their profile as archived: picture, planet, yay/boo faces, Earth
  location; it joined when their first level went up and was last seen at their last update. Signing in with that
  name uses that account. A player who already had an account here with a creator's name gets that creator's levels,
  and the profile parts they hadn't set.
- Every level keeps its archive ID, title, description, icon, location, game, player counts, real publish and update
  dates (estimated from neighbouring IDs for the 3,797 the archive saved only partly), hearts, plays, thumbs and team
  pick, and its creator. Levels published here afterwards carry on from there with today's date.
- Not in the archive, so not here: photos, reviews and comments (only how many there were), and story progress (saved
  on each console, never on the servers).

It loads into a database of its own, `refresh_archive`, and the server is swapped onto it while Refresh is stopped;
the old one stays as `refresh_pre_archive`:
```powershell
python server/windows/archive_catalog.py load
```
```powershell
python server/windows/archive_catalog.py swap
```
`swap --back` returns to the old database. Refresh needs `refresh/reimagined-archive.patch` with it (archived levels
are left out of the Cool Levels job, which would otherwise score all of them every 10 minutes).

## The giveaway level (LBP3 Reimagined)

Every `private_server.py start` runs `server/windows/reimagined_feed.py`: the level the manifest names as
`giveaway_level` (`FOR PS4/manifest.json`, served by Refresh's manifest store) is published by the server's own
account, `LBP3Reimagined`, and made a Team Pick, so it is in Team Picks and in the game's news. When the manifest
names another giveaway level, the old one stops being featured. It can also be run by hand.

## Importing levels

Find levels by name, then import them by the id in the first column (or a `https://zaprit.fish/slot/<id>` address):

```powershell
python tools/archive_import.py search little big racer
```

```powershell
python tools/archive_import.py import 241420 47495662
```

Or the archive's most hearted levels (`--game 3`: only levels made in LBP3, `--game 1` or `2` likewise):

```powershell
python tools/archive_import.py top 100
```

For each level the import looks up its name, author, description and icon, downloads the level's main file and its
icon (each checked against its SHA-1) into `archive/`, and publishes the level on the server. The rest of the level's
files come when the game first loads it, which takes a few seconds more that once (`--full` downloads everything at
import instead). Levels from `top` are also Team Picks (`--team-pick` does the same for `import`), so they show on
the Community page's Recommended lists, which otherwise rank levels by this server's own hearts and plays.

Refresh v3.7.2 lets one account publish 15 levels per 15 minutes. When `ArchiveImport` reaches that, the import goes
on with `ArchiveImport2`, `ArchiveImport3`... (up to 8, made when first needed), and past that it waits; a big import
just takes longer. An account of the
server's own, `ArchiveImport`, publishes them, and then hands each level to its original author: an account by the
author's name, made by the server (with Refresh's `--new-user`; it has no password) and listed in `server.json` under
`archive_authors`, with the profile picture the author had and a profile line saying the account stands in for them.
The picture comes from the archive's database (`dry.db` on archive.org, 2.65 GB), which is not downloaded: the few
4 KB pages each lookup needs are fetched with range requests and kept in `dry-db-pages/` in the server folder. A name
a player of this server already has is never taken over, and a name Refresh doesn't accept (not 3 to 16 letters,
digits, - or _) gets no account: those levels stay `ArchiveImport`'s, marked as re-uploads of their author's level.
Levels imported before this are handed over with
```powershell
python tools/archive_import.py authors
```
A level already on the server is skipped (and handed to its author if it wasn't yet). LBP1 and LBP2 levels play in
LBP3, as on Sony's servers.

A level whose files are partly missing from the archive is still imported, and the import says how many are missing.
Adventures (LBP3's multi-level planets) are not supported by the import.

## Playing on it

In `lbppc.ini` (beside the launcher), remove the `#` from these two lines, or add them:

```ini
private_server=http://127.0.0.1:10061
private_server_name=Player
```

Then press **Play** in the launcher with **Play online** off. The game signs in to the private server as
`private_server_name` (without it, the launcher's online name), with no shadNet account. The log's first lines say
`Online: private server http://127.0.0.1:10061, signed in locally as Player`. Imported levels are in the game's level
search and the Community page's lists (Newest, Team Picks, Random, Most Played), like any online level.

The game is online while it uses the server, so online rules apply (`LBPPC_60FPS_ONLINE` for the frame rate). For
offline play again, put the `#` back. **Play online** with a server filled in always wins over `private_server`.

## Keeping it running (LBP3 Reimagined)

`private_server.py keep` checks every minute that PostgreSQL, Refresh and the proxy answer, and starts any that
don't (log: `logs/keeper.log`). A Windows Task Scheduler task, "LBP3 Reimagined server", runs it when you sign
in, outside any app, so the server no longer stops when the app that started it closes or updates. `stop`
pauses the keeper until the next `start`. To remove the task:
```powershell
Unregister-ScheduledTask -TaskName "LBP3 Reimagined server" -Confirm:$false
```

## Stopping it

```powershell
python server/windows/private_server.py stop
```

`status` shows whether PostgreSQL, Refresh and the proxy run, and how many level files (and MB) are in `archive/`.
Refresh's website API is at `http://127.0.0.1:10061/api/v3` (for example `/api/v3/levels/newest`); `start --console`
shows Refresh's and the proxy's logs in windows of their own.

## What it does not do

- It is for this PC alone: `ListenHost` is `127.0.0.1` and ticket checks are off (LBPPC's game does not have
  Sony-signed tickets), so anyone who can reach it could sign in as anyone. To share levels with friends, use the
  hosted setup in [online.md](online.md) and `server/linux/README.md`, with its security patches.
- No multiplayer: that needs shadNet ([online.md](online.md)).
- Photos, reviews and comments were not archived. The archive ends in February 2023.
- Refresh v3.7.2 fails on the game's Recent Activity request when it leaves out friends or the player
  (`GameDatabaseContext.Activity.cs` line 55: it filters on event users it never loaded). The proxy drops those two
  filters, so the feed may show your own activity too.
- A level file fetched on demand takes a few seconds; a big level the first time it loads can take a while.

Tested 2026-12-13: LBPPC signed in to the private server, listed the imported levels, downloaded and played the
archived LBP1 level "LITTLE BIG RACER (1-3 Players)", and published a level of its own to it.

## Credits

Refresh by the LittleBigRefresh team (AGPL-3.0). The archive of LittleBigPlanet's online levels and its search site
by their authors on archive.org and zaprit.fish. PostgreSQL under the PostgreSQL License. These are downloaded at
setup, not part of LBPPC.
