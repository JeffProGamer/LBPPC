/* SPDX-License-Identifier: GPL-2.0-or-later
 * lbppc (merge step G2, API union): LittleBigPlanet 3 PC's C interface of the GPU library (their gpu/lbp3gpu.h), on
 * LBPPC's (gpu/bbgpu.h). Functions both have are LBPPC's, under their names (inline below); the ones only they have are
 * declared here and implemented in gpu/shim/lbp3_api_union.cpp with LBPPC's behaviour until the step that owns each
 * feature (settings and menu G2, 60 fps S1-S3, free camera / teleport / mouse X1, trophies and Discord X2) wires them.
 * Types and comments are theirs. */
#ifndef LBP3GPU_H
#define LBP3GPU_H
#include <stdint.h>
#include <stdio.h>
#include "bbgpu.h"
#include "../src/trophy_info.h" /* RuntimeTrophy (merge M-R7: the menu's Trophies page) */
#ifdef __cplusplus
extern "C" {
#endif
/* ---- Both have it: LBPPC's. ---- */
static inline void lbp3gpu_register_kernel(void) { bbgpu_register_kernel(); }
static inline uintptr_t lbp3gpu_resolve(const char *scoped_nid) { return bbgpu_resolve(scoped_nid); }
static inline int lbp3gpu_handle_fault(void *ucontext, void *address) { return bbgpu_handle_fault(ucontext, address); }
static inline void lbp3gpu_dump_guest_writes(void *ucontext) { bbgpu_dump_guest_writes(ucontext); }
static inline int lbp3gpu_text_input_begin(const char *initial_utf8, const char *prompt_utf8) {
    return bbgpu_text_input_begin(initial_utf8, prompt_utf8);
}
static inline int lbp3gpu_text_input_poll(char *out_utf8, uint64_t size) { return bbgpu_text_input_poll(out_utf8, size); }
static inline int lbp3gpu_overlay_captures_input(void) { return bbgpu_overlay_captures_input(); }
static inline unsigned lbp3gpu_symbol_count(void) { return bbgpu_symbol_count(); }

/* ---- Only theirs. ---- */
/* A list for the player to choose from, drawn over the game (save list). images: a PNG path per
 * item drawn beside it (NULL array or entry: none). begin: 0 when no window exists.
 * poll: -1 while open, -2 cancelled, else the chosen index. (LBPPC: not drawn yet, begin returns 0.) */
int lbp3gpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus);
int lbp3gpu_choice_poll(void);
/* A trophy unlock notice in the corner for a few seconds (queued after any shown one).
 * icon: PNG path or NULL; name: UTF-8, may be empty; grade: 1 platinum .. 4 bronze, 0 unknown. */
void lbp3gpu_trophy_notice(const char *icon, const char *name, int grade);
/* lbppc: the same corner notice with two lines of its own (runtime_pad.c: how to join local co-op). Any thread. */
void lbp3gpu_notice(const char *title, const char *text);
/* Controllers tab settings (lbp3.ini pad_background, gyro, gyro_sensitivity; F66). */
int lbp3gpu_pad_background(void);
/* lbppc: "Local co-op" (lbppc.ini local_coop, on by default; live): 0 = one player, nobody joins (runtime_pad.c). */
int lbp3gpu_local_coop(void);
int lbp3gpu_gyro_enabled(void);
float lbp3gpu_gyro_sensitivity(void);
/* Local players (F66): keyboard's player (0 none, 1-4); player p's (0-3) controller choice
 * ("auto", "none" or "GUID|name"; returns 0 if unset); what player p has now, for F1. */
int lbp3gpu_keyboard_player(void);
/* F1 > Controllers > Button mapping (lbp3.ini pad_map / key_map, LBP3_PAD_MAP syntax): copies them
 * (NULL/0 sizes: no copy) and returns a version that changes whenever they change. */
int lbp3gpu_button_maps(char *pad, uint64_t pad_size, char *keys, uint64_t keys_size);
/* F1 > Overlay > "Discord status" (lbp3.ini discord, on by default). */
int lbp3gpu_discord_enabled(void);
/* F1 > Trophies (lbp3.ini trophies; PT3-TROPHY): 1 when trophies unlock and pop up. Not chosen: on with
 * a trophy key, off without one. */
int lbp3gpu_trophies_enabled(void);
int lbp3gpu_player_pad(int player, char *out, uint64_t size);
/* lbppc (merge M-R8): counts changes of the controller choices (runtime_pad.c re-assigns when it moves); the menu's
 * save chooser switch (runtime_services.c's SaveDataDialog list; off by default). */
