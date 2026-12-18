#ifndef BB_RUNTIME_H
#define BB_RUNTIME_H
#include <stdint.h>
#include <stddef.h>
#include "compat_win.h"
#ifdef _WIN32
/* No signals on Windows: the exception handler resumes the thread in bb_longjmp
 * (gpu/shim/bbport_toggles.h uses the same buffer type). */
typedef bb_jmp_buf sigjmp_buf;
#define sigsetjmp(buffer, save) bb_setjmp(buffer)
#else
#include <setjmp.h>
#endif
/* Recovery point for speculative guest memory reads on this thread (probe.c fault handler). */
extern __thread sigjmp_buf *runtime_fault_recover;
/* Recovery point around a driver shader compile on this thread (gpu/shim/bbport_write_log.cpp): an access
 * violation inside the driver's shader compiler (Intel igc64.dll, #66/#53) jumps back to it, and that one
 * pipeline is left unbuilt, instead of ending the game. Windows only; LBPPC_DRIVER_FAULT_GUARD=0 off. */
extern __thread sigjmp_buf *runtime_driver_fault_recover;
/* Restarts the game (in-game settings menu, render resolution change). */
void runtime_restart(void);
int runtime_savedata_mounted(void);
#define ABI __attribute__((sysv_abi))
typedef void (ABI *GuestCallback)(void);
void runtime_start(uint64_t capabilities);
uintptr_t runtime_resolve(const char *name, int is_data);
void runtime_report(void);
void runtime_finalize(void *dso);
uintptr_t runtime_mutex_resolve(const char *name);
void runtime_mutex_report(void);
uintptr_t runtime_memory_resolve(const char *name);
void runtime_memory_report(void);
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
const char *runtime_import_name(const char *name);
uintptr_t runtime_rwlock_resolve(const char *name);
void runtime_rwlock_report(void);
void runtime_set_libc_tls(const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_module_tls(uint64_t module, const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_procparam(void *param);
void **runtime_application_heap_api(void);
uintptr_t runtime_thread_resolve(const char *name);
void runtime_thread_report(void);
/* LBPPC_GUEST_MXCSR=<hex> (#43 experiment E2, off by default): guest threads start with that MXCSR (a PS4 thread
 * starts with 0x9fc0: exceptions masked, flush-to-zero and denormals-are-zero on) and x87 control word
 * LBPPC_GUEST_FPUCW (default 0x037f, the PS4's 64-bit precision); without it they keep Windows' 0x1f80 / 0x027f. */
void runtime_guest_fp_state(void);
void runtime_set_main_tls(const void *data, uint64_t filesz, uint64_t memsz, uint64_t align);
void runtime_thread_attach_main(void);
int32_t *runtime_errno(void);
uintptr_t runtime_sema_resolve(const char *name);
void runtime_sema_report(void);
unsigned runtime_sema_waiters(uint32_t id);
uintptr_t runtime_time_resolve(const char *name);
void runtime_content_configure(const uint32_t values[5]);
uintptr_t runtime_content_resolve(const char *name);
void runtime_content_report(void);
/* An installed add-on (DLC) by its entitlement label (runtime_content.c); its folder in out when it is. */
int runtime_content_addon(const char *label,char *folder,size_t size);
/* A param.sfo value (probe.c): text into `text`, or a number into `number`; 0 when the key or file is missing. */
int runtime_sfo_value(const char *path,const char *key,char *text,size_t text_size,uint32_t *number);
typedef struct { const char *name; void *function; } RuntimeExport;
#define RUNTIME_LOOKUP(table, nid) runtime_lookup(table, sizeof(table)/sizeof(*(table)), nid)
const char *runtime_symbol(const char *nid);
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid);
uintptr_t runtime_kernel_resolve(const char *name);
uintptr_t runtime_file_resolve(const char *name);
uintptr_t runtime_services_resolve(const char *name);
uintptr_t runtime_trophies_resolve(const char *name); /* runtime_trophies.c (merge X2) */
void runtime_file_report(void);
/* LittleBigPlanet 3 PC's LBP3_* variable names (runtime_env_compat.c): applied before main, reported once. */
void runtime_env_compat_apply(void);
void runtime_env_compat_report(void);
int runtime_env_compat_name(const char *suffix, char *out, size_t size, const char **reason);
void runtime_file_configure(const char *app0, const char *user);
void runtime_file_set_update(const char *update);
int runtime_file_mount(const char *guest, const char *host);
void runtime_file_unmount(const char *guest);
int runtime_file_translate(const char *guest, char *out, size_t size);
int64_t runtime_file_open(const char *path, int flags, int mode);
int64_t runtime_file_close(int fd);
int64_t runtime_file_read(int fd, void *buffer, uint64_t size);
int64_t runtime_file_pread(int fd, void *buffer, uint64_t size, int64_t offset);
int64_t runtime_file_write(int fd, const void *buffer, uint64_t size);
int64_t runtime_file_lseek(int fd, int64_t offset, int whence);
int64_t runtime_file_stat(const char *path, void *guest_stat);
int64_t runtime_file_fstat(int fd, void *guest_stat);
int64_t runtime_file_getdents(int fd, char *buffer, uint64_t size, int64_t *base);
void runtime_thread_keys_cleanup(void);
/* Guest-visible errno values are FreeBSD's. */
int32_t runtime_guest_errno(int host_errno);
void *runtime_low_map(size_t size, int prot);
/* Windows: reserves the PS4 user address range as a placeholder (no-op elsewhere). */
void runtime_memory_reserve(void);
uintptr_t runtime_ajm_resolve(const char *name);
void runtime_ajm_report(void);
/* AjmDecMp3ParseFrame (guest layout). (From LittleBigPlanet 3 PC: runtime_mp3.c, runtime_videodec.c.) */
typedef struct {
    uint64_t frame_size;
    uint32_t num_channels, samples_per_channel, bitrate, sample_rate, encoder_delay, num_frames, total_samples, ofl_type;
} Mp3Frame;
typedef struct Mp3Decoder Mp3Decoder;
int runtime_mp3_parse(const unsigned char *data, uint32_t size, int parse_ofl, int layer3_only, Mp3Frame *frame);
Mp3Decoder *runtime_mp3_open(void);
void runtime_mp3_close(Mp3Decoder *decoder);
void runtime_mp3_reset(Mp3Decoder *decoder);
int runtime_mp3_decode(Mp3Decoder *decoder, const unsigned char *data, int size, float *pcm, int max_samples, int *channels);
uintptr_t runtime_videodec_resolve(const char *name);
/* From LittleBigPlanet 3 PC (merge step S1): */
int runtime_memory_is_readable(uintptr_t address, uint64_t size);
/* LBP3_60FPS: LittleBigPlanet 3 at 60 fps (runtime_lbp3_60fps.c); mode 0 by default: nothing installed. */
void runtime_lbp3_60fps_install(unsigned char *image, uint64_t size);
/* an address in the game's code: its offset there, else (uint64_t)-1 (diagnostics) */
uint64_t runtime_guest_code_offset(uint64_t address);
/* Windows: the hooks' memory, from the pool reserved near the image at start (probe.c), and its test (--hook-memory-test). */
void *runtime_hook_memory(size_t bytes);
int runtime_lbp3_hook_memory_test(unsigned char *image);
/* Where the player is, for the Discord status (runtime_lbp3_60fps.c; safe from any thread). */
void runtime_lbp3_place(char *details, size_t details_size, char *state, size_t state_size);
struct Lbp3Environment;
/* LBP3 Reimagined: the loaded level's sun and live Global Lighting (gpu/lbp3gpu.h); 0 when no level is loaded. */
int runtime_lbp3_environment(struct Lbp3Environment *out);
struct Lbp3Tag;
/* LBP3 Reimagined: the loaded level's tags (gpu/lbp3gpu.h); returns how many were written. */
int runtime_lbp3_tags(struct Lbp3Tag *out, int max);
/* LBP3 Reimagined: the level's view-projection (row-major: clip = m * (x, y, z, 1)); 0 while it is not known. */
int runtime_lbp3_camera(float out[16]);
/* LBP3 Reimagined: a game loading screen is up: 1 the boot loader, 2 the in-game loader (a level); 0 none. */
int runtime_lbp3_loading_screen(void);
/* LBP3 Reimagined: the game's loading-screen UI fade, 0..1 (its "Connecting / Loading" badge is up above 0). */
float runtime_lbp3_loading_alpha(void);
/* LBP3 Reimagined: the LBP1 / LBP2 content import (its "Profile Import Thread") is running. */
int runtime_importing(void);   /* import threads running (bits 0-7), and the last import's kind (bits 8-15: 1 LBP1, 2 LBP2) */
/* LBP3 Reimagined: the game's "Loading..." badge is being drawn (its animation block changing). */
int runtime_lbp3_badge_active(void);
/* LBP3 Reimagined: the level slot's type (game+0x2f8; 5 the Pod, 2/3 a moon) and flags (bit 0 the current level is
 * the Pod, bit 1 create mode); -1 while unknown. */
int runtime_lbp3_slot(int *is_pod);
/* LittleBigPlanet 3 PC's Discord status from the game (runtime_discord.c, merge X2). */
void runtime_discord_start(void);
int runtime_lbp3_report_context(char *out, size_t size);
const char *runtime_thread_name(void);
/* LBP3_60FPS_PROBE: which memory the extra frame writes and who writes it (runtime_lbp3_probe.c). */
void lbp3_probe_init(unsigned char *image, uint64_t size);
int lbp3_probe_before_mid(void);
void lbp3_probe_after_mid(void);
void lbp3_probe_after_real(void);
int runtime_file_open_movie(char *name, size_t size);
/* Free camera input from the controllers (runtime_pad.c): axes lx, ly, rx, ry, l2, r2 (-1..1 / 0..1); 1 when read. */
int runtime_pad_freecam_read(float axes[6], uint32_t *buttons);
/* LBPPC_SAMPLE: thread samples and the flip watchdog (runtime_sampler.c, Windows; nothing elsewhere). */
void runtime_sampler_start(const void *image, uint64_t size);
/* Local players 2-4 logging in and out (runtime_services.c; runtime_pad.c calls it). */
void runtime_user_login(int32_t user, int login);
uintptr_t runtime_audio_resolve(const char *name);
void runtime_audio_report(void);
uintptr_t runtime_pad_resolve(const char *name);
void runtime_pad_report(void);
uintptr_t runtime_rtc_resolve(const char *name);
const char *runtime_file_user_dir(void);
void runtime_savedata_configure(const char *title);
uintptr_t runtime_savedata_resolve(const char *name);
void runtime_savedata_report(void);
/* lbp3 (merge M-R8; LittleBigPlanet 3 PC): OrbisSaveDataParam (1328 bytes) of a save directory of the current title,
 * and the host path of its icon0.png, for the save list with pictures (runtime_services.c). 0 when it exists. */
#define RUNTIME_SAVE_PARAM_SIZE 1328
int runtime_savedata_param(int32_t user, const char *dir, void *param);
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size);
/* LBP3 Reimagined (runtime_savebackup.c): a rolling backup of a save (folder or file, and its metadata folder) right
 * before the game writes it; the newest 15 per save kept. */
void runtime_savebackup_before_write(const char *save, const char *meta);
unsigned runtime_savebackup_count(void);
void runtime_thread_attach_host(const char *name);
/* Functions Bloodborne never imported, for other games (runtime_extra.c). */
uintptr_t runtime_extra_resolve(const char *name);
#endif
