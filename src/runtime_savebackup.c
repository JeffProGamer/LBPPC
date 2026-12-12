/* LBP3 Reimagined: rolling backups of a save right before the game writes it.
 *
 * LittleBigPlanet 3 writes its profile and progress saves in place, and a crash, a power cut or a game bug in the
 * middle of one can leave a save the game refuses to load ("corrupted profile") or one that softlocks it. Before the
 * game gets a save directory mounted for writing (sceSaveDataMount without the read-only flag), the directory and its
 * .sce_sys metadata are copied to
 *     <savedata parent>/savedata_autobackups/<YYYYMMDD-HHMMSS>_<user>_<dir name>/
 * and before SaveDataMemory's memory.dat is first written (and then at most every few minutes), that file the same
 * way. The newest 15 of each save are kept; older ones are removed.
 *
 * Kept apart from scripts/save_backup.py's savedata_backups (whole save files, made by run.py before each start, and
 * listed by the launcher's Restore): to restore one of these, close the game and copy the folder's contents back over
 * <savedata>/<user>/<title>/<dir name>.
 *
 * LBPPC_SAVE_AUTOBACKUP=0 turns it off; LBPPC_SAVE_AUTOBACKUP_KEEP (1..100, default 15) and
 * LBPPC_SAVE_AUTOBACKUP_MINUTES (0..1440, default 5: the least time between two backups of the same save in a
 * session; the first write of each save in a session is always backed up) tune it. */
#define _GNU_SOURCE
#include "runtime.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifndef _WIN32
#include <ftw.h>
#endif

#define BACKUP_KEEP_DEFAULT 15
#define BACKUP_MINUTES_DEFAULT 5
#define TRACKED 64

static pthread_mutex_t backup_lock=PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t key; time_t last; } tracked[TRACKED]; /* key: the save path's FNV-1a hash */
static size_t tracked_count;
static unsigned backups_made;

static uint64_t path_hash(const char *path) {
    uint64_t h=1469598103934665603ull;
    for (const unsigned char *p=(const unsigned char *)path;*p;++p) h=(h^(*p=='\\' ? '/' : *p))*1099511628211ull;
    return h;
}

static long env_number(const char *name, long lo, long hi, long fallback) {
    const char *value=getenv(name);
    if (!value || !*value) return fallback;
    char *end=NULL;
    long n=strtol(value,&end,10);
    return end==value || n<lo || n>hi ? fallback : n;
}

static int enabled(void) {
    const char *value=getenv("LBPPC_SAVE_AUTOBACKUP");
    return !(value && value[0]=='0');
}

static int make_dirs(const char *path) {
    char buffer[1024];
    if ((size_t)snprintf(buffer,sizeof(buffer),"%s",path)>=sizeof(buffer)) return -1;
    for (char *p=buffer+1;*p;++p) if (*p=='/' || *p=='\\') { char c=*p; *p=0; mkdir(buffer,0755); *p=c; }
    return mkdir(buffer,0755) && errno!=EEXIST ? -1 : 0;
}

static int copy_file(const char *from, const char *to) {
    FILE *in=fopen(from,"rb");
    if (!in) return -1;
    FILE *out=fopen(to,"wb");
    if (!out) { fclose(in); return -1; }
    char buffer[1<<16];
    size_t n; int r=0;
    while ((n=fread(buffer,1,sizeof(buffer),in))>0)
        if (fwrite(buffer,1,n,out)!=n) { r=-1; break; }
    if (ferror(in)) r=-1;
    fclose(in);
    if (fclose(out)) r=-1;
    return r;
}

/* Copies the tree at `from` into the (new) folder `to`; returns the files that failed (0: all copied). */
static int copy_tree(const char *from, const char *to, int depth) {
    if (depth>16 || make_dirs(to)) return 1;
    DIR *dir=opendir(from);
    if (!dir) return 1;
    int failed=0;
    struct dirent *entry;
    while ((entry=readdir(dir))) {
        if (!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..")) continue;
        char source[1024], target[1024];
        if ((size_t)snprintf(source,sizeof(source),"%s/%s",from,entry->d_name)>=sizeof(source) ||
            (size_t)snprintf(target,sizeof(target),"%s/%s",to,entry->d_name)>=sizeof(target)) { ++failed; continue; }
        struct stat st;
        if (stat(source,&st)) { ++failed; continue; }
        if (S_ISDIR(st.st_mode)) failed+=copy_tree(source,target,depth+1);
        else if (S_ISREG(st.st_mode) && copy_file(source,target)) ++failed;
    }
    closedir(dir);
    return failed;
}

#ifdef _WIN32
static void remove_tree(const char *path) { compat_remove_tree(path); }
#else
static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw; return remove(path);
}
static void remove_tree(const char *path) { nftw(path,remove_entry,16,FTW_DEPTH|FTW_PHYS); }
#endif

static int compare_names(const void *a, const void *b) {
    return strcmp(*(char *const *)a,*(char *const *)b);
}

/* Removes all but the newest `keep` backups in `root` whose names end in `suffix` (names start with the time, so
 * they sort oldest first). */
