// SPDX-License-Identifier: GPL-2.0-or-later
// LBP3 Reimagined: version badge, its fonts and the sun raycast settings (lbp3_reimagined.h).
#include "lbp3_reimagined.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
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

namespace Reimagined {

namespace {

constexpr float Pi = 3.14159265f;

ImFont* font_lettering = nullptr;
ImFont* font_icons = nullptr;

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
                 "reflection_chips=%d\nreflection_strength=%.2f\n",
                 int(v.badge.load()), int(v.badge_stay.load()), int(v.sun_raycast.load()), quality.c_str(),
                 v.sun_pitch.load(), v.sun_yaw.load(), v.sun_intensity.load(), v.sun_scatter.load(),
                 v.sun_shadow_softness.load(), int(v.sun_follow_level.load()), int(v.reflection_chips.load()),
                 v.reflection_strength.load());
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
constexpr int MaxParticles = 64;

struct Particle {
    float x, y, vx, vy, life, max, size, turn;
    int kind; // 0 cardboard dust, 1 sparkle, 2 score bubble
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

    float Random(float lo, float hi) {
        rng = rng * 1664525u + 1013904223u;
        return lo + (hi - lo) * float((rng >> 8) & 0xFFFF) / 65535.0f;
    }
    void Add(int kind, float x, float y, float vx, float vy, float life, float size) {
        if (part_count == MaxParticles) return;
        parts[part_count++] = {x, y, vx, vy, life, life, size, Random(-6.0f, 6.0f), kind};
    }
    void Restart() {
        started = true;
        landed = medal_done = flipped = new_done = sticker_done = leaving = false;
        letters_done = 0;
        time = step_left = scribble = 0.0f;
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
        }
    }
    if (t >= b.next_shine) {
        b.shine = 0.0f;
        b.next_shine = t + ShineEvery;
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
        } else { // bubble: drifts up, wobbling
            p.vx = std::sin(p.life * 5.0f + p.turn) * 18.0f;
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
    Cr::Stitch(draw, center, ImVec2(w, h), 0.0f, 16.0f * k, 7.0f * k, Cr::Paper, 2.2f * k, 7.0f * k, 5.0f * k);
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
        Medallion(draw, medal, MedalR * k, badge.spin.x, k, std::sin(badge.time * 2.2f) * 0.10f);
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
        } else {
            Cr::Bubble(draw, pos, p.size * k, std::min(1.0f, life * 1.6f));
        }
    }

    // Squash and stretch from the bottom edge; the swing (and, once settled, a slow breath) from the top middle, like
    // a hanging tag; then the size (shown / resting) from the screen corner.
    TransformVertices(draw, first, at(CardW * 0.5f, CardH), badge.squash_x.x, badge.squash_y.x, 0.0f);
    const float breath = badge.time > 3.6f ? std::sin(badge.time * 1.4f) * 0.012f : 0.0f;
    TransformVertices(draw, first, at(CardW * 0.5f, 0.0f), 1.0f, 1.0f, badge.swing.x + breath);
    TransformVertices(draw, first, anchor, s, s, 0.0f);
}

// Whether the player is in a level (playing, creating, playtesting, their moon): the sun raycast is for levels only,
// never the Pod, menus, films or loading screens. The place is read 4 times a second (runtime_lbp3_place).
bool InLevel() {
    static std::mutex mutex;
    static std::chrono::steady_clock::time_point next{};
    static bool level = false;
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
            // the pause menu: no rays while it is open, back as they were when it closes
            if (std::strstr(state, "Paused")) level = false;
        } else {
            level = true; // no place known (not LBP3 1.28): the menu's switch alone decides
        }
    }
    return level;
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
    for (int i = 0; i < n; ++i) {
        if (!raycast && ChipNamed(tags[i], "RAYCAST")) {
            raycast = true;
            std::scoped_lock lock{chip_mutex};
            const float* at = tags[i].has_parent ? tags[i].parent_pos : tags[i].pos;
            std::memcpy(raycast_at, at, sizeof(raycast_at));
        }
        if (!reflection && ChipNamed(tags[i], "REFLECTION") && tags[i].has_bounds) {
            reflection = true;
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
    else raycast_chip = reflection_chip = false;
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

ReflectionPass CurrentReflection() {
    const Values& v = Get();
    ReflectionPass r;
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
    r.strength = std::clamp(v.reflection_strength.load(), 0.0f, 1.0f);
    r.round = fill < 0.88f;
    r.plane_z = z;
    std::memcpy(r.vp, m, sizeof(m));
    r.has_camera = Invert4(m, r.inv_vp);
    return r;
}

} // namespace Reimagined
