// SPDX-License-Identifier: GPL-2.0-or-later
// LBP3 Reimagined: version badge, its fonts and the sun raycast settings (lbp3_reimagined.h).
#include "lbp3_reimagined.h"
#include "lbp3_png.h"
#include "lbp3_frame_peek.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "bbport_settings.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "lbp3_runtime.h" // LBP3 Reimagined: where the player is (the badge waits for the game)
#include "lbp3_ui_style.h"

#ifdef _WIN32
#include <windows.h>
#endif

// the draws of the game's last frame (the video out driver writes it once a game frame)
std::atomic<unsigned> g_reimagined_frame_draws{0};

namespace FramePeek {
namespace {
std::atomic<bool> wanted{false};
std::mutex mutex;
Sample latest;
uint32_t count = 0;
} // namespace
void Want(bool want) { wanted.store(want, std::memory_order_relaxed); }
bool Wanted() { return wanted.load(std::memory_order_relaxed); }
void Store(Sample& sample) {
    std::scoped_lock lock{mutex};
    sample.seq = ++count;
    latest = sample;
}
bool Latest(Sample& out) {
    std::scoped_lock lock{mutex};
    if (!latest.seq) return false;
    out = latest;
    return true;
}
} // namespace FramePeek

namespace Reimagined {

namespace {

constexpr float Pi = 3.14159265f;

ImFont* font_lettering = nullptr;
ImFont* font_icons = nullptr;
// the player's colour (the loading screens' paint, the Pod badge's star ring, the version badge's confetti): the game's
// green until the colour is known
ImU32 ring_colour = IM_COL32(140, 198, 63, 255);

// ---------------------------------------------------------------------------------------------------------------
// lbppc.ini keys
// ---------------------------------------------------------------------------------------------------------------

float Clampf(const std::string& value, float lo, float hi, float fallback) {
    char* end = nullptr;
    const float f = std::strtof(value.c_str(), &end);
    return end == value.c_str() || !std::isfinite(f) ? fallback : std::clamp(f, lo, hi);
}

bool SetKey(const std::string& key, const std::string& value) {
    Values& v = Get();
    const int i = std::atoi(value.c_str());
    if (key == "reimagined_badge") {
        v.badge = i != 0;
    } else if (key == "reimagined_badge_stay") {
        v.badge_stay = i != 0;
    } else if (key == "reimagined_loading") {
        v.loading = i != 0;
    } else if (key == "sun_raycast") {
        v.sun_raycast = i != 0;
    } else if (key == "sun_quality") {
        int q = SunMedium;
        for (int n = 0; n < SunQualityCount; ++n) {
            std::string lower = SunQualityNames[n];
            for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (value == lower) q = n;
        }
        if (!value.empty() && std::isdigit(static_cast<unsigned char>(value[0]))) q = std::clamp(i, 0, SunQualityCount - 1);
        v.sun_quality = q;
    } else if (key == "sun_pitch") {
        v.sun_pitch = Clampf(value, 0.0f, 90.0f, 38.0f);
    } else if (key == "sun_yaw") {
        v.sun_yaw = Clampf(value, -90.0f, 90.0f, -35.0f);
    } else if (key == "sun_intensity") {
        v.sun_intensity = Clampf(value, 0.0f, 2.0f, 0.55f);
    } else if (key == "sun_scatter") {
        v.sun_scatter = Clampf(value, 0.0f, 1.0f, 0.35f);
    } else if (key == "sun_follow_level") {
        v.sun_follow_level = i != 0;
    } else if (key == "reflection_chips") {
        v.reflection_chips = i != 0;
    } else if (key == "reflection_strength") {
        v.reflection_strength = Clampf(value, 0.0f, 1.0f, 0.6f);
    } else if (key == "sun_shadow_softness") {
        v.sun_shadow_softness = Clampf(value, 0.0f, 1.0f, 0.5f);
    } else if (key == "sun_shadow_tint") {
        // "r,g,b", each 0..1; anything unreadable leaves the plain (black) shadow
        float c[3] = {0.0f, 0.0f, 0.0f};
        if (std::sscanf(value.c_str(), "%f,%f,%f", &c[0], &c[1], &c[2]) == 3) {
            for (float& x : c) x = (x == x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f;
        } else {
            c[0] = c[1] = c[2] = 0.0f;
        }
        v.sun_shadow_tint_r = c[0];
        v.sun_shadow_tint_g = c[1];
        v.sun_shadow_tint_b = c[2];
    } else {
        return false;
    }
    return true;
}

void SaveKeys(FILE* file) {
    const Values& v = Get();
    std::string quality = SunQualityNames[std::clamp(v.sun_quality.load(), 0, SunQualityCount - 1)];
    for (char& c : quality) c = char(std::tolower(static_cast<unsigned char>(c)));
    std::fprintf(file,
                 "reimagined_badge=%d\nreimagined_badge_stay=%d\nsun_raycast=%d\nsun_quality=%s\nsun_pitch=%.1f\n"
                 "sun_yaw=%.1f\nsun_intensity=%.2f\nsun_scatter=%.2f\nsun_shadow_softness=%.2f\nsun_follow_level=%d\n"
                 "reflection_chips=%d\nreflection_strength=%.2f\nreimagined_loading=%d\n"
                 "sun_shadow_tint=%.3f,%.3f,%.3f\n",
                 int(v.badge.load()), int(v.badge_stay.load()), int(v.sun_raycast.load()), quality.c_str(),
                 v.sun_pitch.load(), v.sun_yaw.load(), v.sun_intensity.load(), v.sun_scatter.load(),
                 v.sun_shadow_softness.load(), int(v.sun_follow_level.load()), int(v.reflection_chips.load()),
                 v.reflection_strength.load(), int(v.loading.load()), v.sun_shadow_tint_r.load(),
                 v.sun_shadow_tint_g.load(), v.sun_shadow_tint_b.load());
}

[[maybe_unused]] const bool keys_registered = (BbSettings::RegisterKeys(&SetKey, &SaveKeys), true);

// ---------------------------------------------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------------------------------------------

std::filesystem::path ExeDir() {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return std::filesystem::path(buffer).parent_path();
#else
    std::error_code ec;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return self.parent_path();
#endif
    return std::filesystem::current_path();
}

// The first folder that has `file`, in the order lbp3_reimagined.h gives.
std::string FindFont(const char* file) {
    std::vector<std::filesystem::path> folders;
    if (const char* env = std::getenv("LBPPC_REIMAGINED_FONTS"); env && *env) folders.emplace_back(env);
    const auto exe = ExeDir();
    folders.push_back(exe / "fonts");
    folders.push_back(std::filesystem::path("fonts"));
    folders.push_back(exe.parent_path() / "Fonts" / "LittleBigPlanet");
    folders.push_back(exe.parent_path().parent_path() / "Fonts" / "LittleBigPlanet");
    folders.push_back(std::filesystem::path("E:/LBP3 REIMAGINED/Fonts/LittleBigPlanet"));
    for (const auto& folder : folders) {
        std::error_code ec;
        const auto path = folder / file;
        if (std::filesystem::is_regular_file(path, ec)) return path.string();
    }
    return {};
}

// ---------------------------------------------------------------------------------------------------------------
// Springs: a damped harmonic oscillator, x'' = -k (x - target) - c x', stepped at a fixed 240 Hz so the wobble is
// the same at 30, 60 or 144 presents a second.
// ---------------------------------------------------------------------------------------------------------------

struct Spring {
    float x = 0.0f, v = 0.0f, target = 0.0f;
    float stiffness = 260.0f, damping = 14.0f;
    void Step(float dt) {
        const float a = -stiffness * (x - target) - damping * v;
        v += a * dt;
        x += v * dt;
    }
    void Kick(float impulse) { v += impulse; }
    void Snap(float value) {
        x = target = value;
        v = 0.0f;
    }
};

// The badge's timeline (seconds since its intro started). It starts only once the player is in the game (the Pod, a
// level, Create: runtime_lbp3_place), never over the boot logos, the intro film or a loading screen.
constexpr float MedalAt = 0.55f;                       // the pod medallion pops in, spinning
constexpr float ScribbleAt = 1.15f, ScribbleTime = 0.35f; // an ink scribble crosses out v1.28
constexpr float FlipAt = 1.65f;                        // v1.28 squashes away...
constexpr float NewAt = 1.80f;                         // ...and v1.30 springs in, with sparkles and score bubbles
constexpr float StickerAt = 2.25f;                     // the red sticker is slapped on
constexpr float LetterAt = 2.40f, LetterGap = 0.06f;   // R-E-I-M-A-G-I-N-E-D stamped one letter at a time
constexpr float ShineAt = 3.30f, ShineTime = 0.7f, ShineEvery = 9.0f; // a shine runs over the card now and then
constexpr float RestAt = 6.0f;   // staying: the frame fades away, the words stay, see-through, at RestScale
constexpr float LeaveAt = 7.5f;  // not staying: it pops away
constexpr float SettleIn = 1.2f; // in the game this long before the first intro (the first frames of the Pod)
constexpr float FallbackDelay = 8.0f; // no place known (not LBP3 1.28): the intro this long after the overlay starts
constexpr float RestScale = 0.82f;
constexpr float RestTextAlpha = 0.55f; // the words at rest: seen, but the game shows through
constexpr float CardW = 360.0f, CardH = 112.0f; // at 1080p
constexpr int LetterCount = 10;  // REIMAGINED
constexpr int MaxParticles = 160;
constexpr float SewTime = 0.85f; // after landing: the stitches sewn round the card

struct Particle {
    float x, y, vx, vy, life, max, size, turn;
    int kind; // 0 cardboard dust, 1 sparkle, 2 score bubble, 3 a pop ring (size: its widest), 4 confetti
    ImU32 color = 0;
};

struct Badge {
    std::mutex mutex;
    bool started = false, landed = false, medal_done = false, flipped = false, new_done = false, sticker_done = false;
    bool leaving = false;
    int letters_done = 0;
    float time = 0.0f, step_left = 0.0f, next_shine = ShineAt, shine = -1.0f;
    // Springs (badge units: 1080p pixels, angles in radians).
    Spring drop{-230.0f, 0.0f, 0.0f, 170.0f, 10.0f};   // the card falls in from above the screen
    Spring swing{0.0f, 0.0f, 0.0f, 95.0f, 5.5f};       // and swings like a hanging tag
    Spring squash_x{1.0f, 0.0f, 1.0f, 420.0f, 16.0f};  // the landing's squash and stretch
    Spring squash_y{1.0f, 0.0f, 1.0f, 420.0f, 16.0f};
    Spring medal{0.0f, 0.0f, 0.0f, 260.0f, 12.0f};     // the medallion's size
    Spring spin{0.0f, 0.0f, 0.0f, 110.0f, 8.0f};       // its turn
    Spring old_text{1.0f, 0.0f, 1.0f, 320.0f, 18.0f};  // v1.28's horizontal size
    Spring new_text{0.0f, 0.0f, 0.0f, 300.0f, 12.0f};  // v1.30's
    Spring sticker{0.0f, 0.0f, 0.0f, 380.0f, 15.0f};   // the red sticker under it
    Spring letters[LetterCount];                       // each letter of REIMAGINED
    Spring rest{0.0f, 0.0f, 0.0f, 60.0f, 11.0f};       // 0 the whole badge, 1 the words only (RestScale)
    Spring shown{1.0f, 0.0f, 1.0f, 230.0f, 14.0f};     // 0 while the player is not in the game (loading, films)
    Particle parts[MaxParticles];
    int part_count = 0;
    unsigned rng = 0x5eed1234u;
    float scribble = 0.0f; // 0..1 drawn
    float sew = 0.0f;      // 0..1 of the card's stitches sewn (after landing)

    float Random(float lo, float hi) {
        rng = rng * 1664525u + 1013904223u;
        return lo + (hi - lo) * float((rng >> 8) & 0xFFFF) / 65535.0f;
    }
    void Add(int kind, float x, float y, float vx, float vy, float life, float size) {
        if (part_count == MaxParticles) return;
        parts[part_count++] = {x, y, vx, vy, life, life, size, Random(-6.0f, 6.0f), kind, 0};
    }
    void Restart() {
        started = true;
        landed = medal_done = flipped = new_done = sticker_done = leaving = false;
        letters_done = 0;
        time = step_left = scribble = sew = 0.0f;
        next_shine = ShineAt;
        shine = -1.0f;
        drop.Snap(-230.0f);
        drop.target = 0.0f;
        swing.Snap(0.34f);
        swing.target = -0.03f;
        squash_x.Snap(1.0f);
        squash_y.Snap(1.0f);
        medal.Snap(0.0f);
        spin.Snap(0.0f);
        old_text.Snap(1.0f);
        new_text.Snap(0.0f);
        sticker.Snap(0.0f);
        for (Spring& l : letters) l = Spring{0.0f, 0.0f, 0.0f, 520.0f, 17.0f};
        rest.Snap(0.0f);
        shown.Snap(1.0f);
        part_count = 0;
    }
    bool Visible() const { return started && !(leaving && shown.x < 0.02f && std::abs(shown.v) < 0.05f); }
} badge;

std::atomic<bool> replay_requested{false}; // Replay: the intro again, at once
bool first_intro_pending = true;          // the start's intro, once the player is in the game (badge.mutex)
float overlay_time = 0.0f;                // seconds the overlay has drawn while the first intro waits
float in_game_time = 0.0f;                // seconds in the game while it waits
float place_poll = 0.0f;                  // the place is read 4 times a second
bool place_known = false, in_game = false;

// "In the Pod", "Playing ...", "Creating a custom level", "Playtesting ...", "On their moon": in the game. "Starting
// up", "Loading", "Watching ..." (the intro film, cutscenes, tutorials): not.
bool InGamePlace(const char* details) {
    for (const char* prefix : {"In the", "Playing", "Creating", "Playtesting", "On their"}) {
        if (!std::strncmp(details, prefix, std::strlen(prefix))) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Drawing helpers: chunky ink outline + hard drop shadow (the in-game sticker look), text squash and turn.
// ---------------------------------------------------------------------------------------------------------------

void TransformVertices(ImDrawList* draw, int first, ImVec2 center, float sx, float sy, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    for (int i = first; i < draw->VtxBuffer.Size; ++i) {
        ImVec2& p = draw->VtxBuffer[i].pos;
        const float x = (p.x - center.x) * sx, y = (p.y - center.y) * sy;
        p = ImVec2(center.x + x * c - y * s, center.y + x * s + y * c);
    }
}

// Text centred on `center`: an ink outline `outline` px thick, a hard shadow, the fill; squashed by sx / sy and
// turned by `angle` as one piece (so the outline squashes with it).
void InkText(ImDrawList* draw, ImFont* font, float size, ImVec2 center, ImU32 fill, const char* text, float sx,
             float sy, float angle, float outline, ImVec2 shadow, ImU32 ink, ImU32 shadow_color) {
    if (!font || sx <= 0.01f || sy <= 0.01f) return;
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    const ImVec2 corner(center.x - extent.x * 0.5f, center.y - extent.y * 0.5f);
    const int first = draw->VtxBuffer.Size;
    if (shadow_color) {
        for (int d = 0; d < 8; ++d) {
            const float a = d * Pi * 0.25f;
            draw->AddText(font, size,
                          ImVec2(corner.x + shadow.x + std::cos(a) * outline, corner.y + shadow.y + std::sin(a) * outline),
                          shadow_color, text);
        }
    }
    for (int d = 0; d < 12; ++d) {
        const float a = d * Pi / 6.0f;
        draw->AddText(font, size, ImVec2(corner.x + std::cos(a) * outline, corner.y + std::sin(a) * outline), ink, text);
    }
    draw->AddText(font, size, corner, fill, text);
    TransformVertices(draw, first, center, sx, sy, angle);
}

// Multiplies the alpha of the vertices [from, to) by `alpha` (fades a part already drawn).
void FadeVertices(ImDrawList* draw, int from, int to, float alpha) {
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    if (alpha >= 0.999f) return;
    for (int i = from; i < to; ++i) {
        ImU32& c = draw->VtxBuffer[i].col;
        const unsigned a = unsigned(float((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
        c = (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    }
}

ImU32 Alpha(ImU32 color, float alpha) {
    const unsigned a = unsigned(std::clamp(alpha, 0.0f, 1.0f) * float((color >> IM_COL32_A_SHIFT) & 0xFF));
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

// The medallion: a round Popit pod button, ink rim, orange face, the Sackboy glyph (Popit 'A').
void Medallion(ImDrawList* draw, ImVec2 c, float r, float spin, float k, float wave) {
    namespace Cr = Lbp3Ui::Craft;
    draw->AddCircleFilled(ImVec2(c.x + 4.0f * k, c.y + 5.0f * k), r + 3.5f * k, IM_COL32(0, 0, 0, 150), 40);
    draw->AddCircleFilled(c, r + 3.5f * k, Cr::Ink, 40);
    draw->AddCircleFilled(c, r, Cr::Orange, 40);
    draw->AddCircleFilled(ImVec2(c.x, c.y + r * 0.18f), r * 0.86f, Cr::OrangeDark, 40);
    draw->AddCircleFilled(ImVec2(c.x, c.y - r * 0.05f), r * 0.80f, Cr::OrangeLight, 40);
    // stitches around the rim
    for (int i = 0; i < 18; ++i) {
        const float a0 = spin + i * (2.0f * Pi / 18.0f), a1 = a0 + Pi / 30.0f;
        const float rr = r - 4.0f * k;
        draw->AddLine(ImVec2(c.x + std::cos(a0) * rr, c.y + std::sin(a0) * rr),
                      ImVec2(c.x + std::cos(a1) * rr, c.y + std::sin(a1) * rr), Cr::Paper, 2.0f * k);
    }
    const float glyph = r * 2.3f; // Popit's pictures sit small in their em square
    if (font_icons) {
        const char* sackboy = "A"; // Popit.TTF 0x41: Sackboy
        InkText(draw, font_icons, glyph, ImVec2(c.x, c.y + r * 0.04f), Cr::Paper, sackboy, 1.0f, 1.0f, std::sin(spin) * 0.35f + wave,
                2.2f * k, ImVec2(0, 0), Cr::Ink, 0);
    } else {
        // No Popit: a drawn Sackboy head (two stitched eyes, a zip smile) on the pod.
        draw->AddCircleFilled(c, r * 0.55f, Cr::Card, 32);
        draw->AddCircle(c, r * 0.55f, Cr::Ink, 32, 2.5f * k);
        draw->AddCircleFilled(ImVec2(c.x - r * 0.18f, c.y - r * 0.08f), r * 0.09f, Cr::Ink);
        draw->AddCircleFilled(ImVec2(c.x + r * 0.18f, c.y - r * 0.08f), r * 0.09f, Cr::Ink);
        draw->PathArcTo(ImVec2(c.x, c.y + r * 0.05f), r * 0.26f, 0.2f * Pi, 0.8f * Pi, 12);
        draw->PathStroke(Cr::Ink, 0, 2.5f * k);
    }
}

} // namespace

Values& Get() {
    static Values values;
    return values;
}

void LoadFonts(ImGuiIO& io) {
    const std::string lettering = FindFont("Core Bandi Face.TTF");
    const std::string icons = FindFont("Popit.TTF");
    if (!lettering.empty()) {
        ImFontConfig config;
        std::snprintf(config.Name, sizeof(config.Name), "Core Bandi Face");
        font_lettering = io.Fonts->AddFontFromFileTTF(lettering.c_str(), Lbp3Ui::HeadingSize, &config);
    }
    if (!icons.empty()) {
        ImFontConfig config;
        std::snprintf(config.Name, sizeof(config.Name), "Popit");
        font_icons = io.Fonts->AddFontFromFileTTF(icons.c_str(), Lbp3Ui::HeadingSize, &config);
    }
    std::printf("Reimagined: lettering %s, icons %s\n", font_lettering ? lettering.c_str() : "(Fredoka fallback)",
                font_icons ? icons.c_str() : "(drawn fallback)");
    std::fflush(stdout);
}

ImFont* Lettering() {
    return font_lettering;
}

ImFont* Icons() {
    return font_icons;
}

void ReplayBadge() {
    replay_requested = true;
}

bool BadgeVisible() {
    if (!Get().badge) return false;
    if (replay_requested.load(std::memory_order_relaxed)) return true;
    std::scoped_lock lock{badge.mutex};
    return first_intro_pending || badge.Visible(); // the overlay draws while the first intro waits, to watch the place
}

namespace {

// A four-point sparkle: two crossed diamonds.
void Sparkle(ImDrawList* draw, ImVec2 c, float r, float turn, ImU32 color) {
    for (int arm = 0; arm < 2; ++arm) {
        const float a = turn + float(arm) * Pi * 0.5f;
        const float ca = std::cos(a), sa = std::sin(a);
        const ImVec2 p[4] = {ImVec2(c.x + ca * r, c.y + sa * r), ImVec2(c.x - sa * r * 0.22f, c.y + ca * r * 0.22f),
                             ImVec2(c.x - ca * r, c.y - sa * r), ImVec2(c.x + sa * r * 0.22f, c.y - ca * r * 0.22f)};
        draw->AddConvexPolyFilled(p, 4, color);
    }
}

// Badge-local positions (1080p pixels from the card's top-left corner) of its parts.
constexpr float MedalR = CardH * 0.36f;
constexpr float TextLeft = 14.0f + 2.0f * MedalR + 14.0f;
constexpr float TextMid = TextLeft + (CardW - 14.0f - TextLeft) * 0.5f;
constexpr float VersionY = CardH * 0.34f, StickerY = CardH * 0.76f;

void Timeline(Badge& b, bool stay) {
    const float t = b.time;
    if (!b.landed && b.drop.x > -3.0f && b.drop.v > 0.0f) { // the card hits its place: squash, swing, dust
        b.landed = true;
        b.squash_y.Kick(-5.5f);
        b.squash_x.Kick(3.8f);
        b.swing.Kick(-0.9f);
        b.sew = 0.0001f; // the needle starts round the card
        for (int i = 0; i < 16; ++i) {
            b.Add(0, b.Random(10.0f, CardW - 10.0f), CardH - 4.0f, b.Random(-160.0f, 160.0f), b.Random(-170.0f, -40.0f),
                  b.Random(0.45f, 0.9f), b.Random(3.0f, 7.0f));
        }
    }
    if (!b.medal_done && t >= MedalAt) {
        b.medal_done = true;
        b.medal.target = 1.0f;
        b.medal.Kick(9.0f);
        b.spin.target = 2.0f * Pi;
        b.spin.Kick(4.0f);
        b.Add(3, 14.0f + MedalR, CardH * 0.5f, 0.0f, 0.0f, 0.45f, MedalR * 1.9f); // a pop ring
        for (int i = 0; i < 8; ++i) {
            const float a = float(i) * 2.0f * Pi / 8.0f, speed = b.Random(110.0f, 170.0f);
            b.Add(1, 14.0f + MedalR + std::cos(a) * MedalR, CardH * 0.5f + std::sin(a) * MedalR, std::cos(a) * speed,
                  std::sin(a) * speed, b.Random(0.35f, 0.6f), b.Random(5.0f, 9.0f));
        }
    }
    b.scribble = std::clamp((t - ScribbleAt) / ScribbleTime, 0.0f, 1.0f);
    if (!b.flipped && t >= FlipAt) {
        b.flipped = true;
        b.old_text.target = 0.0f;
        b.old_text.Kick(-3.0f);
        b.swing.Kick(-0.5f);
    }
    if (!b.new_done && t >= NewAt) {
        b.new_done = true;
        b.new_text.target = 1.0f;
        b.new_text.Kick(7.0f);
        b.squash_y.Kick(2.5f);
        b.squash_x.Kick(-1.5f);
        b.Add(3, TextMid, VersionY, 0.0f, 0.0f, 0.4f, 95.0f);
        for (int i = 0; i < 12; ++i) {
            const float a = float(i) * 2.0f * Pi / 12.0f + b.Random(-0.2f, 0.2f), speed = b.Random(90.0f, 190.0f);
            b.Add(1, TextMid, VersionY, std::cos(a) * speed, std::sin(a) * speed, b.Random(0.5f, 0.9f), b.Random(6.0f, 12.0f));
        }
        for (int i = 0; i < 8; ++i) {
            b.Add(2, b.Random(TextLeft, CardW - 10.0f), b.Random(30.0f, CardH - 10.0f), b.Random(-20.0f, 20.0f),
                  b.Random(-95.0f, -50.0f), b.Random(1.2f, 2.2f), b.Random(6.0f, 13.0f));
        }
    }
    if (!b.sticker_done && t >= StickerAt) {
        b.sticker_done = true;
        b.sticker.target = 1.0f;
        b.sticker.Kick(8.0f);
    }
    while (b.letters_done < LetterCount && t >= LetterAt + float(b.letters_done) * LetterGap) {
        Spring& l = b.letters[b.letters_done];
        l.target = 1.0f;
        l.Kick(10.0f);
        b.swing.Kick(b.letters_done % 2 ? 0.12f : -0.12f);
        if (++b.letters_done == LetterCount) { // the last letter lands: a thump and a few sparkles
            b.squash_y.Kick(-3.0f);
            b.squash_x.Kick(2.0f);
            for (int i = 0; i < 6; ++i) {
                b.Add(1, TextMid + b.Random(-80.0f, 80.0f), StickerY + b.Random(-14.0f, 14.0f), b.Random(-60.0f, 60.0f),
                      b.Random(-90.0f, -20.0f), b.Random(0.4f, 0.7f), b.Random(5.0f, 9.0f));
            }
            // confetti: paper bits in the player's colour, orange, red and white, thrown up out of the sticker
            const ImU32 colours[4] = {ring_colour, Lbp3Ui::Craft::Orange, Lbp3Ui::Craft::RedDeep, Lbp3Ui::Craft::Paper};
            for (int i = 0; i < 34; ++i) {
                b.Add(4, TextMid + b.Random(-90.0f, 90.0f), StickerY + b.Random(-6.0f, 6.0f), b.Random(-170.0f, 170.0f),
                      b.Random(-420.0f, -200.0f), b.Random(1.1f, 1.8f), b.Random(5.0f, 9.0f));
                if (b.part_count) b.parts[b.part_count - 1].color = colours[i % 4];
            }
        }
    }
    if (t >= b.next_shine) {
        b.shine = 0.0f;
        b.next_shine = t + ShineEvery;
        // Sackboy turns round once and the medallion twinkles
        b.spin.target += 2.0f * Pi;
        b.spin.Kick(2.0f);
        for (int i = 0; i < 3; ++i) {
            const float a = b.Random(-Pi, Pi);
            b.Add(1, 14.0f + MedalR + std::cos(a) * MedalR * 0.9f, CardH * 0.5f + std::sin(a) * MedalR * 0.9f, 0.0f,
                  -12.0f, b.Random(0.5f, 0.8f), b.Random(6.0f, 10.0f));
        }
    }
    if (stay && t >= RestAt && b.rest.target == 0.0f) {
        b.rest.target = 1.0f;
        b.rest.Kick(1.5f);
        b.swing.Kick(0.4f);
    } else if (!stay) {
        b.rest.target = 0.0f;
    }
    if (!stay && t >= LeaveAt && !b.leaving) {
        b.leaving = true;
        b.shown.target = 0.0f;
        b.shown.Kick(2.0f); // a little hop before it pops away
        b.swing.Kick(1.6f);
    }
    if (stay && b.leaving) b.leaving = false;
}

void Step(Badge& b, float dt) {
    for (Spring* s : {&b.drop, &b.swing, &b.squash_x, &b.squash_y, &b.medal, &b.spin, &b.old_text, &b.new_text,
                      &b.sticker, &b.rest, &b.shown}) {
        s->Step(dt);
    }
    for (Spring& l : b.letters) l.Step(dt);
    if (b.shine >= 0.0f && (b.shine += dt / ShineTime) > 1.0f) b.shine = -1.0f;
    if (b.sew > 0.0f && b.sew < 1.0f) b.sew = std::min(1.0f, b.sew + dt / SewTime);
    int alive = 0;
    for (int i = 0; i < b.part_count; ++i) {
        Particle p = b.parts[i];
        p.life -= dt;
        if (p.life <= 0.0f) continue;
        if (p.kind == 0) { // dust: falls
            p.vy += 650.0f * dt;
            p.vx *= 1.0f - 1.5f * dt;
        } else if (p.kind == 1) { // sparkle: slows down
            p.vx *= 1.0f - 4.0f * dt;
            p.vy *= 1.0f - 4.0f * dt;
        } else if (p.kind == 2) { // bubble: drifts up, wobbling
            p.vx = std::sin(p.life * 5.0f + p.turn) * 18.0f;
        } else if (p.kind == 4) { // confetti: thrown up, falls fluttering
            p.vy += 520.0f * dt;
            p.vx *= 1.0f - 1.2f * dt;
            p.vy *= 1.0f - 0.9f * dt;
            p.turn += dt * 9.0f;
        }
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        b.parts[alive++] = p;
    }
    b.part_count = alive;
}

} // namespace

void DrawBadge(float dt, float k) {
    std::scoped_lock lock{badge.mutex};
    if (!Get().badge) {
        badge.started = false;
        return;
    }
    // Where the player is, four times a second (runtime_lbp3_place).
    place_poll -= dt;
    if (place_poll <= 0.0f) {
        place_poll = 0.25f;
        char details[128] = "", state[128] = "";
        if (Lbp3Runtime::Place(details, sizeof(details), state, sizeof(state)) && details[0]) {
            place_known = true;
            in_game = InGamePlace(details);
        }
    }
    const bool here = place_known ? in_game : true;
    if (first_intro_pending) {
        overlay_time += dt;
        in_game_time = place_known && in_game ? in_game_time + dt : 0.0f;
        if ((place_known && in_game_time >= SettleIn) || (!place_known && overlay_time >= FallbackDelay)) {
            first_intro_pending = false;
            replay_requested = true;
            std::printf("Reimagined: version badge intro (in the game)\n");
            std::fflush(stdout);
        }
    }
    if (replay_requested.exchange(false)) {
        first_intro_pending = false;
        badge.Restart();
    }
    if (!badge.started) return;

    badge.time += dt;
    Timeline(badge, Get().badge_stay);
    if (!badge.leaving) badge.shown.target = here ? 1.0f : 0.0f; // hidden over loading screens and films
    constexpr float FixedStep = 1.0f / 240.0f;
    badge.step_left = std::min(badge.step_left + dt, 0.25f);
    while (badge.step_left >= FixedStep) {
        badge.step_left -= FixedStep;
        Step(badge, FixedStep);
    }
    if (!badge.Visible()) {
        badge.started = false;
        return;
    }
    const float s = std::max(badge.shown.x, 0.0f) * (1.0f - (1.0f - RestScale) * std::clamp(badge.rest.x, -0.2f, 1.2f));
    if (s < 0.01f) return;

    namespace Cr = Lbp3Ui::Craft;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    ImFont* letters = font_lettering ? font_lettering : Lbp3Ui::DisplayBold();
    if (!letters) letters = ImGui::GetFont();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 anchor(viewport->Pos.x + 28.0f * k, viewport->Pos.y + 24.0f * k); // the card's top-left at rest
    const float drop = badge.drop.x;
    auto at = [&](float x, float y) { return ImVec2(anchor.x + x * k, anchor.y + (y + drop) * k); };
    const float w = CardW * k, h = CardH * k;
    const ImVec2 center = at(CardW * 0.5f, CardH * 0.5f);
    const int first = draw->VtxBuffer.Size;
    // At rest the card, the medallion and the sticker fade out; the words stay, see-through.
    const float settled = std::clamp(badge.rest.x, 0.0f, 1.0f);
    const float frame_alpha = 1.0f - settled;
    const float words_alpha = 1.0f - (1.0f - RestTextAlpha) * settled;

    // The cardboard cut-out: hard shadow, chunky ink outline, card, fibres, stitches.
    Cr::Sticker(draw, center, ImVec2(w, h), 0.0f, 16.0f * k, Cr::Card, Cr::Ink, 4.0f * k, ImVec2(6.0f * k, 7.0f * k),
                IM_COL32(0, 0, 0, 160));
    Cr::Sticker(draw, at(CardW * 0.5f, CardH * 0.75f), ImVec2(w - 6.0f * k, h * 0.45f), 0.0f, 12.0f * k,
                Alpha(Cr::CardDark, 0.4f));
    Cr::Speckle(draw, center, ImVec2(w - 8.0f * k, h - 8.0f * k), 0.0f, 9.0f * k, 1130u);
    if (badge.sew >= 1.0f || (badge.sew <= 0.0f && badge.landed)) {
        Cr::Stitch(draw, center, ImVec2(w, h), 0.0f, 16.0f * k, 7.0f * k, Cr::Paper, 2.2f * k, 7.0f * k, 5.0f * k);
    } else if (badge.sew > 0.0f) {
        // being sewn: stitches round the card from its top left, clockwise, a needle at the end of the thread
        const float in = 9.0f * k;
        const ImVec2 c0(center.x - w * 0.5f + in, center.y - h * 0.5f + in), c1(center.x + w * 0.5f - in, center.y + h * 0.5f - in);
        const ImVec2 corners[5] = {c0, ImVec2(c1.x, c0.y), c1, ImVec2(c0.x, c1.y), c0};
        const float perimeter = 2.0f * ((c1.x - c0.x) + (c1.y - c0.y));
        const float eased = 1.0f - (1.0f - badge.sew) * (1.0f - badge.sew);
        float left = perimeter * eased;
        ImVec2 tip = c0;
        for (int i = 0; i < 4 && left > 0.0f; ++i) {
            const ImVec2 a = corners[i], b = corners[i + 1];
            const float len = std::abs(b.x - a.x) + std::abs(b.y - a.y);
            const float part = std::min(len, left);
            tip = ImVec2(a.x + (b.x - a.x) * part / len, a.y + (b.y - a.y) * part / len);
            Cr::DashedLine(draw, a, tip, Cr::Paper, 2.2f * k, 7.0f * k, 5.0f * k);
            left -= part;
        }
        // the needle, slanted, with its eye
        draw->AddLine(ImVec2(tip.x - 6.0f * k, tip.y + 9.0f * k), ImVec2(tip.x + 7.0f * k, tip.y - 10.0f * k), Cr::Ink, 4.5f * k);
        draw->AddLine(ImVec2(tip.x - 6.0f * k, tip.y + 9.0f * k), ImVec2(tip.x + 7.0f * k, tip.y - 10.0f * k),
                      IM_COL32(228, 232, 238, 255), 2.5f * k);
        draw->AddCircle(ImVec2(tip.x + 5.0f * k, tip.y - 7.0f * k), 1.8f * k, Cr::Ink, 8, 1.4f * k);
    }
    const int frame_first = first;

    // The shine: a slanted light band running over the card.
    if (badge.shine >= 0.0f) {
        const float p = badge.shine;
        const float left = center.x - w * 0.5f + 6.0f * k, right = center.x + w * 0.5f - 6.0f * k;
        const float top = center.y - h * 0.5f + 6.0f * k, bottom = center.y + h * 0.5f - 6.0f * k;
        const float x = left - 60.0f * k + (right - left + 120.0f * k) * p, half = 13.0f * k, slant = 34.0f * k;
        auto cx = [&](float v) { return std::clamp(v, left, right); };
        const ImU32 light = IM_COL32(255, 250, 230, int(85.0f * std::sin(Pi * p)));
        draw->AddQuadFilled(ImVec2(cx(x - half + slant), top), ImVec2(cx(x + half + slant), top),
                            ImVec2(cx(x + half - slant), bottom), ImVec2(cx(x - half - slant), bottom), light);
    }
    FadeVertices(draw, frame_first, draw->VtxBuffer.Size, frame_alpha);

    // The medallion: pops in spinning; Sackboy keeps waving a little.
    if (badge.medal.x > 0.02f) {
        const ImVec2 medal = at(14.0f + MedalR, CardH * 0.5f);
        const int medal_first = draw->VtxBuffer.Size;
        // Sackboy waves hello as it pops in (a quick wave dying away), then keeps a gentle sway
        const float since = std::max(0.0f, badge.time - MedalAt - 0.25f);
        const float hello = 0.32f * std::exp(-since * 1.3f) * std::sin(since * 11.0f);
        Medallion(draw, medal, MedalR * k, badge.spin.x, k, std::sin(badge.time * 2.2f) * 0.10f + hello);
        TransformVertices(draw, medal_first, medal, badge.medal.x, badge.medal.x, 0.0f);
        FadeVertices(draw, medal_first, draw->VtxBuffer.Size, frame_alpha);
    }
    const int words_first = draw->VtxBuffer.Size;

    // The version: an ink scribble crosses out v1.28, it squashes away, v1.30 springs in.
    const float version_size = 46.0f * k;
    const float slide = -(TextLeft - 20.0f) * settled; // the words move into the corner as the medallion goes
    const ImVec2 version_at = at(TextMid + slide, VersionY);
    const ImVec2 shadow(3.0f * k, 4.0f * k);
    if (badge.old_text.x > 0.02f) {
        const int old_first = draw->VtxBuffer.Size;
        InkText(draw, letters, version_size, version_at, Cr::Paper, GameVersion, 1.0f, 1.0f, 0.0f, 3.0f * k, shadow,
                Cr::Ink, IM_COL32(0, 0, 0, 150));
        if (badge.scribble > 0.0f) {
            const ImVec2 ext = letters->CalcTextSizeA(version_size, FLT_MAX, 0.0f, GameVersion);
            constexpr int Points = 14;
            const float x0 = version_at.x - ext.x * 0.58f, x1 = version_at.x + ext.x * 0.58f;
            const int shown = std::max(1, int(badge.scribble * Points));
            for (int i = 0; i <= shown; ++i) {
                const float u = float(i) / Points;
                draw->PathLineTo(ImVec2(x0 + (x1 - x0) * u,
                                        version_at.y + (i % 2 ? -1.0f : 1.0f) * ext.y * 0.16f + std::sin(float(i)) * 2.0f * k));
            }
            draw->PathStroke(Cr::RedDeep, 0, 5.0f * k);
        }
        const float o = badge.old_text.x;
        TransformVertices(draw, old_first, version_at, std::max(o, 0.0f), 1.0f + (1.0f - std::clamp(o, 0.0f, 1.0f)) * 0.25f,
                          0.0f);
    }
    if (badge.new_text.x > 0.02f) {
        const float n = badge.new_text.x;
        InkText(draw, letters, version_size, version_at, Cr::OrangeLight, ShownVersion, n, 2.0f - std::min(n, 1.3f), 0.0f,
                3.0f * k, shadow, Cr::Ink, IM_COL32(0, 0, 0, 150));
    }

    // REIMAGINED: a red stitched sticker slapped on, then stamped one letter at a time.
    if (badge.sticker.x > 0.02f) {
        constexpr float Tilt = -0.06f;
        const float st = badge.sticker.x;
        const float grow = st * (1.0f + std::max(0.0f, 1.0f - st) * 0.6f);
        const float letter_size = 22.0f * k;
        const ImVec2 sticker_at = at(TextMid + slide, StickerY);
        const float text_w = letters->CalcTextSizeA(letter_size, FLT_MAX, 0.0f, Edition).x;
        const ImVec2 box(text_w + 30.0f * k, 34.0f * k);
        const int sticker_first = draw->VtxBuffer.Size;
        Cr::Sticker(draw, sticker_at, ImVec2(box.x * grow, box.y * grow), Tilt, 7.0f * k, Cr::Red, Cr::Ink, 3.0f * k,
                    ImVec2(4.0f * k, 5.0f * k), IM_COL32(0, 0, 0, 150));
        if (grow > 0.5f) {
            Cr::Stitch(draw, sticker_at, ImVec2(box.x * grow, box.y * grow), Tilt, 7.0f * k, 4.0f * k,
                       IM_COL32(255, 220, 200, 255), 1.5f * k, 5.0f * k, 4.0f * k);
        }
        FadeVertices(draw, sticker_first, draw->VtxBuffer.Size, frame_alpha / std::max(words_alpha, 0.01f));
        float cursor = sticker_at.x - text_w * 0.5f;
        const float c = std::cos(Tilt), sn = std::sin(Tilt);
        for (int i = 0; i < LetterCount && Edition[i]; ++i) {
            const char one[2] = {Edition[i], 0};
            const float advance = letters->CalcTextSizeA(letter_size, FLT_MAX, 0.0f, one).x;
            const float dx = cursor + advance * 0.5f - sticker_at.x;
            cursor += advance;
            const float lx = badge.letters[i].x;
            if (lx <= 0.02f) continue;
            const ImVec2 lc(sticker_at.x + dx * c, sticker_at.y + dx * sn);
            const float big = 1.0f + std::max(0.0f, 1.0f - lx) * 1.8f; // starts big, slams down
            const float turn = Tilt + (1.0f - std::min(lx, 1.0f)) * (i % 2 ? 0.6f : -0.6f);
            InkText(draw, letters, letter_size, lc, Cr::Paper, one, big, big, turn, 2.0f * k, ImVec2(0, 0), Cr::RedDeep, 0);
        }
    }

    FadeVertices(draw, words_first, draw->VtxBuffer.Size, words_alpha);

    // Dust, sparkles and score bubbles.
    for (int i = 0; i < badge.part_count; ++i) {
        const Particle& p = badge.parts[i];
        const float life = p.life / p.max;
        const ImVec2 pos = at(p.x, p.y);
        if (p.kind == 0) {
            draw->AddCircleFilled(pos, p.size * k * (0.5f + 0.5f * life), Alpha(Cr::CardDark, life), 10);
        } else if (p.kind == 1) {
            Sparkle(draw, pos, p.size * k * (0.4f + 0.6f * life), p.turn + badge.time * 3.0f,
                    Alpha(i % 2 ? Cr::OrangeLight : Cr::White, std::min(1.0f, life * 1.5f)));
        } else if (p.kind == 2) {
            Cr::Bubble(draw, pos, p.size * k, std::min(1.0f, life * 1.6f));
        } else if (p.kind == 3) {
            const float grow = 1.0f - life;
            const float rr = p.size * k * (0.35f + 0.65f * (1.0f - (1.0f - grow) * (1.0f - grow)));
            draw->AddCircle(pos, rr, Alpha(Cr::Paper, life * 0.9f), 40, (2.0f + 5.0f * life) * k);
        } else {
            const float cw = std::cos(p.turn), sw = std::sin(p.turn);
            const float hw = p.size * k * 0.5f, hh = p.size * k * 0.28f * (0.35f + 0.65f * std::abs(std::sin(p.turn * 0.7f)));
            const ImVec2 q[4] = {ImVec2(pos.x + (-hw * cw + hh * sw), pos.y + (-hw * sw - hh * cw)),
                                 ImVec2(pos.x + (hw * cw + hh * sw), pos.y + (hw * sw - hh * cw)),
                                 ImVec2(pos.x + (hw * cw - hh * sw), pos.y + (hw * sw + hh * cw)),
                                 ImVec2(pos.x + (-hw * cw - hh * sw), pos.y + (-hw * sw + hh * cw))};
            draw->AddConvexPolyFilled(q, 4, Alpha(p.color, std::min(1.0f, life * 2.5f)));
        }
    }

    // Squash and stretch from the bottom edge; the swing (and, before it rests, a slow breath) from the top middle, like
    // a hanging tag; then the size (shown / resting) from the screen corner.
    TransformVertices(draw, first, at(CardW * 0.5f, CardH), badge.squash_x.x, badge.squash_y.x, 0.0f);
    // the breath only between the intro and the rest: the settled words stay perfectly still
    const float breath = badge.time > 3.6f ? std::sin(badge.time * 1.4f) * 0.012f * (1.0f - settled) : 0.0f;
    TransformVertices(draw, first, at(CardW * 0.5f, 0.0f), 1.0f, 1.0f, badge.swing.x + breath);
    TransformVertices(draw, first, anchor, s, s, 0.0f);
}

// ---------------------------------------------------------------------------------------------------------------
// The loading screens: over the game's own (which stays as it is), in the badge's craft style.
//  - Starting up (the game's first loading, before the intro film or the Pod): "v1.30" and a red REIMAGINED sticker
//    stamped letter by letter in the bottom right corner (clear of the game's centred logos and legal lines), a red
//    thread stitching along under it while it loads.
//  - A level loading: a Reimagined loading screen over the game's white one (the whole screen, while its loader runs):
//    blueprint paper, rising score bubbles, the big spinning Sackboy medallion, LOADING hopping letter by letter, a
//    sewn thread as the loading line, a tip on a paper strip, the version sticker. (DrawLevelCard: the corner card.)
// Shown after a moment of loading (a quick load shows nothing), popped away when the loading ends.
// ---------------------------------------------------------------------------------------------------------------
namespace {

constexpr const char* LoadingTips[] = {
    "Name a Microchip RAYCAST: its object becomes a light, with rays and a glow.",
    "Name a Microchip REFLECTION: its object becomes a mirror.",
    "Press Insert for the Reimagined menu: the badge, the sun rays, the mirrors.",
    "Your saves are backed up on their own: the last 15 are kept.",
    "The rays and the mirrors rest while the game is paused or the Popit is open.",
    "Mods in reimagined_mods replace the game's files without touching them.",
};
constexpr int OwnTipCount = int(sizeof(LoadingTips) / sizeof(LoadingTips[0]));

// The game's own "Did you know" tips, read out of the player's copy at start (scripts/loading_tips.py writes them to
// out/loading_tips.txt, run.py passes it as LBPPC_REIMAGINED_TIPS; UTF-8, one a line). None: the Reimagined tips above.
const std::vector<std::string>& GameTips() {
    static const std::vector<std::string> tips = [] {
        std::vector<std::string> list;
        const char* path = std::getenv("LBPPC_REIMAGINED_TIPS");
        if (FILE* f = path && *path ? std::fopen(path, "rb") : nullptr) {
            std::string line;
            for (int c; (c = std::fgetc(f)) != EOF;) {
                if (c == '\n') {
                    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                    if (!line.empty() && list.size() < 512) list.push_back(line);
                    line.clear();
                } else if (line.size() < 1024) {
                    line.push_back(char(c));
                }
            }
            if (!line.empty() && list.size() < 512) list.push_back(line);
            std::fclose(f);
        }
        std::printf("Reimagined: loading tips: %zu of the game's own%s\n", list.size(),
                    list.empty() ? " (none read; the card's own)" : "");
        std::fflush(stdout);
        return list;
    }();
    return tips;
}
int TipTotal() {
    const auto& game = GameTips();
    return game.empty() ? OwnTipCount : int(game.size());
}
const char* TipText(int i) {
    const auto& game = GameTips();
    const int n = TipTotal();
    i = ((i % n) + n) % n;
    return game.empty() ? LoadingTips[i] : game[size_t(i)].c_str();
}
constexpr float LoadingDelay = 0.0f; // shown at once: the game's own screen is never seen first
constexpr float LoadingGrace = 1.2f;  // the game's loader pauses (its badge dips between phases): held through gaps this long
constexpr float ImportGrace = 2.5f;   // the import runs in rounds (one import thread ends, the next starts): held this long
constexpr float LoadingMinimum = 1.6f; // once shown, at least this long (a fast PC's loads are short)
constexpr float TipEvery = 4.5f;

struct Loading {
    std::mutex mutex;
    float poll = 0.0f;
    bool loading = false;     // the place says the game is starting up or loading
    bool startup = true;      // not yet in the game once: the start-up's look
    bool ever_in_game = false;
    float time = 0.0f;        // seconds this loading screen has shown
    float waited = 0.0f;      // seconds of loading so far
    float idle = 0.0f;        // seconds since the loading was last seen
    bool importing = false;   // the last loading seen was an import
    float badge_only = 0.0f;  // seconds the badge alone has kept the screen up
    // the import: its thread ends well before the game's own import screen does (the game finishes it on its main
    // thread, its bar still filling). The game's own frame is looked at (FramePeek): the screen stays while the
    // game's import screen does (its bar is on the screen, or the frame still looks as it did), and its bar is ours.
    bool import_hold = false;
    bool seen_screen = false;  // the game's import screen (its bar) seen
    uint32_t peek_seq = 0;     // the last look used
    float reference[FramePeek::Rows][FramePeek::Columns][3]{}; // the game's import screen, as last seen
    float game_bar = -1.0f;    // the game's own bar, 0..1 (-1 not seen)
    float sig_off = 0.0f;      // seconds the game's import screen has not been seen
    float peek_age = 0.0f;     // seconds since the last new look
    float import_t = 0.0f;     // seconds of the import thread
    float hold_t = 0.0f;       // seconds held after it
    float import_p = 0.0f;     // the bar shown, 0..1
    float import_p0 = 0.0f;    // where the bar was when the thread ended
    bool release_now = false;  // the game's screen went: close without the grace
    // where this loading goes: 0 the Earth (a level that isn't the player's to edit), 1 the Moon (their moon / Create),
    // 2 the Pod (returning to it). From the place before it and the level slot the game is going to.
    int dest = 0;
    bool before_pod = false;  // the place before the loading was the Pod
    int slot_before = -1;     // the level slot's type before the loading
    int tip = 0;
    Spring shown{0.0f, 0.0f, 0.0f, 240.0f, 13.0f};
    Spring swing{0.0f, 0.0f, 0.0f, 110.0f, 6.0f};
    Spring letters[LetterCount];

    void Start() {
        time = 0.0f;
        release_now = false;
        shown.target = 1.0f;
        shown.Kick(3.0f);
        swing.Snap(0.25f);
        swing.target = 0.0f;
        for (Spring& l : letters) l = Spring{0.0f, 0.0f, 0.0f, 520.0f, 17.0f};
    }
    bool Visible() const { return shown.x > 0.01f || shown.target > 0.0f; }
} loading_screen;

// The place, four times a second: "Starting up" / "Loading" is loading; in the game (InGamePlace) ends the start-up.
void PollLoadingPlace(Loading& l, float dt) {
    l.poll -= dt;
    if (l.poll > 0.0f) return;
    l.poll = 0.25f;
    char details[128] = "", state[128] = "";
    if (!Lbp3Runtime::Place(details, sizeof(details), state, sizeof(state)) || !details[0]) {
        const bool hard = Lbp3Runtime::LoadingAlpha() > 0.05f || Lbp3Runtime::LoadingScreen() == 2 || Lbp3Runtime::Importing();
        l.badge_only = hard ? 0.0f : l.badge_only + 0.25f;
        l.loading = hard || (l.shown.target > 0.0f && l.dest != 4 && l.badge_only <= 4.0f && Lbp3Runtime::BadgeActive());
        return;
    }
    if (InGamePlace(details)) l.ever_in_game = true;
    bool is_pod = false, creating = false;
    const int slot = Lbp3Runtime::Slot(is_pod, creating);
    // the game's own loading screen: its "Connecting / Loading" badge's fade (the boot loader, level loads, the LBP1 /
    // LBP2 content screens; not the logos or the legal text), or its in-game loader flipping
    // paused (the pause menu, Settings): the game raises its loading fade for a page fetching its text (Software
    // License); that is no loading. Its loader running (a level loading from the menu) or an import still is.
    const bool paused = std::strstr(state, "Paused") != nullptr;
    // the game's badge turning keeps an open screen up between the loader's phases, never opens one; not an import's
    // (its badge keeps turning after it: the import screen hold ends that one), not once the game is in the level (in
    // create mode the badge's block keeps changing), and not for more than 4 s on its own
    const bool hard = (!paused && Lbp3Runtime::LoadingAlpha() > 0.05f) || Lbp3Runtime::LoadingScreen() == 2 || Lbp3Runtime::Importing();
    l.badge_only = hard ? 0.0f : l.badge_only + 0.25f;
    const bool badge = l.shown.target > 0.0f && l.dest != 4 && !InGamePlace(details) && l.badge_only <= 4.0f &&
                       Lbp3Runtime::BadgeActive();
    l.loading = hard || badge;
    if (!l.loading) {
        if (l.shown.target == 0.0f) l.dest = 0; // the screen closed: the next loading starts fresh
        l.before_pod = !std::strncmp(details, "In the Pod", 10);
        l.slot_before = slot;
    } else {
        // the moon: its slot types, or create mode switched on during the load (Create is always on a moon)
        const bool moon = slot == 2 || slot == 3 || creating;
        static int logged_slot = -2, logged_flags = -1;
        const int flags = int(is_pod) | int(creating) << 1;
        if (slot != logged_slot || flags != logged_flags) {
            logged_slot = slot;
            logged_flags = flags;
            std::printf("Reimagined: loading: slot %d, pod %d, create %d (before: slot %d, from the Pod %d)\n", slot,
                        int(is_pod), int(creating), l.slot_before, int(l.before_pod));
            std::fflush(stdout);
        }
        if (Lbp3Runtime::Importing()) l.dest = 4;             // importing LBP1 / LBP2 content (My Unlocks)
        else if (l.dest == 4) {}                               // still importing (the game finishes on its main thread)
        else if (!l.ever_in_game) l.dest = 3;                  // the game starting: connecting
        else if (l.before_pod && slot == 5 && !creating) l.dest = l.waited > 1.2f ? 0 : -1; // where to not known yet
        else if (l.before_pod) l.dest = moon ? 1 : 0;         // out of the Pod: to the moon, or a level
        else if (slot == 5) l.dest = 2;                        // the Pod's own slot
        else if (slot >= 0 && slot != l.slot_before) l.dest = moon ? 1 : 0; // on to another level
        else l.dest = 2;                                       // leaving a level, the slot not changed yet: the Pod
    }
}

// A stitched thread running along [a, b]: the stitches sewn so far (`p` 0..1), and a needle at the tip.
void Thread(ImDrawList* draw, ImVec2 a, ImVec2 b, float p, float k, ImU32 color, float wobble) {
    namespace Cr = Lbp3Ui::Craft;
    Cr::DashedLine(draw, a, b, Alpha(Cr::Ink, 0.35f), 2.0f * k, 7.0f * k, 6.0f * k); // the pencil guide
    const ImVec2 tip(a.x + (b.x - a.x) * p, a.y + (b.y - a.y) * p + std::sin(wobble) * 1.5f * k);
    if (p > 0.001f) Cr::DashedLine(draw, ImVec2(a.x + 2.0f * k, a.y + 2.0f * k), ImVec2(tip.x + 2.0f * k, tip.y + 2.0f * k),
                                   IM_COL32(0, 0, 0, 110), 5.0f * k, 9.0f * k, 5.0f * k);
    if (p > 0.001f) Cr::DashedLine(draw, a, tip, color, 5.0f * k, 9.0f * k, 5.0f * k);
    // the needle: a silver sliver, its eye, slanted along the way it goes
    const ImVec2 n0(tip.x - 4.0f * k, tip.y + 9.0f * k), n1(tip.x + 9.0f * k, tip.y - 12.0f * k);
    draw->AddLine(ImVec2(n0.x + 1.5f * k, n0.y + 1.5f * k), ImVec2(n1.x + 1.5f * k, n1.y + 1.5f * k), Cr::Ink, 5.0f * k);
    draw->AddLine(n0, n1, IM_COL32(228, 232, 238, 255), 3.0f * k);
    draw->AddCircle(ImVec2(n1.x - 2.0f * k, n1.y + 3.0f * k), 2.0f * k, Cr::Ink, 8, 1.5f * k);
}

void DrawStartup(Loading& l, ImDrawList* draw, ImFont* letters, ImVec2 size, float k, float alpha) {
    namespace Cr = Lbp3Ui::Craft;
    const int first = draw->VtxBuffer.Size;
    // the bottom right corner: the game's logos, credits and legal lines are centred, and stay readable
    const float corner_w = letters->CalcTextSizeA(44.0f * k, FLT_MAX, 0.0f, Edition).x + 56.0f * k;
    const ImVec2 mid(size.x - corner_w * 0.5f - 44.0f * k, size.y - 92.0f * k);
    // v1.30, springing in first
    const float v = std::clamp(l.time / 0.35f, 0.0f, 1.0f);
    InkText(draw, letters, 40.0f * k, ImVec2(mid.x, mid.y - 52.0f * k), Cr::OrangeLight, ShownVersion, v, v, 0.0f, 3.0f * k,
            ImVec2(3.0f * k, 4.0f * k), Cr::Ink, IM_COL32(0, 0, 0, 150));
    // the red sticker, then REIMAGINED stamped one letter at a time
    constexpr float Tilt = -0.04f;
    const float letter_size = 44.0f * k;
    const float text_w = letters->CalcTextSizeA(letter_size, FLT_MAX, 0.0f, Edition).x;
    const ImVec2 box(text_w + 56.0f * k, 70.0f * k);
    const float st = std::clamp((l.time - 0.25f) / 0.25f, 0.0f, 1.0f);
    const float grow = st * (1.0f + (1.0f - st) * 0.5f);
    if (grow > 0.01f) {
        Cr::Sticker(draw, mid, ImVec2(box.x * grow, box.y * grow), Tilt, 12.0f * k, Cr::Red, Cr::Ink, 4.0f * k,
                    ImVec2(5.0f * k, 7.0f * k), IM_COL32(0, 0, 0, 150));
        if (grow > 0.6f) Cr::Stitch(draw, mid, ImVec2(box.x * grow, box.y * grow), Tilt, 12.0f * k, 7.0f * k,
                                    IM_COL32(255, 220, 200, 255), 2.0f * k, 8.0f * k, 6.0f * k);
    }
    float cursor = mid.x - text_w * 0.5f;
    const float c = std::cos(Tilt), sn = std::sin(Tilt);
    for (int i = 0; i < LetterCount && Edition[i]; ++i) {
        const char one[2] = {Edition[i], 0};
        const float advance = letters->CalcTextSizeA(letter_size, FLT_MAX, 0.0f, one).x;
        const float dx = cursor + advance * 0.5f - mid.x;
        cursor += advance;
        const float lx = l.letters[i].x;
        if (lx <= 0.02f) continue;
        // once all are down, a slow wave runs through the letters while it loads
        const float wave = l.time > 1.6f ? std::sin(l.time * 3.2f - float(i) * 0.55f) * 3.0f * k : 0.0f;
        const ImVec2 lc(mid.x + dx * c, mid.y + dx * sn + wave);
        const float big = 1.0f + std::max(0.0f, 1.0f - lx) * 1.8f;
        const float turn = Tilt + (1.0f - std::min(lx, 1.0f)) * (i % 2 ? 0.6f : -0.6f);
        InkText(draw, letters, letter_size, lc, Cr::Paper, one, big, big, turn, 3.0f * k, ImVec2(0, 0), Cr::RedDeep, 0);
    }
    // the thread stitching along under it, over and over while the game loads
    const float p = std::fmod(std::max(l.time - 1.2f, 0.0f) / 2.4f, 1.0f);
    if (l.time > 1.2f) Thread(draw, ImVec2(mid.x - box.x * 0.5f, mid.y + 58.0f * k), ImVec2(mid.x + box.x * 0.5f, mid.y + 58.0f * k),
                              p, k, Cr::Red, l.time * 9.0f);
    FadeVertices(draw, first, draw->VtxBuffer.Size, alpha);
}

void DrawLevelCard(Loading& l, ImDrawList* draw, ImFont* letters, ImVec2 size, float k, float s, float alpha) {
    namespace Cr = Lbp3Ui::Craft;
    constexpr float W = 470.0f, H = 150.0f;
    const ImVec2 corner(size.x - (W + 36.0f) * k, size.y - (H + 36.0f) * k);
    auto at = [&](float x, float y) { return ImVec2(corner.x + x * k, corner.y + y * k); };
    const ImVec2 center = at(W * 0.5f, H * 0.5f);
    const int first = draw->VtxBuffer.Size;
    Cr::Sticker(draw, center, ImVec2(W * k, H * k), 0.0f, 16.0f * k, Cr::Card, Cr::Ink, 4.0f * k, ImVec2(6.0f * k, 8.0f * k),
                IM_COL32(0, 0, 0, 140));
    Cr::Speckle(draw, center, ImVec2((W - 10.0f) * k, (H - 10.0f) * k), 0.0f, 9.0f * k, 2207u);
    Cr::Stitch(draw, center, ImVec2(W * k, H * k), 0.0f, 16.0f * k, 8.0f * k, Cr::Paper, 2.2f * k, 7.0f * k, 5.0f * k);
    // the medallion, turning
    const float r = 44.0f;
    Medallion(draw, at(20.0f + r, H * 0.5f - 6.0f), r * k, l.time * 2.4f, k, std::sin(l.time * 2.2f) * 0.12f);
    // LOADING, each letter hopping in turn
    const char* word = "LOADING";
    const float word_size = 38.0f * k;
    const float left = 20.0f + 2.0f * r + 22.0f;
    float cursor = at(left, 0.0f).x;
    for (int i = 0; word[i]; ++i) {
        const char one[2] = {word[i], 0};
        const float advance = letters->CalcTextSizeA(word_size, FLT_MAX, 0.0f, one).x;
        const float hop = std::max(0.0f, std::sin(l.time * 5.0f - float(i) * 0.6f));
        const ImVec2 lc(cursor + advance * 0.5f, at(0.0f, 42.0f).y - hop * hop * 9.0f * k);
        InkText(draw, letters, word_size, lc, Cr::Paper, one, 1.0f - hop * 0.06f, 1.0f + hop * 0.08f, 0.0f, 3.0f * k,
                ImVec2(3.0f * k, 4.0f * k), Cr::Ink, IM_COL32(0, 0, 0, 140));
        cursor += advance + 1.5f * k;
    }
    // the loading line: a thread sewn back and forth
    const float sweep = std::fmod(l.time / 1.8f, 2.0f);
    const float p = sweep < 1.0f ? sweep : 2.0f - sweep;
    Thread(draw, at(left, 84.0f), at(W - 26.0f, 84.0f), 0.08f + 0.92f * (p * p * (3.0f - 2.0f * p)), k, Cr::Red, l.time * 8.0f);
    // the tip, crossfading every few seconds
    ImFont* body = Lbp3Ui::DisplayBold() ? Lbp3Ui::DisplayBold() : ImGui::GetFont();
    const float into = std::fmod(l.time, TipEvery);
    const float tip_alpha = std::clamp(std::min(into / 0.35f, (TipEvery - into) / 0.35f), 0.0f, 1.0f);
    const int tip = (l.tip + int(l.time / TipEvery)) % TipTotal();
    const float tip_size = 17.0f * k;
    const float wrap = (W - left - 26.0f) * k;
    draw->AddText(body, tip_size, at(left, 100.0f), Alpha(Cr::Ink, tip_alpha), TipText(tip), nullptr, wrap);
    // the swing from the card's top middle, then the pop from its corner
    TransformVertices(draw, first, at(W * 0.5f, 0.0f), 1.0f, 1.0f, l.swing.x);
    TransformVertices(draw, first, at(W, H), s, s, 0.0f);
    FadeVertices(draw, first, draw->VtxBuffer.Size, alpha);
}

// A globe turning: ocean, continents (blobs on a sphere, shrinking toward the edge as they turn away), the night
// side, a highlight and a thin glow. `turn`: radians of spin.
struct Blob { float lon, lat, r; }; // degrees, degrees, radius as a fraction of the globe's
constexpr Blob Land[] = {
    // the Americas
    {-100, 45, 0.20f}, {-110, 58, 0.16f}, {-85, 35, 0.14f}, {-75, 50, 0.12f}, {-95, 20, 0.10f}, {-85, 10, 0.07f},
    {-60, 0, 0.16f}, {-55, -15, 0.15f}, {-65, -30, 0.11f}, {-70, -45, 0.07f}, {-45, 70, 0.12f},
    // Africa and Europe
    {20, 5, 0.20f}, {15, 22, 0.18f}, {30, -15, 0.14f}, {25, -28, 0.10f}, {0, 15, 0.12f}, {10, 48, 0.11f}, {25, 55, 0.11f},
    // Asia
    {70, 50, 0.20f}, {100, 55, 0.20f}, {90, 35, 0.17f}, {115, 30, 0.13f}, {78, 20, 0.10f}, {130, 60, 0.14f},
    {105, 15, 0.08f}, {140, 38, 0.06f},
    // Australia
    {135, -25, 0.13f}, {145, -32, 0.08f},
};

constexpr Blob Craters[] = {
    {-120, 30, 0.16f}, {-80, -20, 0.12f}, {-40, 45, 0.09f}, {-20, -40, 0.15f}, {10, 10, 0.20f}, {40, 50, 0.10f},
    {60, -25, 0.13f}, {95, 20, 0.11f}, {130, -45, 0.09f}, {150, 35, 0.14f}, {-160, -10, 0.12f}, {-60, 70, 0.07f},
    {80, 65, 0.06f}, {-100, -55, 0.08f}, {30, -60, 0.07f}, {-5, 60, 0.05f},
};

// `moon`: grey with craters (a darker floor, a light rim) instead of the Earth's ocean and land.
void Globe(ImDrawList* draw, ImVec2 c, float r, float turn, float alpha, ImU32 background, bool moon) {
    const ImU32 ocean = moon ? IM_COL32(196, 198, 206, 255) : IM_COL32(38, 112, 214, 255);
    const ImU32 ocean_deep = moon ? IM_COL32(150, 152, 164, 255) : IM_COL32(22, 70, 160, 255);
    const ImU32 land = moon ? IM_COL32(150, 152, 162, 255) : IM_COL32(86, 186, 74, 255);
    const ImU32 land_dark = moon ? IM_COL32(222, 224, 232, 255) : IM_COL32(52, 140, 52, 255);
    const int first = draw->VtxBuffer.Size;
    draw->AddCircleFilled(c, r, ocean_deep, 64);
    draw->AddCircleFilled(ImVec2(c.x - r * 0.08f, c.y - r * 0.08f), r * 0.9f, ocean, 64);
    constexpr float Deg = Pi / 180.0f, Tilt = 0.32f; // the axis leans a little
    const Blob* blobs = moon ? Craters : Land;
    const int blob_count = moon ? int(sizeof(Craters) / sizeof(Blob)) : int(sizeof(Land) / sizeof(Blob));
    for (int bi = 0; bi < blob_count; ++bi) {
        const Blob& b = blobs[bi];
        const float lon = b.lon * Deg + turn, lat = b.lat * Deg;
        const float x = std::cos(lat) * std::sin(lon), y = std::sin(lat), z = std::cos(lat) * std::cos(lon);
        if (z <= 0.0f) continue; // the far side
        const float yt = y * std::cos(Tilt) - z * std::sin(Tilt) * 0.0f;
        const float face = std::sqrt(z); // foreshortened toward the edge
        const float br = b.r * (moon ? 1.0f : 1.45f) * r * (0.35f + 0.65f * face); // land masses overlap; craters apart
        const ImVec2 at(c.x + x * r * (1.0f - b.r * 0.5f) + std::sin(Tilt) * yt * r * 0.15f, c.y - yt * r * (1.0f - b.r * 0.5f));
        if (moon) { // a crater: a light rim on the lower right, its darker floor
            draw->AddCircleFilled(ImVec2(at.x + br * 0.12f, at.y + br * 0.12f), br, land_dark, 24);
            draw->AddCircleFilled(at, br * 0.92f, land, 24);
        } else {
            draw->AddCircleFilled(ImVec2(at.x + br * 0.12f, at.y + br * 0.12f), br, land_dark, 24);
            draw->AddCircleFilled(at, br, land, 24);
        }
    }
    // the night side: crescents inside the disc, away from the light (upper left), soft edged by layering
    const ImVec2 away(0.6f, 0.8f), across(-0.8f, 0.6f);
    for (int layer = 0; layer < 3; ++layer) {
        const float bulge = 0.05f + 0.22f * float(layer); // where the terminator lies (0: the middle of the disc)
        ImVec2 pts[64];
        int n = 0;
        for (int i = 0; i <= 30; ++i) { // the rim, on the dark side
            const float ph = -Pi * 0.5f + Pi * float(i) / 30.0f;
            const float u = std::cos(ph), v = std::sin(ph);
            pts[n++] = ImVec2(c.x + (away.x * u + across.x * v) * (r - 0.5f), c.y + (away.y * u + across.y * v) * (r - 0.5f));
        }
        for (int i = 29; i >= 1; --i) { // back along the terminator
            const float ph = -Pi * 0.5f + Pi * float(i) / 30.0f;
            const float u = bulge * std::cos(ph), v = std::sin(ph);
            pts[n++] = ImVec2(c.x + (away.x * u + across.x * v) * r, c.y + (away.y * u + across.y * v) * r);
        }
        draw->AddConcavePolyFilled(pts, n, IM_COL32(4, 12, 44, 70));
    }
    // cut the land and shadow to the globe: anything outside the disc is painted over by a ring of the background
    draw->AddCircle(c, r + 9.0f, background, 64, 18.0f);
    if (moon) {
        draw->AddCircle(c, r * 1.04f, IM_COL32(230, 235, 255, 40), 64, r * 0.08f); // a pale glow
    } else {
        draw->AddCircle(c, r * 1.06f, IM_COL32(110, 190, 255, 50), 64, r * 0.1f); // the glow of the air
        draw->AddCircle(c, r * 1.02f, IM_COL32(150, 215, 255, 70), 64, r * 0.04f);
    }
    draw->AddCircleFilled(ImVec2(c.x - r * 0.38f, c.y - r * 0.42f), r * 0.22f, IM_COL32(255, 255, 255, 40), 32); // shine
    draw->AddCircle(c, r, moon ? IM_COL32(240, 242, 250, 160) : IM_COL32(170, 225, 255, 180), 64, 2.5f); // the rim
    FadeVertices(draw, first, draw->VtxBuffer.Size, alpha);
}

// The game's own pictures for the loading screens (tools/reimagined_assets.py reads them out of the player's game into
// LBPPC_REIMAGINED_ASSETS): the Earth turning (8 x 4 frames), the Moon sticker, the Pod animation (8 x 4 frames,
// white). Loaded once, on the present thread, the first time a loading screen shows; missing ones are drawn instead.
struct LoadingPictures {
    bool tried = false;
    ImTextureData* earth = nullptr;
    ImTextureData* moon = nullptr;
    ImTextureData* pod = nullptr;
    // the "Connecting... / Loading..." badge's pieces: the Pod (a rocket), its jet, a cloud, the starry space, the frame
    ImTextureData* rocket = nullptr;
    ImTextureData* jet = nullptr;
    ImTextureData* cloud = nullptr;
    ImTextureData* space = nullptr;
    ImTextureData* frame = nullptr;
    ImTextureData* window = nullptr;   // the Pod's porthole (white: tinted navy)
    ImTextureData* jet_glow = nullptr; // the jet's soft glow (a distance field, grey: tinted)
} pictures;

ImTextureData* LoadPicture(const char* folder, const char* name) {
    const std::string path = std::string(folder) + "/" + name;
    Lbp3Png::Image image;
    if (!Lbp3Png::LoadRgba(path.c_str(), image) || image.rgba.empty()) return nullptr;
    ImTextureData* tex = IM_NEW(ImTextureData)();
    tex->Create(ImTextureFormat_RGBA32, image.width, image.height);
    std::memcpy(tex->GetPixels(), image.rgba.data(), image.rgba.size());
    ImGui::RegisterUserTexture(tex);
    return tex;
}

void LoadPictures() {
    if (pictures.tried) return;
    pictures.tried = true;
    const char* folder = std::getenv("LBPPC_REIMAGINED_ASSETS");
    if (!folder || !*folder) return;
    pictures.earth = LoadPicture(folder, "loading_earth.png");
    pictures.moon = LoadPicture(folder, "loading_moon.png");
    pictures.pod = LoadPicture(folder, "loading_pod.png");
    pictures.rocket = LoadPicture(folder, "badge_rocket.png");
    pictures.jet = LoadPicture(folder, "badge_jet.png");
    pictures.cloud = LoadPicture(folder, "badge_cloud.png");
    pictures.space = LoadPicture(folder, "badge_space.png");
    pictures.frame = LoadPicture(folder, "badge_frame.png");
    pictures.window = LoadPicture(folder, "badge_window.png");
    pictures.jet_glow = LoadPicture(folder, "badge_jet_glow.png");
    std::printf("Reimagined: loading pictures from the game: Earth %s, Moon %s, Pod %s\n", pictures.earth ? "yes" : "no",
                pictures.moon ? "yes" : "no", pictures.pod ? "yes" : "no");
    std::fflush(stdout);
}

// One frame of an 8 x 4 sheet, `size` across, centred on c.
void SheetCell(ImDrawList* draw, ImTextureData* tex, ImVec2 c, float size, int frame, ImU32 tint) {
    const int col = frame % 8, row = (frame / 8) % 4;
    const ImVec2 uv0(float(col) / 8.0f, float(row) / 4.0f), uv1(float(col + 1) / 8.0f, float(row + 1) / 4.0f);
    // the cells are twice as wide as tall in the sheet's uv, square in pixels (1024 x 512)
    draw->AddImage(tex->GetTexRef(), ImVec2(c.x - size * 0.5f, c.y - size * 0.5f), ImVec2(c.x + size * 0.5f, c.y + size * 0.5f),
                   uv0, uv1, tint);
}

// A sheet played smoothly: `frame` a fractional frame (0..32); the next frame blended in over this one as time passes
// between them, so a 12 frames a second flipbook moves at every present.
void SheetFrame(ImDrawList* draw, ImTextureData* tex, ImVec2 c, float size, float frame, ImU32 tint) {
    frame = std::fmod(std::max(frame, 0.0f), 32.0f);
    const int a = int(frame) % 32, b = (a + 1) % 32;
    const float f = frame - std::floor(frame);
    SheetCell(draw, tex, c, size, a, tint);
    const unsigned alpha = unsigned(f * float((tint >> IM_COL32_A_SHIFT) & 0xFF));
    if (alpha) SheetCell(draw, tex, c, size, b, (tint & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT));
}

// An image turned by `angle` about its centre c, `half` its half size.
void TurnedImage(ImDrawList* draw, ImTextureData* tex, ImVec2 c, float half, float angle, ImU32 tint) {
    const float co = std::cos(angle), sn = std::sin(angle);
    auto corner = [&](float x, float y) { return ImVec2(c.x + (x * co - y * sn) * half, c.y + (x * sn + y * co) * half); };
    draw->AddImageQuad(tex->GetTexRef(), corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1), ImVec2(0, 0),
                       ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), tint);
}

// The game's "Connecting... / Loading..." badge, rebuilt from its own pieces and animated: starry space drifting in a
// round window, the green scalloped frame turning slowly, the Pod (a rocket) bobbing with its jet flickering, clouds
// passing in front. `R`: the frame's outer radius.

bool PodBadge(ImDrawList* draw, ImVec2 c, float R, float t, ImFont* font = nullptr, const char* orbit = nullptr) {
    if (!pictures.rocket || !pictures.space || !pictures.frame) return false;
    const float d = R * 2.0f * 0.80f; // the space window's diameter, inside the frame
    const float pan = 0.10f + 0.08f * std::sin(t * 0.4f);
    draw->AddImageRounded(pictures.space->GetTexRef(), ImVec2(c.x - d * 0.5f, c.y - d * 0.5f),
                          ImVec2(c.x + d * 0.5f, c.y + d * 0.5f), ImVec2(pan, 0.08f), ImVec2(pan + 0.8f, 0.88f),
                          IM_COL32(255, 255, 255, 255), d * 0.5f);
    // the planet in the window's lower left (the game's badge has it): a big blue disc cut to the window
    {
        const ImVec2 pc(c.x - 0.40f * d, c.y + 0.44f * d);
        const float pr = 0.40f * d, wr = d * 0.5f - 1.0f;
        ImVec2 pts[96];
        for (int i = 0; i < 96; ++i) {
            const float a = 2.0f * Pi * float(i) / 96.0f;
            ImVec2 q(pc.x + std::cos(a) * pr, pc.y + std::sin(a) * pr);
            const float dx = q.x - c.x, dy = q.y - c.y, dl = std::sqrt(dx * dx + dy * dy);
            if (dl > wr) q = ImVec2(c.x + dx / dl * wr, c.y + dy / dl * wr); // kept inside the round window
            pts[i] = q;
        }
        draw->AddConcavePolyFilled(pts, 96, IM_COL32(38, 74, 168, 255));
    }
    // the Pod, bobbing along the way it flies (up and to the right)
    const float bob = std::sin(t * 3.0f) * 0.025f * d;
    const ImVec2 pod(c.x + 0.04f * d + bob * 0.7f, c.y - 0.04f * d - bob * 0.7f);
    const float tilt = std::sin(t * 2.2f) * 0.05f;
    const float rs = 0.62f * d; // the rocket picture's size
    // its tail (the picture's lower left of the body), where the gas comes out
    const ImVec2 tail(pod.x - 0.17f * rs, pod.y + 0.17f * rs);
    // the Pod's gas, as on the game's badge: one cone pouring from the tail down to the window's edge over the planet,
    // green with a yellow core, flickering a little. Each of the game's jet pictures is placed by its own narrow tip
    // (measured: the soft cone's at 0.69, 0.31 of the picture, 0.65 of it long; the yellow one's at 0.89, 0.11, 0.58)
    {
        // as the game's badge plays it: the gas shoots out of the tail, stretches out long and fades, and the next puff
        // follows (two puffs half a beat apart, each eased out). Dark gas shaded in the player's colour, lighter at its
        // core.
        const ImVec4 pc = ImGui::ColorConvertU32ToFloat4(ring_colour);
        auto mix = [&](float dark, float light, int alpha) {
            auto ch = [&](float v) { return int(std::clamp(v * (1.0f - dark) + light, 0.0f, 1.0f) * 255.0f); };
            return IM_COL32(ch(pc.x), ch(pc.y), ch(pc.z), std::clamp(alpha, 0, 255));
        };
        auto cone = [&](ImTextureData* tex, float tip_u, float tip_v, float length_frac, float length, ImU32 tint) {
            if (!tex || length <= 0.001f) return;
            const float sz = length / length_frac;
            const ImVec2 corner(tail.x - tip_u * sz, tail.y - tip_v * sz);
            draw->AddImage(tex->GetTexRef(), corner, ImVec2(corner.x + sz, corner.y + sz), ImVec2(0, 0), ImVec2(1, 1), tint);
        };
        constexpr float Beat = 0.9f; // seconds a puff takes
        for (int puff = 0; puff < 2; ++puff) {
            const float p = std::fmod(t / Beat + 0.5f * float(puff), 1.0f);
            const float grow = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);       // shoots out, slows
            const float fade = std::sin(Pi * std::min(1.0f, p * 1.25f));        // in fast, out as it stretches
            const float len = 0.48f * d * (0.25f + 0.75f * grow);
            cone(pictures.jet_glow, 0.69f, 0.31f, 0.65f, len, mix(0.45f, 0.0f, int(235.0f * fade)));        // the dark body
            cone(pictures.jet_glow, 0.69f, 0.31f, 0.65f, len * 0.8f, mix(0.1f, 0.15f, int(170.0f * fade))); // the colour
            cone(pictures.jet, 0.89f, 0.11f, 0.58f, len * 0.7f, mix(0.0f, 0.55f, int(230.0f * fade)));      // a light core
        }
    }
    // the little stars flying past the window, down and to the left (the Pod flies up and to the right)
    {
        const float wr = d * 0.5f;
        for (int i = 0; i < 7; ++i) {
            const float speed = 0.22f + 0.05f * float(i % 3);
            const float p = std::fmod(t * speed + float(i) * 0.37f, 1.0f);
            const float across = (float((i * 53) % 100) / 100.0f - 0.5f) * 1.6f; // where it crosses, sideways
            // along (-1, 1) / sqrt 2 from the upper right to the lower left, `across` along (1, 1) / sqrt 2
            const float along = (p - 0.5f) * 2.4f;
            const ImVec2 q(c.x + (-along + across) * 0.7071f * wr, c.y + (along + across) * 0.7071f * wr);
            const float dx = q.x - c.x, dy = q.y - c.y, dist = std::sqrt(dx * dx + dy * dy) / wr;
            if (dist > 0.92f) continue;
            const float alpha = std::clamp((0.92f - dist) / 0.15f, 0.0f, 1.0f);
            const float sr = wr * (0.055f + 0.02f * float(i % 2));
            ImVec2 pts[10];
            const float spin = t * (0.8f + 0.2f * float(i)) + float(i);
            for (int j = 0; j < 10; ++j) {
                const float a = spin + Pi * 0.2f * float(j), rr = j % 2 ? sr * 0.45f : sr;
                pts[j] = ImVec2(q.x + std::cos(a) * rr, q.y + std::sin(a) * rr);
            }
            draw->AddConcavePolyFilled(pts, 10, IM_COL32(214, 196, 164, int(230 * alpha)));
        }
    }
    TurnedImage(draw, pictures.rocket, pod, rs * 0.5f, tilt, IM_COL32(255, 255, 255, 255));
    // its porthole: the game's own piece, navy, where the game puts it (measured from its badge: on the upper body)
    {
        // the porthole picture's circle fills 0.61 of it: the circle as big as on the game's Pod icon (0.36 of the body's width)
        const float wx = 0.078f * rs, wy = -0.086f * rs, wr = 0.135f * rs;
        const float co = std::cos(tilt), sn = std::sin(tilt);
        const ImVec2 w(pod.x + wx * co - wy * sn, pod.y + wx * sn + wy * co);
        if (pictures.window) {
            draw->AddImage(pictures.window->GetTexRef(), ImVec2(w.x - wr, w.y - wr), ImVec2(w.x + wr, w.y + wr), ImVec2(0, 0),
                           ImVec2(1, 1), IM_COL32(24, 36, 92, 255));
        } else {
            draw->AddCircleFilled(w, wr * 0.75f, IM_COL32(24, 36, 92, 255), 24);
        }
    }
    // the ring sits at about 0.64 of the picture's half size: made to hug the space window
    TurnedImage(draw, pictures.frame, c, d * 0.5f / 0.64f * 1.14f, t * 0.25f, ring_colour);
    // as on the game's badge: its word ("Loading...") running round the ring, twice, letter by letter on the circle
    if (font && orbit && orbit[0]) {
        const float size = R * 0.30f, radius = R * 1.12f + size * 0.35f;
        const float turn = t * 0.9f;
        float width = 0.0f;
        for (const char* ch = orbit; *ch; ++ch) width += font->CalcTextSizeA(size, FLT_MAX, 0.0f, ch, ch + 1).x;
        for (int copy = 0; copy < 2; ++copy) {
            float a = turn + Pi * float(copy) - width / radius * 0.5f;
            for (const char* ch = orbit; *ch; ++ch) {
                const ImVec2 ext = font->CalcTextSizeA(size, FLT_MAX, 0.0f, ch, ch + 1);
                const float mid = a + ext.x * 0.5f / radius;
                const ImVec2 at(c.x + std::cos(mid) * radius, c.y + std::sin(mid) * radius);
                const int first = draw->VtxBuffer.Size;
                draw->AddText(font, size, ImVec2(at.x - ext.x * 0.5f + 2.0f, at.y - ext.y * 0.5f + 2.0f), IM_COL32(0, 0, 0, 110), ch, ch + 1);
                draw->AddText(font, size, ImVec2(at.x - ext.x * 0.5f, at.y - ext.y * 0.5f), IM_COL32(255, 255, 255, 245), ch, ch + 1);
                TransformVertices(draw, first, at, 1.0f, 1.0f, mid + Pi * 0.5f); // upright along the circle
                a += ext.x / radius;
            }
        }
    }
    return true;
}

// The Pod, coming home: a round cardboard capsule, a stitched band round its middle, a porthole with a shine, a little
// antenna; rocking gently. Drawn, not the game's model.
void PodPicture(ImDrawList* draw, ImVec2 c, float r, float t, float k) {
    namespace Cr = Lbp3Ui::Craft;
    const int first = draw->VtxBuffer.Size;
    draw->AddCircle(c, r * 1.05f, IM_COL32(255, 200, 120, 40), 64, r * 0.1f); // a warm glow
    // antenna
    draw->AddLine(ImVec2(c.x, c.y - r * 0.95f), ImVec2(c.x + r * 0.18f, c.y - r * 1.35f), Cr::Ink, 5.0f * k);
    draw->AddCircleFilled(ImVec2(c.x + r * 0.18f, c.y - r * 1.38f), r * 0.09f, Cr::Red, 16);
    draw->AddCircle(ImVec2(c.x + r * 0.18f, c.y - r * 1.38f), r * 0.09f, Cr::Ink, 16, 3.0f * k);
    // the shell
    draw->AddCircleFilled(ImVec2(c.x + 6.0f * k, c.y + 8.0f * k), r, IM_COL32(0, 0, 0, 90), 64);
    draw->AddCircleFilled(c, r + 4.0f * k, Cr::Ink, 64);
    draw->AddCircleFilled(c, r, Cr::CardDark, 64);
    draw->AddCircleFilled(ImVec2(c.x - r * 0.06f, c.y - r * 0.08f), r * 0.9f, Cr::Card, 64);
    // the band round its middle, stitched
    const float band = r * 0.16f;
    draw->AddRectFilled(ImVec2(c.x - r * 0.99f, c.y + r * 0.12f - band), ImVec2(c.x + r * 0.99f, c.y + r * 0.12f + band),
                        Cr::Orange, band);
    Cr::DashedLine(draw, ImVec2(c.x - r * 0.9f, c.y + r * 0.12f), ImVec2(c.x + r * 0.9f, c.y + r * 0.12f), Cr::Paper,
                   2.5f * k, 9.0f * k, 6.0f * k);
    // the porthole
    const ImVec2 w(c.x, c.y - r * 0.32f);
    draw->AddCircleFilled(w, r * 0.34f, Cr::Ink, 48);
    draw->AddCircleFilled(w, r * 0.29f, IM_COL32(60, 150, 230, 255), 48);
    draw->AddCircleFilled(ImVec2(w.x - r * 0.09f, w.y - r * 0.09f), r * 0.09f, IM_COL32(255, 255, 255, 170), 24);
    for (int i = 0; i < 8; ++i) { // rivets
        const float a = float(i) * Pi * 0.25f;
        draw->AddCircleFilled(ImVec2(w.x + std::cos(a) * r * 0.315f, w.y + std::sin(a) * r * 0.315f), 2.5f * k, Cr::Grey, 8);
    }
    TransformVertices(draw, first, ImVec2(c.x, c.y + r), 1.0f, 1.0f, std::sin(t * 1.6f) * 0.08f);
}

// A level loading: the whole screen, over the game's white loading screen while its loader runs. A night sky with
// twinkling stars, the Earth turning on the left, "Loading" with its dots, and a tip under it.
void DrawLevelScreen(Loading& l, ImDrawList* draw, ImFont* letters, ImVec2 size, float k, float s, float alpha) {
    const int first = draw->VtxBuffer.Size;
    const ImU32 top = IM_COL32(8, 22, 62, 255), bottom = IM_COL32(20, 54, 120, 255);
    draw->AddRectFilledMultiColor(ImVec2(0, 0), size, top, top, bottom, bottom);
    // then painted in the player's colour (the one the game gives their controller's light bar): a splash spreads from
    // behind the picture with a wobbly wet edge until it covers the screen; a deep shade, so the words stay readable
    {
        // the colour the game last gave the player (kept in reimagined_colour.txt: the first screens of the next run,
        // before the game has set it, are painted too)
        static int paint_r = -2, paint_g = 0, paint_b = 0;
        if (paint_r == -2) {
            paint_r = -1;
            if (FILE* f = std::fopen("reimagined_colour.txt", "rb")) {
                int r = 0, g = 0, b = 0;
                if (std::fscanf(f, "%d %d %d", &r, &g, &b) == 3) { paint_r = r & 255; paint_g = g & 255; paint_b = b & 255; }
                std::fclose(f);
            }
        }
        Lbp3PadPlayer player{};
        if (Lbp3Runtime::PadPlayer(0, &player) > 0 && player.light_set &&
            (player.light[0] != paint_r || player.light[1] != paint_g || player.light[2] != paint_b)) {
            paint_r = player.light[0];
            paint_g = player.light[1];
            paint_b = player.light[2];
            if (FILE* f = std::fopen("reimagined_colour.txt", "wb")) {
                std::fprintf(f, "%d %d %d\n", paint_r, paint_g, paint_b);
                std::fclose(f);
            }
        }
        // brush strokes: six broad bands swept across in turn (alternating directions, slightly tilted), each a little
        // different shade, with a rounded brush head, ragged edges, bristle streaks, drips running down and flecks
        // flying off at its end; then one even coat
        if (paint_r >= 0) ring_colour = IM_COL32(paint_r, paint_g, paint_b, 255);
        auto shade = [&](float f, int a) { return IM_COL32(std::min(255, int(paint_r * f)), std::min(255, int(paint_g * f)),
                                                           std::min(255, int(paint_b * f)), a); };
        constexpr int Strokes = 6;
        constexpr float Start = 0.35f, Each = 0.42f, Gap = 0.13f;
        // once painted, the colour stays for the rest of the session (the game's rule: its screens are the player's
        // colour): later loading screens open already in it; the brushing plays again only for a new colour
        static int painted_colour = -1;
        const int colour_key = (paint_r << 16) | (paint_g << 8) | paint_b;
        const bool already = paint_r >= 0 && painted_colour == colour_key && l.time < 0.05f + Start;
        static bool skip_brush = false;
        if (l.time < 0.02f) skip_brush = paint_r >= 0 && painted_colour == colour_key;
        float coat = std::clamp((l.time - (Start + Gap * (Strokes - 1) + Each)) / 0.25f, 0.0f, 1.0f);
        if (skip_brush) coat = 1.0f;
        if (coat >= 1.0f && paint_r >= 0) painted_colour = colour_key;
        (void)already;
        if (paint_r >= 0 && (l.time > Start || skip_brush)) {
            const float band = size.y / float(Strokes);
            const float thick = band * 1.45f; // overlapping, so no gaps remain
            const float shades[Strokes] = {0.86f, 0.78f, 0.90f, 0.80f, 0.88f, 0.79f}; // the player's own colour, brushed
            for (int i = 0; i < Strokes && !skip_brush; ++i) {
                const float u = std::clamp((l.time - Start - Gap * float(i)) / Each, 0.0f, 1.0f);
                if (u <= 0.0f) continue;
                const float e = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u); // the brush slows as it ends
                const bool rightward = (i % 2) == 0;
                const float tilt = (rightward ? -0.06f : 0.05f);
                const float y0 = band * (float(i) + 0.5f);
                const float x_from = rightward ? -60.0f * k : size.x + 60.0f * k;
                const float x_to = rightward ? size.x + 60.0f * k : -60.0f * k;
                const float head = x_from + (x_to - x_from) * e;
                const float dir = rightward ? 1.0f : -1.0f;
                auto centre_y = [&](float x) { return y0 + (x - size.x * 0.5f) * tilt; };
                auto ragged = [&](float x, float seed) {
                    return 0.06f * std::sin(x * 0.021f + seed) + 0.04f * std::sin(x * 0.067f + seed * 2.3f) +
                           0.025f * std::sin(x * 0.19f + seed * 5.1f);
                };
                // the band: its top edge forward, a rounded head, its bottom edge back
                ImVec2 pts[160];
                int n = 0;
                constexpr int Steps = 60;
                for (int j = 0; j <= Steps; ++j) {
                    const float x = x_from + (head - x_from) * float(j) / Steps;
                    pts[n++] = ImVec2(x, centre_y(x) - thick * (0.5f + ragged(x, float(i) * 1.7f)));
                }
                for (int j = 1; j < 16; ++j) { // the brush head: a half round
                    const float a = -Pi * 0.5f + Pi * float(j) / 16.0f;
                    pts[n++] = ImVec2(head + dir * std::cos(a) * thick * 0.35f, centre_y(head) + std::sin(a) * thick * 0.5f);
                }
                for (int j = Steps; j >= 0; --j) {
                    const float x = x_from + (head - x_from) * float(j) / Steps;
                    pts[n++] = ImVec2(x, centre_y(x) + thick * (0.5f + ragged(x, float(i) * 2.9f + 4.0f)));
                }
                draw->AddConcavePolyFilled(pts, n, shade(shades[i], 255));
                // bristle streaks along it
                for (int b = 0; b < 7; ++b) {
                    const float off = (float(b) / 6.0f - 0.5f) * thick * 0.8f;
                    const float lighter = (b % 2) ? 1.18f : 0.86f;
                    const float stop = head - dir * thick * (0.1f + 0.15f * std::fmod(float(b) * 0.37f, 1.0f));
                    if ((stop - x_from) * dir <= 0.0f) continue;
                    draw->AddLine(ImVec2(x_from, centre_y(x_from) + off), ImVec2(stop, centre_y(stop) + off),
                                  shade(shades[i] * lighter, 90), 2.0f * k);
                }
                // drips from its bottom edge, growing after the brush has passed
                for (int dpos = 0; dpos < 5; ++dpos) {
                    const float f = std::fmod(float(dpos) * 0.61f + float(i) * 0.23f, 1.0f);
                    const float x = x_from + (x_to - x_from) * (0.1f + 0.8f * f);
                    if ((head - x) * dir < 0.0f) continue; // not painted there yet
                    const float since = (head - x) * dir / std::max(1.0f, std::abs(x_to - x_from)) * Each + (l.time - Start -
                                        Gap * float(i) - Each * u) ;
                    const float len = std::min(thick * 0.9f, std::max(0.0f, since) * thick * 1.2f);
                    const float top = centre_y(x) + thick * 0.45f;
                    const float wdt = (5.0f + 4.0f * f) * k;
                    draw->AddRectFilled(ImVec2(x - wdt * 0.5f, top), ImVec2(x + wdt * 0.5f, top + len), shade(shades[i], 255), wdt * 0.5f);
                    draw->AddCircleFilled(ImVec2(x, top + len), wdt * 0.75f, shade(shades[i], 255), 12);
                }
                // flecks flying off where the stroke ends
                if (u > 0.85f) {
                    const float burst = (u - 0.85f) / 0.15f;
                    for (int fl = 0; fl < 6; ++fl) {
                        const float ang = (float(fl) / 5.0f - 0.5f) * 1.6f;
                        const float dist = burst * thick * (0.4f + 0.3f * std::fmod(float(fl) * 0.73f, 1.0f));
                        const ImVec2 at(head + dir * std::cos(ang) * dist, centre_y(head) + std::sin(ang) * dist);
                        draw->AddCircleFilled(at, (3.0f + 3.0f * std::fmod(float(fl) * 0.41f, 1.0f)) * k, shade(shades[i], 255), 10);
                    }
                }
            }
            if (coat > 0.0f) { // the even coat, in the player's colour: lighter in the middle, darker at the edges (as the game's)
                const int a = int(255 * coat);
                draw->AddRectFilled(ImVec2(0, 0), size, shade(0.55f, a));
                const ImVec2 mid(size.x * 0.5f, size.y * 0.5f);
                const float big = std::sqrt(size.x * size.x + size.y * size.y) * 0.5f;
                for (int g = 0; g < 10; ++g) { // a soft radial glow: rings of the brighter colour
                    const float f = 1.0f - float(g) / 10.0f;
                    draw->AddCircleFilled(mid, big * f, shade(0.85f, int(a * 0.12f)), 64);
                }
            }
        }
    }
    // stars: fixed places, each twinkling at its own pace
    for (int i = 0; i < 90; ++i) {
        const float x = std::fmod(float(i) * 0.6180339f, 1.0f), y = std::fmod(float(i) * 0.4142136f + 0.13f, 1.0f);
        const float tw = 0.45f + 0.55f * std::sin(l.time * (1.2f + std::fmod(float(i) * 0.31f, 1.5f)) + float(i));
        const float sz = (0.8f + 1.6f * std::fmod(float(i) * 0.731f, 1.0f)) * k;
        draw->AddCircleFilled(ImVec2(x * size.x, y * size.y * 0.92f), sz, IM_COL32(255, 255, 255, int(60 + 150 * tw * tw)), 8);
    }
    // the Earth on the left, turning, bobbing a little; drawn on its own background colour (Globe trims its edge)
    const float r = 120.0f * k;
    const ImVec2 globe(size.x * 0.16f + r * 0.2f, size.y * 0.52f + std::sin(l.time * 1.4f) * 5.0f * k);
    const int globe_first = draw->VtxBuffer.Size;
    const float gy = globe.y / std::max(size.y, 1.0f); // the sky's colour behind the globe (its edge is trimmed with it)
    const ImU32 behind = IM_COL32(int(8 + 12 * gy), int(22 + 32 * gy), int(62 + 58 * gy), 255);
    LoadPictures();
    if (l.dest < 0) { // where to is not known yet (the first moments out of the Pod): only the words
    } else if ((l.dest >= 2) && PodBadge(draw, globe, r * 1.45f, l.time, letters,
                                             l.dest == 3 ? "Connecting..." : l.dest == 4 ? "Importing..." : "Loading...")) { // the Connecting badge
    } else if (l.dest == 2 && pictures.pod) { // the game's Pod animation, white, gently bobbing
        SheetFrame(draw, pictures.pod, ImVec2(globe.x, globe.y - std::sin(l.time * 2.0f) * 4.0f * k), r * 2.3f,
                   l.time * 12.0f, IM_COL32(255, 255, 255, 255));
    } else if (l.dest == 2) {
        PodPicture(draw, globe, r * 0.85f, l.time, k);
    } else if (l.dest == 1 && pictures.moon) { // the game's Moon sticker, turning slowly
        const float a = l.time * 0.5f, h = r * 1.15f;
        const float c = std::cos(a), sn = std::sin(a);
        auto corner = [&](float x, float y) { return ImVec2(globe.x + (x * c - y * sn) * h, globe.y + (x * sn + y * c) * h); };
        draw->AddCircleFilled(globe, r * 1.12f, IM_COL32(230, 235, 255, 30), 64); // a pale glow behind it
        draw->AddImageQuad(pictures.moon->GetTexRef(), corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1));
    } else if (l.dest == 0 && pictures.earth) { // the game's Earth, turning (32 frames)
        draw->AddCircleFilled(globe, r * 0.95f, IM_COL32(110, 190, 255, 40), 64);
        SheetFrame(draw, pictures.earth, globe, r * 2.4f, l.time * 14.0f, IM_COL32(255, 255, 255, 255));
    } else {
        Globe(draw, globe, r, l.time * (l.dest == 1 ? 0.6f : 0.9f), 1.0f, behind, l.dest == 1);
    }
    TransformVertices(draw, globe_first, globe, s, s, 0.0f);
    // "Loading" and its three dots, beside the Earth
    namespace Cr = Lbp3Ui::Craft;
    const float word_size = 72.0f * k;
    // the word says what is happening, and each letter hops in turn (a wave running along it)
    const char* word = l.dest == 3 ? "Connecting" : l.dest == 4 ? "Importing" : "Loading";
    const ImVec2 word_ext = letters->CalcTextSizeA(word_size, FLT_MAX, 0.0f, word);
    const ImVec2 word_at(globe.x + r * 1.5f + word_ext.x * 0.5f, globe.y - 18.0f * k);
    {
        float x = word_at.x - word_ext.x * 0.5f;
        int i = 0;
        for (const char* ch = word; *ch; ++ch, ++i) {
            const ImVec2 ext = letters->CalcTextSizeA(word_size, FLT_MAX, 0.0f, ch, ch + 1);
            const float wave = std::sin(l.time * 5.0f - float(i) * 0.55f);
            const float hop = std::max(0.0f, wave);
            const ImVec2 at(x + ext.x * 0.5f, word_at.y - hop * hop * 12.0f * k);
            char one[2] = {*ch, 0};
            InkText(draw, letters, word_size, at, Cr::Paper, one, 1.0f - 0.04f * hop, 1.0f + 0.06f * hop, wave * 0.05f, 0.0f,
                    ImVec2(3.0f * k, 4.0f * k + hop * 6.0f * k), Cr::Paper, IM_COL32(0, 0, 0, 120));
            x += ext.x;
        }
    }
    // where to, over the word
    const char* where = l.dest == 1 ? "Your Moon" : l.dest == 2 ? "Back to the Pod" : l.dest == 3 ? "Connecting"
                        : l.dest == 4 ? (Lbp3Runtime::ImportKind() == 1   ? "Importing your LittleBigPlanet items"
                                       : Lbp3Runtime::ImportKind() == 2 ? "Importing your LittleBigPlanet 2 items"
                                       : Lbp3Runtime::ImportKind() == 3 ? "Importing your LittleBigPlanet and LittleBigPlanet 2 items"
                                                                        : "Importing your items")
                                      : "";
    if (where[0]) {
        draw->AddText(letters, 30.0f * k, ImVec2(word_at.x - word_ext.x * 0.5f, word_at.y - word_ext.y * 0.5f - 40.0f * k),
                      IM_COL32(255, 210, 120, 255), where);
    }
    for (int i = 0; i < 3; ++i) {
        const float d = std::max(0.0f, std::sin(l.time * 4.0f - float(i) * 0.7f));
        draw->AddCircleFilled(ImVec2(word_at.x + word_ext.x * 0.5f + (16.0f + 22.0f * float(i)) * k,
                                     word_at.y + word_ext.y * 0.28f - d * 10.0f * k),
                              6.0f * k, IM_COL32(255, 255, 255, int(120 + 135 * d)), 12);
    }
    // the tip under it, crossfading every few seconds
    ImFont* body = Lbp3Ui::DisplayBold() ? Lbp3Ui::DisplayBold() : ImGui::GetFont();
    const float into = std::fmod(l.time, TipEvery);
    const float tip_alpha = std::clamp(std::min(into / 0.35f, (TipEvery - into) / 0.35f), 0.0f, 1.0f);
    const int tip = (l.tip + int(l.time / TipEvery)) % TipTotal();
    {
        // under "Loading": white on a soft shadow, readable on any paint colour
        const ImVec2 tip_at(word_at.x - word_ext.x * 0.5f, word_at.y + word_ext.y * 0.5f + 18.0f * k);
        const float wrap = size.x - tip_at.x - 80.0f * k;
        draw->AddText(body, 28.0f * k, ImVec2(tip_at.x + 2.0f * k, tip_at.y + 3.0f * k), IM_COL32(0, 0, 0, int(140 * tip_alpha)),
                      TipText(tip), nullptr, wrap);
        draw->AddText(body, 28.0f * k, tip_at, IM_COL32(255, 255, 255, int(245 * tip_alpha)), TipText(tip), nullptr, wrap);
    }
    {
        // the game's stitched line along the bottom of its loading screens: dashes in a light tint of the player's colour
        const ImVec4 rc = ImGui::ColorConvertU32ToFloat4(ring_colour);
        const ImU32 stitch = IM_COL32(int(std::min(1.0f, rc.x * 0.55f + 0.45f) * 255), int(std::min(1.0f, rc.y * 0.55f + 0.45f) * 255),
                                      int(std::min(1.0f, rc.z * 0.55f + 0.45f) * 255), 230);
        const float ly = size.y - (l.dest == 4 ? 168.0f : 112.0f) * k;
        Lbp3Ui::Craft::DashedLine(draw, ImVec2(size.x * 0.25f + 2.0f * k, ly + 2.0f * k), ImVec2(size.x * 0.75f + 2.0f * k, ly + 2.0f * k),
                                  IM_COL32(0, 0, 0, 90), 4.0f * k, 18.0f * k, 12.0f * k);
        Lbp3Ui::Craft::DashedLine(draw, ImVec2(size.x * 0.25f, ly), ImVec2(size.x * 0.75f, ly), stitch, 4.0f * k, 18.0f * k, 12.0f * k);
    }
    // importing: its own screen (and its Cancel prompt) is covered
    if (l.dest == 4) {
        // the import's progress bar: a stitched track, filled in the player's paint
        const float bw = std::min(size.x * 0.46f, 820.0f * k), bh = 18.0f * k;
        const ImVec2 b0(size.x * 0.5f - bw * 0.5f, size.y - 128.0f * k), b1(b0.x + bw, b0.y + bh);
        const float p = std::clamp(l.import_p, 0.0f, 1.0f);
        draw->AddRectFilled(ImVec2(b0.x + 3.0f * k, b0.y + 4.0f * k), ImVec2(b1.x + 3.0f * k, b1.y + 4.0f * k),
                            IM_COL32(0, 0, 0, 90), bh * 0.5f);
        draw->AddRectFilled(b0, b1, IM_COL32(20, 24, 48, 200), bh * 0.5f);
        if (p > 0.005f) {
            const ImVec2 f1(b0.x + std::max(bw * p, bh), b1.y);
            draw->AddRectFilled(b0, f1, IM_COL32(255, 255, 255, 235), bh * 0.5f);
            draw->AddRectFilledMultiColor(ImVec2(b0.x + bh * 0.3f, b0.y + 3.0f * k), ImVec2(f1.x - bh * 0.3f, b0.y + bh * 0.45f),
                                          IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 90),
                                          IM_COL32(255, 255, 255, 90));
            // a sheen running along the filled part
            const float run = std::fmod(l.time * 0.6f, 1.0f);
            const float sx = b0.x + (f1.x - b0.x) * run;
            draw->AddCircleFilled(ImVec2(sx, b0.y + bh * 0.5f), bh * 0.35f, IM_COL32(255, 255, 255, 120), 16);
        }
        Lbp3Ui::Craft::DashedLine(draw, ImVec2(b0.x + bh * 0.5f, b0.y - 6.0f * k), ImVec2(b1.x - bh * 0.5f, b0.y - 6.0f * k),
                                  IM_COL32(255, 255, 255, 110), 2.0f * k, 7.0f * k, 6.0f * k);
        Lbp3Ui::Craft::DashedLine(draw, ImVec2(b0.x + bh * 0.5f, b1.y + 6.0f * k), ImVec2(b1.x - bh * 0.5f, b1.y + 6.0f * k),
                                  IM_COL32(255, 255, 255, 110), 2.0f * k, 7.0f * k, 6.0f * k);
        char percent[16];
        std::snprintf(percent, sizeof(percent), "%d%%", int(p * 100.0f + 0.5f));
        const ImVec2 pe = body->CalcTextSizeA(24.0f * k, FLT_MAX, 0.0f, percent);
        draw->AddText(body, 24.0f * k, ImVec2(b1.x + 14.0f * k, b0.y + bh * 0.5f - pe.y * 0.5f), IM_COL32(255, 255, 255, 235),
                      percent);
        const char* cancel = "Circle: cancel the import";
        const float cs = 22.0f * k;
        const ImVec2 ext = body->CalcTextSizeA(cs, FLT_MAX, 0.0f, cancel);
        draw->AddText(body, cs, ImVec2(size.x * 0.5f - ext.x * 0.5f, size.y - 70.0f * k), IM_COL32(230, 240, 255, 230), cancel);
    }
    // starting up: the game's important notice (its own screen is covered): the saving symbol
    if (l.dest == 3) {
        const char* notice = "Important: this symbol shows that your progress is being saved. Don't switch off while it is displayed.";
        const float ns = 22.0f * k;
        const ImVec2 ext = body->CalcTextSizeA(ns, FLT_MAX, 0.0f, notice);
        const ImVec2 at(size.x * 0.5f - ext.x * 0.5f + 20.0f * k, size.y - 70.0f * k);
        draw->AddText(body, ns, at, IM_COL32(230, 240, 255, 230), notice);
        // the saving symbol: two turning arrows, as the game shows it
        const ImVec2 sc(at.x - 34.0f * k, at.y + ext.y * 0.5f);
        const float rr = 13.0f * k, a0 = l.time * 3.0f;
        for (int i = 0; i < 2; ++i) {
            const float a = a0 + float(i) * Pi;
            draw->PathArcTo(sc, rr, a, a + Pi * 0.7f, 12);
            draw->PathStroke(IM_COL32(255, 255, 255, 230), 0, 3.0f * k);
            const ImVec2 tip(sc.x + std::cos(a + Pi * 0.7f) * rr, sc.y + std::sin(a + Pi * 0.7f) * rr);
            draw->AddCircleFilled(tip, 3.5f * k, IM_COL32(255, 255, 255, 230), 8);
        }
    }
    FadeVertices(draw, first, draw->VtxBuffer.Size, alpha);
}

} // namespace

bool LoadingVisible() {
    if (!Get().loading) return false;
    Loading& l = loading_screen;
    std::scoped_lock lock{l.mutex};
    if (l.Visible()) return true;
    // keep the overlay drawing while loading is under way, to time the delay (DrawLoading)
    char details[128] = "", state[128] = "";
    static auto next = std::chrono::steady_clock::time_point{};
    static bool last = false;
    const auto now = std::chrono::steady_clock::now();
    if (now >= next) {
        next = now + std::chrono::milliseconds(250);
        const bool paused = Lbp3Runtime::Place(details, sizeof(details), state, sizeof(state)) && std::strstr(state, "Paused");
        last = (!paused && Lbp3Runtime::LoadingAlpha() > 0.05f) || Lbp3Runtime::LoadingScreen() == 2 || Lbp3Runtime::Importing();
        // (the badge alone never opens the screen; DrawLoading keeps an open one up with it)
    }
    return last;
}

void DrawLoading(float dt, float k) {
    if (!Get().loading) return;
    Loading& l = loading_screen;
    std::scoped_lock lock{l.mutex};
    dt = std::min(dt, 0.1f);
    PollLoadingPlace(l, dt);
    {
        // the import screen hold (see Loading::import_hold)
        const bool thread = Lbp3Runtime::Importing();
        if (thread && !l.import_hold) {
            l.import_hold = true;
            l.seen_screen = false;
            l.import_t = 0.0f;
            l.hold_t = 0.0f;
            l.import_p = 0.0f;
            l.game_bar = -1.0f;
            l.sig_off = 0.0f;
            FramePeek::Want(true);
        }
        if (l.import_hold) {
            if (thread) {
                l.import_t += dt;
                l.hold_t = 0.0f;
                l.import_p0 = l.import_p;
            } else {
                l.hold_t += dt;
            }
            FramePeek::Sample peek;
            l.peek_age += dt;
            if (FramePeek::Latest(peek) && peek.seq != l.peek_seq) {
                l.peek_seq = peek.seq;
                l.peek_age = 0.0f;
                bool on = peek.bar >= 0.0f;
                if (on) {
                    if (!l.seen_screen) {
                        std::printf("Reimagined: the game's import screen is up (its bar at %.0f%%)\n", peek.bar * 100.0f);
                        std::fflush(stdout);
                    }
                    l.seen_screen = true;
                    l.game_bar = peek.bar;
                    std::memcpy(l.reference, peek.cells, sizeof(l.reference));
                } else if (l.seen_screen) {
                    // no bar this look (between its rounds, or hidden a moment): the same screen if it looks the same
                    float diff = 0.0f;
                    for (int y = 0; y < FramePeek::Rows; ++y)
                        for (int x = 0; x < FramePeek::Columns; ++x)
                            for (int c = 0; c < 3; ++c) diff += std::fabs(peek.cells[y][x][c] - l.reference[y][x][c]);
                    diff /= float(FramePeek::Rows * FramePeek::Columns * 3);
                    on = diff < 14.0f;
                }
                if (!on && l.sig_off == 0.0f && l.seen_screen) {
                    std::printf("Reimagined: the game's import screen not seen (its bar was at %.0f%%)\n", l.game_bar * 100.0f);
                    std::fflush(stdout);
                }
                l.sig_off = on ? 0.0f : l.sig_off + 0.2f;
            }
            // closes: the game's import screen gone (its thread done), or never seen 5 s after its thread, or 5 minutes
            // (no new look for a second: the frame is not being looked at; nothing holds it then)
            const bool gone = l.seen_screen ? l.sig_off >= 0.4f || l.peek_age > 1.0f : l.hold_t > 5.0f;
            if (!thread && (gone || l.hold_t > 300.0f)) {
                std::printf("Reimagined: the game's import screen ended after %.1f s (%.1f s after its thread)\n",
                            l.import_t + l.hold_t, l.hold_t);
                std::fflush(stdout);
                l.import_hold = false;
                l.release_now = true;
                FramePeek::Want(false);
            }
        }
        if (l.import_hold) {
            l.loading = true;
            l.dest = 4;
        }
        // the bar: the game's own (its rounds each fill it again); full as it closes
        float target = l.game_bar >= 0.0f ? l.game_bar : 0.0f;
        if (!l.import_hold && l.dest == 4) target = 1.0f;
        l.import_p += (target - l.import_p) * std::min(1.0f, dt * 6.0f);
    }
    l.idle = l.loading ? 0.0f : l.idle + dt;
    if (l.loading) l.importing = Lbp3Runtime::Importing() || l.import_hold;
    const float grace = l.release_now ? 0.0f : l.importing ? ImportGrace : LoadingGrace;
    if (l.loading || (l.shown.target > 0.0f && (l.idle < grace || l.time < LoadingMinimum))) {
        if (l.loading) l.waited += dt;
        if (l.waited >= LoadingDelay && l.shown.target == 0.0f) {
            l.startup = !l.ever_in_game;
            l.tip = (l.tip + 1) % TipTotal();
            l.Start();
        }
    } else {
        l.waited = 0.0f;
        if (l.shown.target > 0.0f) {
            l.shown.target = 0.0f;
            l.shown.Kick(2.0f); // a little hop before it pops away
            l.swing.Kick(1.2f);
        }
    }
    if (!l.Visible()) return;
    l.time += dt;
    // REIMAGINED's letters, stamped one by one (start-up)
    for (int i = 0; i < LetterCount; ++i) {
        if (l.time >= 0.55f + float(i) * 0.07f && l.letters[i].target == 0.0f) {
            l.letters[i].target = 1.0f;
            l.letters[i].Kick(10.0f);
        }
    }
    for (float left = dt; left > 0.0f; left -= 1.0f / 240.0f) {
        const float step = std::min(left, 1.0f / 240.0f);
        l.shown.Step(step);
        l.swing.Step(step);
        for (Spring& s : l.letters) s.Step(step);
    }
    const float s = std::clamp(l.shown.x, 0.0f, 1.3f);
    if (s < 0.01f) return;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    ImFont* letters = font_lettering ? font_lettering : Lbp3Ui::DisplayBold();
    if (!letters) letters = ImGui::GetFont();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 size = viewport->Size;
    {
        // the whole screen: in over 0.2 s, out over the spring's fall
        // fully opaque from the first frame of a loading (the game's own screen never shows through); it fades only on
        // the way out
        const float opacity = l.shown.target > 0.0f ? 1.0f : std::clamp(s * 1.6f, 0.0f, 1.0f);
        DrawLevelScreen(l, draw, letters, size, k, std::clamp(s, 0.0f, 1.15f), opacity);
    }
}

// Whether the player is in a level (playing, creating, playtesting, their moon): the sun raycast is for levels only,
// never the Pod, menus, films or loading screens. The place is read 4 times a second (runtime_lbp3_place).
// Photos: 2 while the photo's frame is made (the effects on even in the Popit; see PhotoBegin)
std::atomic<int> photo_force{0};
std::atomic<bool> in_level_place{false}; // in a level, paused or in the Popit or not (the chips stay known meanwhile)

bool InLevel() {
    static std::mutex mutex;
    static std::chrono::steady_clock::time_point next{};
    static bool level = false, held = false; // held: paused or in the Popit (a photo's frame shows the effects anyway)
    std::scoped_lock lock{mutex};
    const auto now = std::chrono::steady_clock::now();
    if (now >= next) {
        next = now + std::chrono::milliseconds(250);
        char details[128] = "", state[128] = "";
        if (Lbp3Runtime::Place(details, sizeof(details), state, sizeof(state)) && details[0]) {
            level = false;
            for (const char* prefix : {"Playing", "Creating", "Playtesting", "On their"}) {
                if (!std::strncmp(details, prefix, std::strlen(prefix))) level = true;
            }
            // the pause menu: no rays while it is open, back as they were when it closes. The Popit too: the game draws
            // it into the scene itself (before the UI), so the rays and the mirror cannot tell it from the level.
            held = std::strstr(state, "Paused") || std::strstr(state, "In the Popit");
        } else {
            level = true; // no place known (not LBP3 1.28): the menu's switch alone decides
            held = false;
        }
    }
    in_level_place = level;
    return level && (!held || photo_force.load() == 2);
}

// The level's tags, once a second while in a level: logged when they change (the RAYCAST / REFLECTION chips are tags
// of a chosen colour inside a Microchip; this shows what the game holds, for mapping the colours).
std::atomic<bool> raycast_chip{false};    // a Microchip named RAYCAST is in the loaded level
std::mutex chip_mutex;
float raycast_at[3] = {0, 0, 0};          // where its object is in the world (the thing it sits on, else the chip)
std::atomic<bool> reflection_chip{false}; // one named REFLECTION
float reflection_box[4] = {0, 0, 0, 0};   // its object's outline box in the world (x0 y0 x1 y1), chip_mutex
float reflection_z = 0.0f;                // and depth
float reflection_fill = 1.0f;             // how much of the box the outline fills (a circle ~0.79)

// A Microchip's name, upper-cased, contains `word`.
bool ChipNamed(const Lbp3Tag& t, const char* word) {
    if (t.kind != 33) return false;
    std::string name = t.name;
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    return name.find(word) != std::string::npos;
}

void WatchTags() {
    static auto next = std::chrono::steady_clock::time_point{};
    static std::string last;
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + std::chrono::milliseconds(250);
    Lbp3Tag tags[64];
    const int n = Lbp3Runtime::Tags(tags, 64);
    bool raycast = false, reflection = false;
    float best_area = 0.0f;
    for (int i = 0; i < n; ++i) {
        if (!raycast && ChipNamed(tags[i], "RAYCAST")) {
            raycast = true;
            std::scoped_lock lock{chip_mutex};
            const float* at = tags[i].has_parent ? tags[i].parent_pos : tags[i].pos;
            std::memcpy(raycast_at, at, sizeof(raycast_at));
        }
        // with several REFLECTION chips, the one on the biggest object is the mirror (one mirror at a time)
        const float area = std::abs((tags[i].bounds[2] - tags[i].bounds[0]) * (tags[i].bounds[3] - tags[i].bounds[1]));
        if (ChipNamed(tags[i], "REFLECTION") && tags[i].has_bounds && (!reflection || area > best_area)) {
            reflection = true;
            best_area = area;
            std::scoped_lock lock{chip_mutex};
            std::memcpy(reflection_box, tags[i].bounds, sizeof(reflection_box));
            reflection_z = tags[i].parent_pos[2];
            reflection_fill = tags[i].fill;
        }
    }
    if (reflection != reflection_chip.load()) {
        std::printf("Reimagined: REFLECTION chip %s\n", reflection ? "placed: its object has a mirror finish" : "gone");
        std::fflush(stdout);
    }
    if (raycast != raycast_chip.exchange(raycast)) {
        std::printf("Reimagined: RAYCAST chip %s\n", raycast ? "placed: the rays are on" : "gone: the rays are off");
        std::fflush(stdout);
    }
    reflection_chip = reflection;
    std::string line = "Reimagined: tags and chips " + std::to_string(n) + ":";
    for (int i = 0; i < n && i < 16; ++i) {
        char one[320];
        if (tags[i].kind == 33) {
            char raw[3 * 24 + 1] = "";
            for (int b = 0; b < 24; ++b) std::snprintf(raw + 3 * b, 4, "%02x ", tags[i].raw[b]);
            std::snprintf(one, sizeof(one), " [microchip \"%s\" at %.0f,%.0f,%.0f%s%s]", tags[i].name, tags[i].pos[0],
                          tags[i].pos[1], tags[i].pos[2], tags[i].has_parent ? " parent" : "",
                          tags[i].has_bounds ? " outline" : "");
            (void)raw;
        } else {
            std::snprintf(one, sizeof(one), " [tag colour %d%s at %.0f,%.0f,%.0f%s]", tags[i].colour,
                          tags[i].dummy ? " dummy" : "", tags[i].pos[0], tags[i].pos[1], tags[i].pos[2],
                          tags[i].has_parent ? " parent" : "");
        }
        line += one;
    }
    // positions move with physics: compare colours and count only
    std::string key = std::to_string(n);
    for (int i = 0; i < n; ++i) key += "," + std::to_string(tags[i].kind) + ":" + std::to_string(tags[i].colour) + tags[i].name;
    if (key != last) {
        last = key;
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
    }
}

SunPass CurrentSun() {
    const Values& v = Get();
    SunPass sun;
    const bool level = InLevel();
    if (level) WatchTags();
    else if (!in_level_place) raycast_chip = reflection_chip = false; // paused / the Popit: still this level's chips
    // The rays are only where a creator placed them: a Microchip named RAYCAST in the level (the menu's switch allows
    // RAYCAST chips at all).
    if (!v.sun_raycast || !level || !raycast_chip) return sun;
    // The rays come from the RAYCAST chip's object: its world position through the level's camera (view-projection,
    // row-major) onto the screen. Without the camera yet: the level's sun, below.
    bool from_chip = false;
    {
        float m[16];
        float p[3];
        {
            std::scoped_lock lock{chip_mutex};
            std::memcpy(p, raycast_at, sizeof(p));
        }
        if (Lbp3Runtime::Camera(m)) {
            const float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
            const float y = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
            const float w = m[12] * p[0] + m[13] * p[1] + m[14] * p[2] + m[15];
            if (w > 1.0f) {
                // a little smoothing (frame to frame) so a small jump of the camera or the object does not show
                static float sx = -1.0f, sy = -1.0f;
                const float tx = 0.5f + 0.5f * (x / w), ty = 0.5f - 0.5f * (y / w);
                if (sx < -0.5f || std::abs(tx - sx) > 0.3f || std::abs(ty - sy) > 0.3f) { sx = tx; sy = ty; }
                else { sx += (tx - sx) * 0.5f; sy += (ty - sy) * 0.5f; }
                sun.dir_x = sx;
                sun.dir_y = sy;
                from_chip = true;
                sun.emitter = true;
                static auto next_log = std::chrono::steady_clock::time_point{};
                static float logged_x = -9.0f, logged_y = -9.0f;
                const auto now = std::chrono::steady_clock::now();
                if (now >= next_log && (std::abs(sun.dir_x - logged_x) > 0.05f || std::abs(sun.dir_y - logged_y) > 0.05f)) {
                    next_log = now + std::chrono::seconds(1);
                    logged_x = sun.dir_x;
                    logged_y = sun.dir_y;
                    std::printf("Reimagined: RAYCAST source on screen at %.2f, %.2f (object %.0f,%.0f,%.0f)\n", sun.dir_x,
                                sun.dir_y, p[0], p[1], p[2]);
                    std::fflush(stdout);
                }
            }
        }
        // No position this frame: the last one for half a second; then no rays at all. A RAYCAST chip's light is its
        // object's, never the level's sun (that fallback drew a second sunburst in a corner).
        static float last_x = 0.0f, last_y = 0.0f;
        static auto last_at = std::chrono::steady_clock::time_point{};
        const auto now_frame = std::chrono::steady_clock::now();
        if (from_chip) {
            last_x = sun.dir_x;
            last_y = sun.dir_y;
            last_at = now_frame;
        } else if (now_frame - last_at < std::chrono::milliseconds(500)) {
            sun.dir_x = last_x;
            sun.dir_y = last_y;
            sun.emitter = true;
            from_chip = true;
        }
        static bool told = false;
        if (from_chip != told) {
            told = from_chip;
            std::printf("Reimagined: RAYCAST rays %s\n", from_chip ? "come from the chip's object (camera found)"
                                                                     : "wait for the camera (none drawn)");
            std::fflush(stdout);
        }
        if (!from_chip) {
            sun.intensity = 0.0f;
            return sun;
        }
    }
    // Pitch 90 puts the sun straight up (above the top edge); yaw swings it left / right. A low sun sits near the
    // horizon in the middle of the picture, as the game's side-on camera sees it.
    const float pitch = std::clamp(v.sun_pitch.load(), 0.0f, 90.0f) * Pi / 180.0f;
    const float yaw = std::clamp(v.sun_yaw.load(), -90.0f, 90.0f) * Pi / 180.0f;
    if (!from_chip) { // the menu's sun only when the light is not a RAYCAST chip's object (it overwrote the chip's)
        sun.dir_x = 0.5f + std::sin(yaw) * 0.75f;
        sun.dir_y = 0.55f - std::sin(pitch) * 0.85f;
    }
    sun.intensity = std::clamp(v.sun_intensity.load(), 0.0f, 2.0f);
    sun.scatter = std::clamp(v.sun_scatter.load(), 0.0f, 1.0f);
    sun.softness = std::clamp(v.sun_shadow_softness.load(), 0.0f, 1.0f);
    sun.shadow_r = std::clamp(v.sun_shadow_tint_r.load(), 0.0f, 1.0f);
    sun.shadow_g = std::clamp(v.sun_shadow_tint_g.load(), 0.0f, 1.0f);
    sun.shadow_b = std::clamp(v.sun_shadow_tint_b.load(), 0.0f, 1.0f);
    sun.samples = unsigned(SunSamples[std::clamp(v.sun_quality.load(), 0, SunQualityCount - 1)]);
    if (!v.sun_follow_level) return sun;
    Lbp3Environment env{};
    if (!Lbp3Runtime::Environment(&env)) return sun;
    { // the level's values in the log when they change (once a second at most): what a Global Lighting Switch moves
        static float last[10];
        static auto last_log = std::chrono::steady_clock::time_point{};
        const float now_values[10] = {env.lighting, env.colour_correction, env.fog, env.fog_tint, env.darkness,
                                      env.sun_position[0], env.sun_position[1], env.sun_position[2], env.sun_multiplier,
                                      float(env.has_sun * 2 + env.has_global)};
        const auto now = std::chrono::steady_clock::now();
        if (std::memcmp(last, now_values, sizeof(last)) && now - last_log > std::chrono::seconds(1)) {
            std::memcpy(last, now_values, sizeof(last));
            last_log = now;
            std::printf("Reimagined: level light: global lighting %.3f, colour %.3f, fog %.3f, fog tint %.3f, darkness "
                        "%.3f; sun (%.1f %.1f %.1f) x%.2f%s\n",
                        env.lighting, env.colour_correction, env.fog, env.fog_tint, env.darkness, env.sun_position[0],
                        env.sun_position[1], env.sun_position[2], env.sun_multiplier, env.has_sun ? "" : " (no sun found)");
            std::fflush(stdout);
        }
    }
    if (env.has_sun) {
        // A distant sun seen from LBP's side-on camera: its direction's x is left / right, y up / down.
        const float x = env.sun_position[0], y = env.sun_position[1], z = env.sun_position[2];
        const float len = std::sqrt(x * x + y * y + z * z);
        if (len > 1e-3f && !from_chip) {
            sun.dir_x = 0.5f + (x / len) * 0.75f;
            sun.dir_y = 0.55f - (y / len) * 0.85f;
        }
        const float peak = std::max({env.sun_color[0], env.sun_color[1], env.sun_color[2], 1e-3f});
        sun.tint_r = env.sun_color[0] / peak;
        sun.tint_g = env.sun_color[1] / peak;
        sun.tint_b = env.sun_color[2] / peak;
        sun.intensity *= std::clamp(env.sun_multiplier / 1.2f, 0.5f, 1.6f);
    }
    if (env.has_global) {
        // The level's live Global Lighting (1 / 0 / 0 when nothing changed it; a Global Lighting Switch blends these):
        // its lighting scales the rays (0 turns them off), darkness fades them, fog thickens the haze.
        sun.intensity *= std::clamp(env.lighting, 0.0f, 2.0f) * (1.0f - 0.85f * std::clamp(env.darkness, 0.0f, 1.0f));
        sun.scatter = std::clamp(sun.scatter + 0.6f * std::clamp(env.fog, 0.0f, 1.0f), 0.0f, 1.0f);
    }
    return sun;
}

// A general 4x4 inverse (row-major); false when singular.
static bool Invert4(const float* m, float* out) {
    float inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (std::abs(det) < 1e-12f) return false;
    for (int i = 0; i < 16; ++i) out[i] = inv[i] / det;
    return true;
}

// reimagined_refl_debug.txt (the game's folder), read twice a second: "off" or "debug" (testing without the menu)
static int ReflectionDebugMode() {
    static int mode = 0;
    static auto next = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return mode;
    next = now + std::chrono::milliseconds(500);
    int m = 0;
    if (FILE* f = std::fopen("reimagined_refl_debug.txt", "rb")) {
        char text[16]{};
        std::fread(text, 1, sizeof(text) - 1, f);
        std::fclose(f);
        m = std::strncmp(text, "off", 3) == 0 ? 1 : 0;
        if (std::strncmp(text, "debug", 5) == 0) m = text[5] >= '3' && text[5] <= '6' ? text[5] - '0' : 2;
    }
    if (m != mode) {
        std::printf("Reimagined: REFLECTION test mode %s %d\n", m == 1 ? "off" : m >= 2 ? "debug" : "normal", m);
        std::fflush(stdout);
    }
    mode = m;
    return mode;
}

ReflectionPass CurrentReflection() {
    const Values& v = Get();
    ReflectionPass r;
    r.debug = ReflectionDebugMode();
    if (!v.reflection_chips || !InLevel() || !reflection_chip) return r;
    float box[4], z, fill;
    {
        std::scoped_lock lock{chip_mutex};
        std::memcpy(box, reflection_box, sizeof(box));
        z = reflection_z;
        fill = reflection_fill;
    }
    float m[16];
    if (!Lbp3Runtime::Camera(m)) return r;
    // the box's four corners through the camera; the screen box around them
    float u0 = 2.0f, v0 = 2.0f, u1 = -1.0f, v1 = -1.0f;
    for (int c = 0; c < 4; ++c) {
        const float x = box[c & 1 ? 2 : 0], y = box[c & 2 ? 3 : 1];
        const float cx = m[0] * x + m[1] * y + m[2] * z + m[3];
        const float cy = m[4] * x + m[5] * y + m[6] * z + m[7];
        const float w = m[12] * x + m[13] * y + m[14] * z + m[15];
        if (w <= 1.0f) return r;
        const float u = 0.5f + 0.5f * (cx / w), vv = 0.5f - 0.5f * (cy / w);
        u0 = std::min(u0, u); u1 = std::max(u1, u);
        v0 = std::min(v0, vv); v1 = std::max(v1, vv);
    }
    if (u1 <= 0.0f || v1 <= 0.0f || u0 >= 1.0f || v0 >= 1.0f) return r; // off screen
    r.x0 = u0; r.y0 = v0; r.x1 = u1; r.y1 = v1;
    r.strength = r.debug == 1 ? 0.0f : std::clamp(v.reflection_strength.load(), 0.0f, 1.0f);
    r.round = fill < 0.88f;
    r.plane_z = z;
    std::memcpy(r.vp, m, sizeof(m));
    r.has_camera = Invert4(m, r.inv_vp);
    return r;
}

// ---------------------------------------------------------------------------------------------------------------
// Photos: the game renders a photo from its own scene picture and saves it through sceJpegEncEncode; the RAYCAST and
// REFLECTION effects are added later, to the picture shown on the screen only, and rest while paused or in the Popit
// (where the camera is). By the time the photo is saved the screen shows the camera's flash, so the scene is kept
// before it: while paused or in the Popit in a level with the effects, five times a second a frame is made twice (once
// with the effects, forced on, copied; then as shown, copied): the last second of them. bbgpu_photo_effects (the
// encoder's thread) looks for the photo on them, newest first (the camera photographs a part of the view), and adds
// the difference (the effects) where the photo matches the frame (elsewhere, a UI or a moving thing, nothing).
// ---------------------------------------------------------------------------------------------------------------
namespace {
constexpr int PhotoKeep = 6;
struct PhotoCapture {
    unsigned id = 0;
    std::vector<unsigned char> pics[2]; // 0 as shown (without the effects), 1 with them
    unsigned w[2]{}, h[2]{};
};
std::mutex photo_mutex;
PhotoCapture photo_ring[PhotoKeep];
unsigned photo_id = 0;
std::chrono::steady_clock::time_point photo_next{};

struct PhotoMatch {
    float best = -2.0f; // the best correlation found
};

bool PhotoApply(uint8_t* rgb, uint32_t width, uint32_t height, const std::vector<unsigned char>& off,
                const std::vector<unsigned char>& on, unsigned fw, unsigned fh, PhotoMatch& result) {
    // where the photo is on the frame: the camera photographs a part of the view (its frame), so the photo is searched
    // for on the frame without effects: a box of the photo's shape, every size from the whole view down to a fifth of
    // it, at every place, compared on a small grid (coarse first, then refined around the best)
    std::vector<float> lum(size_t(fw) * fh);
    for (size_t i = 0; i < lum.size(); ++i) lum[i] = 0.299f * off[i * 4] + 0.587f * off[i * 4 + 1] + 0.114f * off[i * 4 + 2];
    auto photo_lum = [&](float u, float v) {
        const uint32_t x = std::min(width - 1, uint32_t(u * float(width))), y = std::min(height - 1, uint32_t(v * float(height)));
        const uint8_t* p = rgb + (size_t(y) * width + x) * 3;
        return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
    };
    // the match: normalized correlation of the photo and the frame's box on a grid (1 the same picture; plain areas,
    // the sky, match nothing on their own: only shapes, Sackboy, the objects, line up), higher is better
    auto score = [&](float ox, float oy, float cw, int grid_w) {
        const int grid_h = std::max(4, grid_w * 9 / 16);
        const float ch = cw * float(height) / float(width);
        double sp = 0, sf = 0, spp = 0, sff = 0, spf = 0;
        const int n = grid_w * grid_h;
        for (int gy = 0; gy < grid_h; ++gy) {
            for (int gx = 0; gx < grid_w; ++gx) {
                const float u = (float(gx) + 0.5f) / float(grid_w), v = (float(gy) + 0.5f) / float(grid_h);
                const int fx = std::clamp(int(ox + u * cw), 0, int(fw) - 1), fy = std::clamp(int(oy + v * ch), 0, int(fh) - 1);
                const double pv = photo_lum(u, v), fv = lum[size_t(fy) * fw + fx];
                sp += pv; sf += fv; spp += pv * pv; sff += fv * fv; spf += pv * fv;
            }
        }
        const double vp = spp - sp * sp / n, vf = sff - sf * sf / n;
        if (vp < n * 4.0 || vf < n * 4.0) return -1.0f; // a plain picture or a plain box: nothing to line up
        return float((spf - sp * sf / n) / std::sqrt(vp * vf));
    };
    float best = -2.0f, bx = 0.0f, by = 0.0f, bw = float(fw);
    for (float frac = 1.0f; frac >= 0.2f; frac -= 0.025f) {
        const float cw = float(fw) * frac, ch = cw * float(height) / float(width);
        if (ch > float(fh) + 0.5f) continue;
        const float step = std::max(4.0f, cw / 24.0f);
        for (float oy = 0.0f; oy + ch <= float(fh) + 0.5f; oy += step) {
            for (float ox = 0.0f; ox + cw <= float(fw) + 0.5f; ox += step) {
                const float sc = score(ox, oy, cw, 32) + 0.02f * frac; // a little for the bigger box (the whole view)
                if (sc > best) { best = sc; bx = ox; by = oy; bw = cw; }
            }
        }
    }
    for (float step : {4.0f, 2.0f, 1.0f}) { // refined: place and size
        const float x0 = bx, y0 = by, w0 = bw;
        for (float dw = -2.0f * step; dw <= 2.0f * step; dw += step) {
            for (float dy = -2.0f * step; dy <= 2.0f * step; dy += step) {
                for (float dx = -2.0f * step; dx <= 2.0f * step; dx += step) {
                    const float cw = w0 + dw;
                    if (cw < 16.0f || x0 + dx < -1.0f || y0 + dy < -1.0f || cw > float(fw) + 1.0f) continue;
                    const float sc = score(x0 + dx, y0 + dy, cw, 64) + 0.02f * cw / float(fw);
                    if (sc > best) { best = sc; bx = x0 + dx; by = y0 + dy; bw = cw; }
                }
            }
        }
    }
    const float bh = bw * float(height) / float(width), mean = best;
    if (best < 0.85f) {
        result.best = best;
        return false;
    }
    auto at = [&](uint32_t x, uint32_t y) {
        const unsigned fx = unsigned(std::clamp(bx + (float(x) + 0.5f) * bw / float(width), 0.0f, float(fw - 1)));
        const unsigned fy = unsigned(std::clamp(by + (float(y) + 0.5f) * bh / float(height), 0.0f, float(fh - 1)));
        return (size_t(fy) * fw + fx) * 4;
    };
    unsigned changed = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t f = at(x, y);
            uint8_t* p = rgb + (size_t(y) * width + x) * 3;
            const int dp = std::abs(int(p[0]) - off[f]) + std::abs(int(p[1]) - off[f + 1]) + std::abs(int(p[2]) - off[f + 2]);
            if (dp > 90) continue; // the photo differs here (a UI, something that moved): left as it is
            bool any = false;
            for (int c = 0; c < 3; ++c) {
                const int d = int(on[f + c]) - int(off[f + c]);
                if (d) {
                    p[c] = uint8_t(std::clamp(int(p[c]) + d, 0, 255));
                    any = true;
                }
            }
            changed += any;
        }
    }
    std::printf("Reimagined: photo: RAYCAST / REFLECTION added (%ux%u, %u pixels changed; the photo is the screen's %.0f,%.0f %.0fx%.0f "
                "of %ux%u, correlation %.3f)\n", width, height, changed, bx, by, bw, bh, fw, fh, mean);
    std::fflush(stdout);
    return true;
}
} // namespace

// the presenter, before a frame's settings: an id (> 0) when this frame is one of the kept ones (made twice: with the
// effects forced on, then as shown); 0 otherwise. The forcing is on until PhotoForced.
unsigned PhotoBegin() {
    const Values& v = Get();
    if (!in_level_place.load() || !((v.sun_raycast && raycast_chip) || (v.reflection_chips && reflection_chip))) return 0;
    // only while the effects rest (paused, the Popit): elsewhere a photo cannot be taken
    char details[128] = "", state[128] = "";
    static std::chrono::steady_clock::time_point place_next{};
    static bool held = false;
    const auto now = std::chrono::steady_clock::now();
    if (now >= place_next) {
        place_next = now + std::chrono::milliseconds(250);
        held = Lbp3Runtime::Place(details, sizeof(details), state, sizeof(state)) &&
               (std::strstr(state, "Paused") || std::strstr(state, "In the Popit"));
    }
    if (!held || now < photo_next) return 0;
    photo_next = now + std::chrono::milliseconds(200);
    std::scoped_lock lock{photo_mutex};
    photo_force = 2;
    return ++photo_id;
}

void PhotoForced() {
    photo_force = 0;
}

namespace {
std::mutex upload_mutex;
std::vector<PhotoUpload> uploads;
} // namespace

bool TakePhotoUpload(PhotoUpload& out) {
    std::scoped_lock lock{upload_mutex};
    if (uploads.empty()) return false;
    out = std::move(uploads.front());
    uploads.erase(uploads.begin());
    return true;
}

void PhotoStore(unsigned id, int which, std::vector<unsigned char> rgba, unsigned width, unsigned height) {
    std::scoped_lock lock{photo_mutex};
    PhotoCapture& c = photo_ring[id % PhotoKeep];
    if (c.id != id) {
        c.id = id;
        c.pics[0].clear();
        c.pics[1].clear();
    }
    c.pics[which] = std::move(rgba);
    c.w[which] = width;
    c.h[which] = height;
}

} // namespace Reimagined