static void prune(const char *root, const char *suffix, long keep) {
    DIR *dir=opendir(root);
    if (!dir) return;
    char **names=NULL;
    size_t count=0, capacity=0, suffix_len=strlen(suffix);
    struct dirent *entry;
    while ((entry=readdir(dir))) {
        size_t n=strlen(entry->d_name);
        if (n<=suffix_len || strcmp(entry->d_name+n-suffix_len,suffix)) continue;
        if (count==capacity) {
            capacity=capacity ? capacity*2 : 32;
            char **grown=realloc(names,capacity*sizeof(*names));
            if (!grown) break;
            names=grown;
        }
        names[count]=strdup(entry->d_name);
        if (names[count]) ++count;
    }
    closedir(dir);
    if (count) qsort(names,count,sizeof(*names),compare_names);
    for (size_t i=0;i<count;++i) {
        if ((long)(count-i)>keep) {
            char path[1024];
            if ((size_t)snprintf(path,sizeof(path),"%s/%s",root,names[i])<sizeof(path)) remove_tree(path);
        }
        free(names[i]);
    }
    free(names);
}

/* A save's path as <base>/<user>/<title>/<name>: the backups folder (<base>/../savedata_autobackups) and the part
 * that names the save in a backup's name ("<user>_<name>"). */
static int split(const char *save, char *root, size_t root_size, char *label, size_t label_size) {
    char copy[1024];
    if ((size_t)snprintf(copy,sizeof(copy),"%s",save)>=sizeof(copy)) return -1;
    for (char *p=copy;*p;++p) if (*p=='\\') *p='/';
    char *parts[4]={0};
    for (int i=0;i<4;++i) {
        char *slash=strrchr(copy,'/');
        if (!slash) return -1;
        *slash=0;
        parts[i]=slash+1; /* name, title, user, the savedata folder's own name */
    }
    /* copy now holds the savedata folder's parent */
    if ((size_t)snprintf(root,root_size,"%s/savedata_autobackups",*copy ? copy : ".")>=root_size) return -1;
    if ((size_t)snprintf(label,label_size,"%s_%s",parts[2],parts[0])>=label_size) return -1;
    for (char *p=label;*p;++p) if (*p=='/' || *p==':' || *p==' ') *p='_';
    return 0;
}

/* Backs up `save` (a folder or one file) and, when given, its metadata folder `meta`, unless the same save was backed
 * up less than LBPPC_SAVE_AUTOBACKUP_MINUTES ago in this session. Any thread; never fails the game's call. */
void runtime_savebackup_before_write(const char *save, const char *meta) {
    if (!save || !*save || !enabled()) return;
    struct stat st;
    if (stat(save,&st)) return; /* nothing written yet: nothing to lose */
    const int is_dir=S_ISDIR(st.st_mode);
    const long keep=env_number("LBPPC_SAVE_AUTOBACKUP_KEEP",1,100,BACKUP_KEEP_DEFAULT);
    const long minutes=env_number("LBPPC_SAVE_AUTOBACKUP_MINUTES",0,1440,BACKUP_MINUTES_DEFAULT);
    char root[1024], label[160];
    if (split(save,root,sizeof(root),label,sizeof(label))) return;
    const time_t now=time(NULL);
    pthread_mutex_lock(&backup_lock);
    const uint64_t key=path_hash(save);
    size_t slot=tracked_count;
    for (size_t i=0;i<tracked_count;++i) if (tracked[i].key==key) { slot=i; break; }
    if (slot<tracked_count && now-tracked[slot].last<(time_t)minutes*60) { pthread_mutex_unlock(&backup_lock); return; }
    if (slot==tracked_count) {
        if (tracked_count==TRACKED) slot=0; /* table full: reuse an entry (one extra backup at worst) */
        else ++tracked_count;
        tracked[slot].key=key;
    }
    tracked[slot].last=now;
    struct tm local;
    char stamp[32]="00000000-000000";
    if (localtime_r(&now,&local)) strftime(stamp,sizeof(stamp),"%Y%m%d-%H%M%S",&local);
    char target[1100], suffix[170];
    snprintf(suffix,sizeof(suffix),"_%s",label);
    int n=snprintf(target,sizeof(target),"%s/%s%s",root,stamp,suffix);
    struct stat exists;
    for (int i=2;n>0 && (size_t)n<sizeof(target) && !stat(target,&exists) && i<100;++i)
        n=snprintf(target,sizeof(target),"%s/%s-%d%s",root,stamp,i,suffix);
    int failed=1;
    if (n>0 && (size_t)n<sizeof(target) && !make_dirs(root)) {
        if (is_dir) {
            char data[1200];
            snprintf(data,sizeof(data),"%s/data",target);
            failed=copy_tree(save,data,0);
        } else {
            const char *name=strrchr(save,'/');
            const char *name2=strrchr(save,'\\');
            if (name2 && (!name || name2>name)) name=name2;
            char file[1200];
            snprintf(file,sizeof(file),"%s/%s",target,name ? name+1 : save);
            failed=make_dirs(target) || copy_file(save,file);
        }
        if (meta && *meta && !stat(meta,&st) && S_ISDIR(st.st_mode)) {
            char meta_target[1200];
            snprintf(meta_target,sizeof(meta_target),"%s/sce_sys",target);
            failed+=copy_tree(meta,meta_target,0);
        }
        prune(root,suffix,keep);
        ++backups_made;
    }
    pthread_mutex_unlock(&backup_lock);
    if (failed) fprintf(stderr,"Saves: backup of %s before writing was incomplete (%d failed)\n",label,failed);
    else printf("Saves: backed up %s before writing (%s, newest %ld kept)\n",label,stamp,keep);
    fflush(stdout);
}

unsigned runtime_savebackup_count(void) {
    return backups_made;
}
