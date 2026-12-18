// SPDX-License-Identifier: GPL-2.0-or-later
// LBP3 Reimagined: the top-left version badge (v1.28 -> v1.30 REIMAGINED, drawn by Dear ImGui over the frame), its
// LittleBigPlanet fonts, and the settings of the sun raycast pass (post_process.frag). Only what is shown changes:
// the game, its files and the network/protocol version (1.28, which Refresh and shadNet expect) stay as they are.
//
// lbppc.ini keys (BbSettings::RegisterKeys): reimagined_badge, reimagined_badge_stay, sun_raycast,
// sun_quality, sun_pitch, sun_yaw, sun_intensity, sun_scatter, sun_shadow_softness, sun_shadow_tint (r,g,b 0..1),
// sun_follow_level.
#pragma once

#include <atomic>
#include <vector>

struct ImGuiIO;
struct ImFont;

namespace Reimagined {

/// What the badge says the game's version is: the game's own (and the server's) version stays 1.28.
inline constexpr const char* GameVersion = "v1.28";
inline constexpr const char* ShownVersion = "v1.30";
inline constexpr const char* Edition = "REIMAGINED";

enum SunQuality { SunLow, SunMedium, SunHigh, SunQualityCount };
inline constexpr const char* SunQualityNames[SunQualityCount] = {"Low", "Medium", "High"};
/// Ray-march samples per pixel for each preset (post_process.frag): Low 16, Medium 32, High 64.
inline constexpr int SunSamples[SunQualityCount] = {16, 32, 64};

struct Values {
    std::atomic<bool> badge{true};         ///< the version badge at start (and on Replay)
    std::atomic<bool> badge_stay{true}; ///< after its intro the badge stays top left, a little smaller
    /// The Reimagined loading screens: the start-up's REIMAGINED stamp and the level loading card (reimagined_loading).
    std::atomic<bool> loading{true};
    std::atomic<bool> sun_raycast{false};
    std::atomic<int> sun_quality{SunMedium};
    std::atomic<float> sun_pitch{38.0f};  ///< degrees above the horizon (0..90)
    std::atomic<float> sun_yaw{-35.0f};   ///< degrees, 0 = straight ahead; negative = from the left (-90..90)
    std::atomic<float> sun_intensity{0.55f};
    std::atomic<float> sun_scatter{0.35f};  ///< fog / haze the light scatters in
    std::atomic<float> sun_shadow_softness{0.5f};
    /// The colour contact shadows darken toward (0,0,0: plain darkening, as before; a cool blue for skylit shade).
    std::atomic<float> sun_shadow_tint_r{0.0f}, sun_shadow_tint_g{0.0f}, sun_shadow_tint_b{0.0f};
    /// Follow the loaded level: its sun's direction and colour, and its Global Lighting (Global Lighting Switch).
    std::atomic<bool> sun_follow_level{true};
    /// REFLECTION chips: a Microchip named REFLECTION gives its object a mirror finish (lbppc.ini reflection_chips,
    /// reflection_strength 0..1).
    std::atomic<bool> reflection_chips{true};
    std::atomic<float> reflection_strength{0.6f};
};
Values& Get();

/// Present thread, after the menu's own fonts: Core Bandi Face (the lettering) and Popit (the icons) from the
/// LittleBigPlanet fonts folder (LBPPC_REIMAGINED_FONTS, then ./fonts next to the game, then
/// E:/LBP3 REIMAGINED/Fonts/LittleBigPlanet). Missing files fall back to the menu's Fredoka and a drawn icon.
void LoadFonts(ImGuiIO& io);
ImFont* Lettering(); ///< nullptr when Core Bandi Face was not found
ImFont* Icons();     ///< nullptr when Popit was not found

/// The badge is on screen (animating, or pinned): the overlay draws this frame.
bool BadgeVisible();
/// Present thread, inside an ImGui frame: advances the spring animation by `dt` seconds and draws the badge.
/// `scale`: the UI scale (1 at 1080p).
void DrawBadge(float dt, float scale);
/// The loading screens are on screen (the game is starting up or loading a level): the overlay draws this frame.
bool LoadingVisible();
/// Present thread, inside an ImGui frame: the start-up's REIMAGINED stamp, or the level loading card in the corner,
/// over the game's own loading screen (which stays as it is).
void DrawLoading(float dt, float scale);
/// Plays the badge's intro again (the menu's Replay button). Any thread.
void ReplayBadge();

/// The sun raycast pass's push constants, from the settings (post_process.frag reads the same layout).
struct SunPass {
    float dir_x = 0.0f, dir_y = 0.0f; ///< where the sun is on screen (uv; may be outside 0..1)
    float intensity = 0.0f;           ///< 0: the pass is off
    float scatter = 0.0f;
    float softness = 0.0f;
    unsigned samples = 0;
    float tint_r = 1.0f, tint_g = 0.86f, tint_b = 0.62f; ///< the light's colour (the level's SunColor when followed)
    float shadow_r = 0.0f, shadow_g = 0.0f, shadow_b = 0.0f; ///< the colour contact shadows darken toward
    bool emitter = false; ///< the source is a RAYCAST chip's object on screen: drawn as a light of its own
};
/// The pass's values: the menu's, or (sun_follow_level, a level loaded) the level's own sun direction and colour, its
/// strength and haze following the level's live Global Lighting (what a Global Lighting Switch changes).
SunPass CurrentSun();

/// The REFLECTION pass's push constants (post_process.frag mirror_finish): where a REFLECTION chip's object is on
/// screen (uv box), how strong, and whether its outline is round (an ellipse) or boxy. strength 0: off.
struct ReflectionPass {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    float strength = 0.0f;
    bool round = false;
    // for screen-space reflections: the mirror's front plane (world z), the camera (row-major view-projection) and its
    // inverse; has_camera false: the pass falls back to mirroring the picture above the object
    float plane_z = 0.0f;
    float vp[16]{}, inv_vp[16]{};
    bool has_camera = false;
    // reimagined_refl_debug.txt in the game's folder: "off" draws no mirror, "debug" the diagnostic picture
    int debug = 0;
};
ReflectionPass CurrentReflection();

/// Photos (bbgpu_photo_effects): the presenter, before a frame's settings: an id (> 0) when this frame is to be kept for
/// a photo (made twice: the effects forced on until PhotoForced, copied; then as shown, copied); 0 otherwise.
unsigned PhotoBegin();
void PhotoForced();
/// The presenter, once a frame: a finished photo to write into the GPU images over these addresses (bbgpu_photo_upload).
struct PhotoUpload {
    std::vector<unsigned char> rgba; // rows of width * 4
    unsigned width = 0, height = 0;
    std::vector<unsigned long long> addresses;
};
bool TakePhotoUpload(PhotoUpload& out);
/// The presenter, once a kept frame's picture is in memory: `which` 0 as shown, 1 with the effects (RGBA, at most 960 wide).
void PhotoStore(unsigned id, int which, std::vector<unsigned char> rgba, unsigned width, unsigned height);

} // namespace Reimagined