namespace Reimagined {
namespace {
// The RAYCAST light drawn on a photo the way post_process.frag's emitter_raycast draws it on the screen (in linear
// light: the core, bloom, the shafts the shapes in front cut, the starburst and the lens-flare ghosts), from where the
// chip's object is in the photo's view (the game's camera is the photo's when it is saved).
bool PhotoRays(uint8_t* rgb, uint32_t w, uint32_t h, const SunPass& sun) {
    static float to_linear[256];
    static bool made = false;
    if (!made) {
        for (int i = 0; i < 256; ++i) {
            const float v = float(i) / 255.0f;
            to_linear[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        made = true;
    }
    auto to_srgb = [](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        const float e = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
        return uint8_t(std::clamp(int(e * 255.0f + 0.5f), 0, 255));
    };
    std::vector<float> lin(size_t(w) * h * 3);
    for (size_t i = 0; i < lin.size(); ++i) lin[i] = to_linear[rgb[i]];
    auto luma = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    auto sample = [&](float u, float v) {
        const uint32_t x = std::min(w - 1, uint32_t(std::max(0.0f, u) * float(w)));
        const uint32_t y = std::min(h - 1, uint32_t(std::max(0.0f, v) * float(h)));
        return &lin[(size_t(y) * w + x) * 3];
    };
    auto smooth = [](float e0, float e1, float x) {
        const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float aspect = float(w) / float(h);
    const float sx = sun.dir_x, sy = sun.dir_y, k = sun.intensity, scatter = sun.scatter;
    const float steps = float(std::max(sun.samples, 4u));
    const float radius = 0.05f + 0.06f * scatter, threshold = 0.75f + (0.5f - 0.75f) * scatter;
    const float falloff = 0.965f + (0.988f - 0.965f) * scatter;
    const float inside = std::min(std::min(sx, 1.0f - sx), std::min(sy, 1.0f - sy));
    const float in_view = smooth(-0.06f, 0.03f, inside);
    if (in_view <= 0.0f) return false;
    const float on_screen = (sx >= 0.0f && sx <= 1.0f && sy >= 0.0f && sy <= 1.0f) ? 1.0f : 0.0f;
    const float ghost_at[4] = {0.45f, 0.85f, 1.25f, 1.7f}, ghost_size[4] = {0.035f, 0.07f, 0.025f, 0.11f};
    const float ghost_tint[4][3] = {{1.0f, 0.6f, 0.25f}, {0.3f, 0.8f, 1.0f}, {0.8f, 0.4f, 1.0f}, {0.5f, 1.0f, 0.6f}};
    const float light[3] = {sun.tint_r, sun.tint_g, sun.tint_b};
    std::vector<float> out(lin.size());
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const float u = (float(x) + 0.5f) / float(w), v = (float(y) + 0.5f) / float(h);
            const float jitter = std::fmod(52.9829189f * std::fmod(0.06711056f * float(x) + 0.00583715f * float(y), 1.0f), 1.0f);
            const float dx = (u - sx) * aspect, dy = v - sy, r = std::sqrt(dx * dx + dy * dy);
            const float su = (sx - u) * (0.92f / steps), sv = (sy - v) * (0.92f / steps);
            float au = u + su * jitter, av = v + sv * jitter, decay = 1.0f, shafts = 0.0f;
            for (float i = 0.0f; i < steps; i += 1.0f) {
                au += su;
                av += sv;
                if (au >= 0.0f && au <= 1.0f && av >= 0.0f && av <= 1.0f) {
                    const float* sc = sample(au, av);
                    const float ex = (au - sx) * aspect, ey = av - sy;
                    const float disc = std::exp(-(ex * ex + ey * ey) / (radius * radius));
                    const float l = luma(sc);
                    const float occ = 1.0f - smooth(0.03f, 0.24f, l);
                    shafts += decay * (1.6f * disc + 0.35f * smooth(threshold, 1.0f, l)) * (1.0f - 0.9f * occ);
                }
                decay *= falloff;
            }
            shafts *= 3.0f / steps;
            const float core = std::exp(-r * r / 0.00035f);
            const float bloom = 0.55f * std::exp(-r * 10.0f) + 0.18f * scatter * std::exp(-r * 3.0f);
            const float angle = std::atan2(dy, dx);
            const float star = std::pow(std::abs(std::cos(angle * 3.0f)), 80.0f) * std::exp(-r * 4.5f) +
                               0.6f * std::pow(std::abs(std::cos(angle * 3.0f + 1.5708f)), 140.0f) * std::exp(-r * 7.0f);
            float ghosts[3] = {0.0f, 0.0f, 0.0f};
            for (int g = 0; g < 4; ++g) {
                const float cu = sx + (0.5f - sx) * ghost_at[g], cv = sy + (0.5f - sy) * ghost_at[g];
                const float gx = (u - cu) * aspect, gy = v - cv;
                const float rg = std::sqrt(gx * gx + gy * gy) / ghost_size[g];
                const float ring = smooth(1.0f, 0.7f, rg) * (0.35f + 0.65f * smooth(0.4f, 0.95f, rg));
                for (int c = 0; c < 3; ++c) ghosts[c] += ghost_tint[g][c] * ring;
            }
            const size_t at = (size_t(y) * w + x) * 3;
            const float amount = shafts * 1.2f + core * 3.0f + bloom + star * 0.9f;
            for (int c = 0; c < 3; ++c) {
                const float glow = light[c] * amount + ghosts[c] * 0.07f * on_screen;
                out[at + c] = lin[at + c] + glow * k * in_view;
            }
        }
    }
    for (size_t i = 0; i < out.size(); ++i) rgb[i] = to_srgb(out[i]);
    return true;
}
} // namespace
} // namespace Reimagined

extern "C" int bbgpu_photo_effects(uint8_t* rgb, uint32_t width, uint32_t height) {
    using namespace Reimagined;
    if (!rgb || width < 320 || height < 180) return 0;
    const float aspect = float(width) / float(height);
    if (std::abs(aspect - 16.0f / 9.0f) > 0.08f) return 0; // icons, stickers: not a photo of the screen
    // the RAYCAST light: drawn on the photo from the photo's own view (the game's camera now), as the screen draws it
    {
        const int before = photo_force.exchange(2);
        const SunPass sun = CurrentSun();
        photo_force = before;
        if (sun.intensity > 0.0f && sun.emitter) {
            // the photo is a part of the view (the camera frames it), so the light is found in the photo itself: the
            // centre of the bright (near white) glow of the chip's object, the one nearest to where the view has it
            SunPass at_light = sun;
            {
                const int gw = 160, gh = 90;
                std::vector<uint8_t> bright(size_t(gw) * gh, 0);
                for (int gy = 0; gy < gh; ++gy) {
                    for (int gx = 0; gx < gw; ++gx) {
                        const uint8_t* q = rgb + (size_t(gy * height / gh) * width + size_t(gx * width / gw)) * 3;
                        bright[size_t(gy) * gw + gx] = q[0] > 235 && q[1] > 235 && q[2] > 235;
                    }
                }
                // blobs (4-connected); the biggest weighted by nearness to the view's guess
                std::vector<int> label(bright.size(), -1);
                float best = 0.0f, bu = sun.dir_x, bv = sun.dir_y;
                for (int start = 0; start < gw * gh; ++start) {
                    if (!bright[start] || label[start] >= 0) continue;
                    std::vector<int> stack{start};
                    label[start] = start;
                    double su = 0, sv = 0;
                    int n = 0;
                    while (!stack.empty()) {
                        const int c = stack.back();
                        stack.pop_back();
                        const int cx = c % gw, cy = c / gw;
                        su += cx + 0.5; sv += cy + 0.5; ++n;
                        const int nb[4] = {cx > 0 ? c - 1 : -1, cx < gw - 1 ? c + 1 : -1, cy > 0 ? c - gw : -1, cy < gh - 1 ? c + gw : -1};
                        for (int m : nb) {
                            if (m >= 0 && bright[m] && label[m] < 0) { label[m] = start; stack.push_back(m); }
                        }
                    }
                    if (n < 6) continue;
                    const float u = float(su / n / gw), v = float(sv / n / gh);
                    const float du = (u - sun.dir_x) * 16.0f / 9.0f, dv = v - sun.dir_y;
                    const float weight = float(n) / (1.0f + 6.0f * (du * du + dv * dv));
                    if (weight > best) { best = weight; bu = u; bv = v; }
                }
                if (best > 0.0f) { at_light.dir_x = bu; at_light.dir_y = bv; }
            }
            if (PhotoRays(rgb, width, height, at_light)) {
                std::printf("Reimagined: photo: RAYCAST light drawn on it (the light at %.2f, %.2f of the photo; the view had it at %.2f, %.2f)\n",
                            at_light.dir_x, at_light.dir_y, sun.dir_x, sun.dir_y);
                std::fflush(stdout);
                if (FILE* f = std::fopen("reimagined_photo_debug_photo.ppm", "wb")) {
                    std::fprintf(f, "P6 %u %u 255\n", width, height);
                    std::fwrite(rgb, 1, size_t(width) * height * 3, f);
                    std::fclose(f);
                }
                return 1;
            }
            std::printf("Reimagined: photo: the RAYCAST light is outside the photo (%.2f, %.2f)\n", sun.dir_x, sun.dir_y);
            std::fflush(stdout);
            return 0;
        }
        std::printf("Reimagined: photo: no RAYCAST light for it (intensity %.2f, from the chip's object %d)\n", sun.intensity, int(sun.emitter));
        std::fflush(stdout);
    }
    std::vector<PhotoCapture> kept;
    {
        std::scoped_lock lock{photo_mutex};
        for (const PhotoCapture& c : photo_ring) {
            if (c.id && !c.pics[0].empty() && !c.pics[1].empty() && c.w[0] == c.w[1] && c.h[0] == c.h[1]) kept.push_back(c);
        }
    }
    if (kept.empty()) return 0; // no effects in this level (nothing kept)
    std::sort(kept.begin(), kept.end(), [](const PhotoCapture& a, const PhotoCapture& b) { return a.id > b.id; });
    float best = -2.0f;
    for (size_t i = 0; i < kept.size(); ++i) {
        const PhotoCapture& c = kept[i];
        std::vector<uint8_t> trial(rgb, rgb + size_t(width) * height * 3);
        PhotoMatch m;
        if (PhotoApply(trial.data(), width, height, c.pics[0], c.pics[1], c.w[0], c.h[0], m)) {
            // for checking: the frame matched (with the effects) and the photo as saved
            if (FILE* f = std::fopen("reimagined_photo_debug_frame.ppm", "wb")) {
                std::fprintf(f, "P6 %u %u 255\n", c.w[1], c.h[1]);
                for (size_t k = 0; k < size_t(c.w[1]) * c.h[1]; ++k) std::fwrite(&c.pics[1][k * 4], 1, 3, f);
                std::fclose(f);
            }
            if (FILE* f = std::fopen("reimagined_photo_debug_photo.ppm", "wb")) {
                std::fprintf(f, "P6 %u %u 255\n", width, height);
                std::fwrite(trial.data(), 1, trial.size(), f);
                std::fclose(f);
            }
            std::memcpy(rgb, trial.data(), trial.size());
            return 1;
        }
        best = std::max(best, m.best);
        if (i == 0) { // the newest, for checking the match: reimagined_photo_debug_{photo,frame}.ppm in the game's folder
            if (FILE* f = std::fopen("reimagined_photo_debug_photo.ppm", "wb")) {
                std::fprintf(f, "P6 %u %u 255\n", width, height);
                std::fwrite(rgb, 1, size_t(width) * height * 3, f);
                std::fclose(f);
            }
            if (FILE* f = std::fopen("reimagined_photo_debug_frame.ppm", "wb")) {
                std::fprintf(f, "P6 %u %u 255\n", c.w[0], c.h[0]);
                for (size_t k = 0; k < size_t(c.w[0]) * c.h[0]; ++k) std::fwrite(&c.pics[0][k * 4], 1, 3, f);
                std::fclose(f);
            }
        }
    }
    std::printf("Reimagined: photo: not found on the last %zu frames kept (best correlation %.3f), saved as the game made it\n", kept.size(), best);
    std::fflush(stdout);
    return 0;
}

extern "C" void bbgpu_photo_upload(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t pitch,
                                   const uint64_t* addresses, int count) {
    using namespace Reimagined;
    if (!rgba || !width || !height || count <= 0) return;
    PhotoUpload u;
    u.width = width;
    u.height = height;
    u.rgba.resize(size_t(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y) std::memcpy(&u.rgba[size_t(y) * width * 4], rgba + size_t(y) * pitch, size_t(width) * 4);
    u.addresses.assign(addresses, addresses + count);
    std::scoped_lock lock{upload_mutex};
    uploads.push_back(std::move(u));
}