unsigned lbp3gpu_player_pad_version(void);
int lbp3gpu_save_chooser(void);
void lbp3gpu_player_status(int player, const char *text);
/* Hang watchdog (src/runtime_sampler.c): VideoOut flips completed / submitted by the guest. */
uint64_t lbp3gpu_flips_done(void);
uint64_t lbp3gpu_flips_submitted(void);
/* lbppc (merge M-R7): flips the guest asked for (sceGnmSubmitAndFlip*), before the GPU thread processed them. */
uint64_t lbp3gpu_guest_flips(void);
/* Hang watchdog: GPU state (timeline wait in progress, queue trace, breadcrumbs) into out. */
void lbp3gpu_hang_report(FILE *out);
/* LittleBigPlanet 3 60 fps mode (src/runtime_lbp3_60fps.c): 1 while the menu option is on and
 * frame generation is off (checked every main-loop pass); status = Lbp3Settings::Lbp3FpsStatus. */
int lbp3gpu_60fps_wanted(void);
void lbp3gpu_60fps_status(int status);
/* The guest's last sceGnmSubmitAndFlipCommandBuffers (video handle, buffer, flip arg): 60 fps test
 * mode D presents that buffer again. 0 = none yet. */
int lbp3gpu_last_flip(int *handle, int *index, int64_t *arg);
/* 60 fps test G: the guest's next submit-and-flip completes at once (flip status, flip event,
 * buffer labels) without being presented or waiting for a vblank. */
void lbp3gpu_discard_next_flip(int on); /* 1 before that flip, 0 after it (a flip that never came) */
/* Present kind of the guest's next flip ('E' extra, 'R' real, 'S' single), printed by present dumps. */
void lbp3gpu_mark_next_flip(int kind);
/* LittleBigPlanet 3 free camera (gpu/shim/lbp3_freecam.cpp, src/runtime_lbp3_60fps.c): the menu / F7
 * settings and the mouse input since the last poll (mouse deltas in pixels, consumed). Returns active. */
typedef struct Lbp3FreecamInput {
    int active, pause, hide_ui, pad, menu, rmb, lock;
    unsigned reset;
    float fov, speed, look, mouse_dx, mouse_dy;
} Lbp3FreecamInput;
int lbp3gpu_freecam_poll(Lbp3FreecamInput *out);
void lbp3gpu_freecam_info(float game_fov, float x, float y, float z);
void lbp3gpu_freecam_set_active(int on);
/* lbp3: LittleBigPlanet 3 teleport (F86, gpu/shim/lbp3_teleport.cpp, src/runtime_lbp3_60fps.c). The runtime reports
 * player 1 before every sim step (main game thread) and takes at most one request there: kind 1 = to x,y (and z when
 * has_z), kind 2 = to the free camera's look point on Sackboy's layer. result = what happened (F1 status, log). */
typedef struct Lbp3TeleportReport {
    int valid, controllable, freecam;
    float x, y, z;
    char level[96];
} Lbp3TeleportReport;
typedef struct Lbp3TeleportRequest {
    int kind, has_z;
    float x, y, z;
    char what[64];
} Lbp3TeleportRequest;
void lbp3gpu_teleport_report(const Lbp3TeleportReport *report);
int lbp3gpu_teleport_take(Lbp3TeleportRequest *out);
void lbp3gpu_teleport_result(const char *text);
/* LittleBigPlanet 3 native mouse in Create mode (gpu/shim/lbp3_mouse.cpp, src/runtime_lbp3_mouse.c, R18):
 * pointer position (0..1 of the window), SDL button bits (1 left, 2 middle, 4 right, 8 back, 16 forward;
 * clicks since the last poll included), wheel notches since the last poll (consumed). Returns enabled. */
typedef struct Lbp3MouseInput {
    int enabled, buttons_enabled, menus_enabled, captured, inside, focus;
    unsigned seq, buttons;
    float u, v, wheel, du, dv, speed; /* du, dv: motion since the last poll (fraction of the window), consumed */
    int relative;                     /* the pointer is captured (relative mode) */
} Lbp3MouseInput;
int lbp3gpu_mouse_poll(Lbp3MouseInput *out);
void lbp3gpu_mouse_want_relative(int on); /* capture / hide the pointer (Popit cursor mode) */

/* lbppc (merge M-R7): what the in-game menu's Players, Trophies and Recording pages read from the runtime. The
 * runtime (src/probe.c) hands the functions over once after bbgpu_init; renderer tests never do, and the pages then
 * say "not available". Their overlay called runtime_trophy_count / runtime_pad_binding directly. */
