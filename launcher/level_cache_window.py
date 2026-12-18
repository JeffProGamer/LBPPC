# SPDX-License-Identifier: GPL-3.0-or-later
"""LBP3 Reimagined: the launcher's Level cache window (Extras > Level cache).

The private server's archived levels are fetched when played and kept in the level cache (tools/level_cache.py) up to
a size cap. Here: how full it is and its cap, the levels in the local index (search, favourites, recently played),
"Pin for offline play" (all of a level's files now, never cleaned up) and the starter pack (the archive's most hearted
levels, pinned, about 1.5 GB). Downloads run in the background; the window can be closed meanwhile.
"""
import os
from pathlib import Path
import sys
import threading
import time
import tkinter as tk
from tkinter import ttk

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
for folder in (REPO / 'tools', REPO / 'server' / 'windows'):
    if str(folder) not in sys.path:
        sys.path.insert(0, str(folder))

import level_cache  # noqa: E402

GB = 1000 ** 3
# the launcher's night colours (lbppc_theme.py); the window keeps to them without the canvas scene
NIGHT, FIELD, TEXT, MUTED, LIME, CARD = '#1d1a24', '#2b2733', '#f2ead8', '#a99f8f', '#c8e196', '#76523d'


class LevelCacheWindow(tk.Toplevel):
    _open = None

    @classmethod
    def show(cls, master):
        """One window: shown again if already open."""
        if cls._open is not None and cls._open.winfo_exists():
            cls._open.deiconify()
            cls._open.lift()
            return cls._open
        cls._open = cls(master)
        return cls._open

    def __init__(self, master):
        super().__init__(master)
        self.title('Level cache - LBP3 Reimagined')
        self.configure(bg=NIGHT)
        self.geometry('860x560')
        self.minsize(720, 420)
        self.busy = False
        self.cache = level_cache.LevelCache()
        self.protocol('WM_DELETE_WINDOW', self.close)

        style = ttk.Style(self)
        style.configure('Cache.Treeview', background=FIELD, fieldbackground=FIELD, foreground=TEXT, rowheight=24)
        style.configure('Cache.Treeview.Heading', background=CARD, foreground=TEXT)
        style.map('Cache.Treeview', background=[('selected', '#4a6b2e')])

        top = tk.Frame(self, bg=NIGHT)
        top.pack(fill='x', padx=14, pady=(12, 6))
        self.usage = tk.Label(top, text='', bg=NIGHT, fg=TEXT, font=('Segoe UI Semibold', 11), anchor='w')
        self.usage.pack(side='left')
        tk.Label(top, text='Cap (GB)', bg=NIGHT, fg=MUTED, font=('Segoe UI', 10)).pack(side='right', padx=(8, 4))
        self.cap = tk.StringVar(value=f'{self.cache.cap() / GB:g}')
        cap_box = tk.Spinbox(top, from_=0.5, to=500, increment=0.5, textvariable=self.cap, width=6, bg=FIELD, fg=TEXT,
                             buttonbackground=FIELD, insertbackground=TEXT, relief='flat', command=self.apply_cap)
        cap_box.bind('<Return>', lambda _e: self.apply_cap())
        cap_box.bind('<FocusOut>', lambda _e: self.apply_cap())
        cap_box.pack(side='right')

        bar = tk.Frame(self, bg=NIGHT)
        bar.pack(fill='x', padx=14, pady=4)
        self.words = tk.StringVar()
        entry = tk.Entry(bar, textvariable=self.words, bg=FIELD, fg=TEXT, insertbackground=TEXT, relief='flat',
                         font=('Segoe UI', 10))
        entry.pack(side='left', fill='x', expand=True, ipady=4)
        entry.bind('<KeyRelease>', lambda _e: self.refresh())
        self.view = tk.StringVar(value='All levels')
        ttk.Combobox(bar, textvariable=self.view, state='readonly', width=16,
                     values=('All levels', 'Favourites', 'Recently played', 'Pinned')).pack(side='left', padx=8)
        self.view.trace_add('write', lambda *_: self.refresh())

        columns = ('name', 'author', 'game', 'played', 'marks')
        self.tree = ttk.Treeview(self, columns=columns, show='headings', style='Cache.Treeview', selectmode='browse')
        for key, title, width in (('name', 'Level', 300), ('author', 'Author', 140), ('game', 'Game', 140),
                                  ('played', 'Last played', 130), ('marks', '', 90)):
            self.tree.heading(key, text=title)
            self.tree.column(key, width=width, anchor='w')
        self.tree.pack(fill='both', expand=True, padx=14, pady=4)

        buttons = tk.Frame(self, bg=NIGHT)
        buttons.pack(fill='x', padx=14, pady=(4, 4))
        for text, command in (('Pin for Offline Play', self.pin), ('Unpin', self.unpin), ('Favourite', self.favourite),
                              ('Clean up now', self.clean), ('Get starter pack (~1.5 GB)', self.starter)):
            tk.Button(buttons, text=text, command=command, bg=CARD, fg=TEXT, activebackground='#93684f',
                      activeforeground=TEXT, relief='flat', padx=10, pady=4,
                      font=('Segoe UI Semibold', 10)).pack(side='left', padx=(0, 8))
        self.status = tk.Label(self, text='Levels are fetched when you play them and kept here up to the cap; the ones '
                                          'played longest ago make room. Pinned levels stay and play offline.',
                               bg=NIGHT, fg=MUTED, font=('Segoe UI', 9), anchor='w', justify='left', wraplength=820)
        self.status.pack(fill='x', padx=14, pady=(2, 12))
        self.refresh()

    # ---- display ----
    def refresh(self):
        s = self.cache.status()
        self.usage.configure(text=f'{s["used"] / GB:.2f} GB of {s["cap"] / GB:g} GB used  -  {s["levels"]} levels, '
                                  f'{s["pinned_levels"]} pinned ({s["pinned_bytes"] / GB:.2f} GB)')
        view = self.view.get()
        rows = self.cache.levels(self.words.get(), favourites=view == 'Favourites',
                                 order='played' if view == 'Recently played' else 'name')
        if view == 'Recently played':
            rows = [r for r in rows if r['played']]
        elif view == 'Pinned':
            rows = [r for r in rows if r['pinned']]
        self.tree.delete(*self.tree.get_children())
        for r in rows:
            played = time.strftime('%Y-%m-%d %H:%M', time.localtime(r['played'])) if r['played'] else ''
            marks = ' '.join(m for m, on in (('pinned', r['pinned']), ('fav', r['favourite'])) if on)
            self.tree.insert('', 'end', iid=str(r['id']), values=(r['name'], r['author'], r['game'], played, marks))

    def say(self, text):
        self.after(0, lambda: self.winfo_exists() and self.status.configure(text=text, fg=TEXT))

    def selected(self):
        chosen = self.tree.selection()
        if not chosen:
            self.status.configure(text='Choose a level first.', fg=TEXT)
            return None
        return int(chosen[0])

    # ---- actions ----
    def apply_cap(self):
        try:
            value = float(self.cap.get())
        except ValueError:
            return
        self.cache.set_cap(value * GB)
        self.cap.set(f'{self.cache.cap() / GB:g}')
        deleted, freed = self.cache.clean()
        self.refresh()
        if deleted:
            self.status.configure(text=f'Cleaned up {deleted} files ({freed / GB:.2f} GB) to fit the new cap.', fg=TEXT)

    def background(self, what, work):
        if self.busy:
            self.status.configure(text='Already busy: wait for it to finish.', fg=TEXT)
            return
        self.busy = True
        self.say(what)

        def run():
            try:
                work()
            except SystemExit as error:  # the tools' "server not running" and the like
                self.say(str(error))
            except Exception as error:
                self.say(f'Failed: {error}')
            finally:
                self.busy = False
                self.after(0, lambda: self.winfo_exists() and self.refresh())
        threading.Thread(target=run, daemon=True).start()

    def pin(self):
        level_id = self.selected()
        if level_id is None:
            return

        def work():
            import archive_import
            cache = level_cache.LevelCache(self.cache.folder)  # its own connection, for this thread
            try:
                count = cache.pin(level_id, archive_import.Fetcher(cache.folder), self.say)
                self.say(f'Pinned for offline play: {count} files kept.')
            finally:
                cache.close()
        self.background('Downloading all of the level\'s files...', work)

    def unpin(self):
        level_id = self.selected()
        if level_id is not None:
            self.cache.unpin(level_id)
            self.refresh()
            self.status.configure(text='Unpinned: its files can make room when the cache is full.', fg=TEXT)

    def favourite(self):
        level_id = self.selected()
        if level_id is not None:
            level = self.cache.level(level_id)
            self.cache.favourite(level_id, not (level and level['favourite']))
            self.refresh()

    def clean(self):
        deleted, freed = self.cache.clean()
        self.refresh()
        self.status.configure(text=f'Cleaned up {deleted} files ({freed / GB:.2f} GB).' if deleted
                              else 'Within the cap: nothing to clean up.', fg=TEXT)

    def starter(self):
        def work():
            cache = level_cache.LevelCache(self.cache.folder)
            try:
                count = level_cache.starter(cache, say=self.say)
                self.say(f'Starter pack ready: {count} levels pinned for offline play.')
            finally:
                cache.close()
        self.background('Starter pack: finding the archive\'s most hearted levels...', work)

    def close(self):
        if self.busy:
            self.withdraw()  # the download goes on; the window comes back from Extras
            return
        self.cache.close()
        LevelCacheWindow._open = None
        self.destroy()


def open_window(master):
    return LevelCacheWindow.show(master)