typedef struct Lbp3PadPlayer {
    int32_t connected;   /* a controller drives this player now */
    int32_t motion;      /* its motion sensors are on */
    int32_t light_set;   /* the game set a light bar colour (light) */
    uint8_t light[3];
    char name[128];      /* the controller's name, empty without one */
} Lbp3PadPlayer;
/* LBP3 Reimagined: the loaded level's lighting, read from the game's memory (runtime_lbp3_environment). Offsets from the
 * game's own reflection tables (1.28): the level settings' SunColor +0x0, AmbientColor +0x40, SunPosition +0x50,
 * SunMultiplier +0x60, FogNear +0x64, FogFar +0x68, Exposure +0x6c, SunPositionScale +0x70; PWorld's live Global
 * Lighting (what a Global Lighting Switch blends): LightingFactor +0x570, ColorCorrectionFactor +0x574,
 * FogFactor +0x578, FogTintFactor +0x57c, DarknessFactor +0x580. */
typedef struct Lbp3Environment {
    float sun_color[4], sun_position[4];
    float sun_multiplier, sun_position_scale, exposure, fog_near, fog_far;
    int has_sun;      /* the level settings were found: the sun fields are the level's */
    float lighting, colour_correction, fog, fog_tint, darkness;
    int has_global;   /* PWorld was readable: the Global Lighting fields are live */
} Lbp3Environment;
/* LBP3 Reimagined: a Tag (PSwitchKey, part 26) in the loaded level: its colour, and where its thing (and that thing's
 * parent: the object a Microchip sits on) is in the world (PPos WorldPosition +0x60, translation row). */
typedef struct Lbp3Tag {
    int kind;        /* 26 a Tag (PSwitchKey), 33 a Microchip (PMicroChip) */
    char name[40];   /* a Microchip's Name (+0x68), as found: UTF-16 or bytes, behind a pointer or in place */
    unsigned char raw[24]; /* the 24 bytes at the Microchip's +0x68 (for finding how the name is kept) */
    int colour;      /* PSwitchKey +0x10 Key.ColourIndex */
    int dummy;       /* +0x28 bit 1 IsDummy */
    float pos[3];    /* the tag's thing, world */
    float parent_pos[3]; /* its parent thing's, world (0 when it has none) */
    int has_parent;
    /* the parent thing's outline (its shape's world polygon: shape part +0x130 data, +0x138 count, x y z w points):
     * box in the world (x min, y min, x max, y max), how much of the box it fills (a circle ~0.79, a box 1) */
    float bounds[4];
    float fill;
    int has_bounds;
} Lbp3Tag;
typedef struct Lbp3RuntimeServices {
    int (*trophy_count)(char *title, uint64_t title_size);  /* src/runtime_trophies.c (trophy_info.h) */
    int (*trophy_get)(int index, RuntimeTrophy *out);
    int (*pad_player)(int player, Lbp3PadPlayer *out);     /* player 0..3; returns the local player count */
    const char *(*user_dir)(void);                         /* runtime_file_user_dir */
    /* LBP3 Reimagined: where the player is (runtime_lbp3_place: "In the Pod", "Playing ...", "Loading", ...);
     * the version badge waits until the player is in the game. Any thread. */
    void (*place)(char *details, size_t details_size, char *state, size_t state_size);
    /* LBP3 Reimagined: the loaded level's sun and live Global Lighting; 0 when no level is loaded. Any thread. */
    int (*environment)(Lbp3Environment *out);
    /* LBP3 Reimagined: up to `max` tags of the loaded level; returns how many were written. Any thread. */
    int (*tags)(Lbp3Tag *out, int max);
    /* LBP3 Reimagined: the level's view-projection, row-major (clip = m * (x, y, z, 1)); 0 while not known. */
    int (*camera)(float out[16]);
    /* LBP3 Reimagined: a game loading screen is up: 1 the boot loader, 2 the in-game loader (a level); 0 none. */
    int (*loading_screen)(void);
    /* LBP3 Reimagined: the level slot's type (5 the Pod, 2/3 a moon, ...) and whether the level is the Pod; -1 unknown. */
    int (*slot)(int *is_pod);
    /* LBP3 Reimagined: the game's loading-screen UI fade, 0..1 (its "Connecting / Loading" badge is up above 0). */
    float (*loading_alpha)(void);
    /* LBP3 Reimagined: the LBP1 / LBP2 content import is running (its own thread). */
    int (*importing)(void);
    /* LBP3 Reimagined: the game's "Loading..." badge is being drawn (its animation changing). */
    int (*badge_active)(void);
} Lbp3RuntimeServices;
void lbp3gpu_set_runtime(const Lbp3RuntimeServices *services);
int runtime_pad_player(int player, Lbp3PadPlayer *out); /* src/runtime_pad.c (the runtime's, for the services) */
#ifdef __cplusplus
}
#endif
#endif
