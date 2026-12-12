// SPDX-License-Identifier: GPL-2.0-or-later
// LBP3 Reimagined: version badge, its fonts and the sun raycast settings (lbp3_reimagined.h).
#include "lbp3_reimagined.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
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
    } else if (key == "reimagined_badge_pinned") {
        v.badge_pinned = i != 0;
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
                 "reimagined_badge=%d\nreimagined_badge_pinned=%d\nsun_raycast=%d\nsun_quality=%s\nsun_pitch=%.1f\n"
                 "sun_yaw=%.1f\nsun_intensity=%.2f\nsun_scatter=%.2f\nsun_shadow_softness=%.2f\n",
                 int(v.badge.load()), int(v.badge_pinned.load()), int(v.sun_raycast.load()), quality.c_str(),
                 v.sun_pitch.load(), v.sun_yaw.load(), v.sun_intensity.load(), v.sun_scatter.load(),
                 v.sun_shadow_softness.load());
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

// The badge's timeline (seconds since the intro started).
constexpr float FlipAt = 1.35f;   // v1.28 squashes away, v1.30 pops in
constexpr float StampAt = 1.75f;  // the REIMAGINED stamp slaps down
constexpr float LeaveAt = 7.5f;   // not pinned: the badge pops away
constexpr float ChipAt = 7.5f;    // pinned: it shrinks to a chip

struct Badge {
    std::mutex mutex;
    bool started = false, flipped = false, stamped = false, leaving = false;
    float time = 0.0f, step_left = 0.0f;
    Spring scale{0.0f, 0.0f, 0.0f, 210.0f, 11.0f};   // the whole badge
    Spring tilt{0.0f, 0.0f, 0.0f, 170.0f, 8.0f};     // radians: the cardboard wobble
    Spring old_text{1.0f, 0.0f, 1.0f, 320.0f, 18.0f}; // v1.28's horizontal size
    Spring new_text{0.0f, 0.0f, 0.0f, 300.0f, 12.0f}; // v1.30's
    Spring stamp{0.0f, 0.0f, 0.0f, 380.0f, 15.0f};    // REIMAGINED: 0 hidden, 1 stuck down
    Spring spin{0.0f, 0.0f, 0.0f, 120.0f, 9.0f};      // the medallion's turn (radians)
    Spring chip{0.0f, 0.0f, 0.0f, 200.0f, 16.0f};     // 0 full badge, 1 compact chip
    void Restart() {
        started = true;
        flipped = stamped = leaving = false;
        time = step_left = 0.0f;
        scale.Snap(0.0f);
        scale.target = 1.0f;
        scale.Kick(2.0f);
        tilt.Snap(-0.10f);
        tilt.target = -0.035f;
        tilt.Kick(1.6f);
        old_text.Snap(1.0f);
        new_text.Snap(0.0f);
        stamp.Snap(0.0f);
        spin.Snap(0.0f);
        chip.Snap(0.0f);
    }
    bool Visible() const { return started && !(leaving && scale.x < 0.02f && std::abs(scale.v) < 0.05f); }
} badge;

std::atomic<bool> replay_requested{true}; // the first frame starts the intro (when the badge is on)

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

ImU32 Alpha(ImU32 color, float alpha) {
    const unsigned a = unsigned(std::clamp(alpha, 0.0f, 1.0f) * float((color >> IM_COL32_A_SHIFT) & 0xFF));
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

// The medallion: a round Popit pod button, ink rim, orange face, the Sackboy glyph (Popit 'A').
void Medallion(ImDrawList* draw, ImVec2 c, float r, float spin, float k) {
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
        InkText(draw, font_icons, glyph, ImVec2(c.x, c.y + r * 0.04f), Cr::Paper, sackboy, 1.0f, 1.0f, std::sin(spin) * 0.35f,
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
    return badge.Visible();
}

void DrawBadge(float dt, float k) {
    if (!Get().badge) {
        std::scoped_lock lock{badge.mutex};
        badge.started = false;
        return;
    }
    std::scoped_lock lock{badge.mutex};
    if (replay_requested.exchange(false)) badge.Restart();
    if (!badge.started) return;
    const bool pinned = Get().badge_pinned;

    // Timeline events.
    badge.time += dt;
    if (!badge.flipped && badge.time >= FlipAt) {
        badge.flipped = true;
        badge.old_text.target = 0.0f;
        badge.old_text.Kick(-3.0f);
        badge.new_text.target = 1.0f;
        badge.new_text.Kick(6.0f);
        badge.spin.target = 2.0f * Pi;
        badge.tilt.Kick(-1.4f);
        badge.scale.Kick(1.4f);
    }
    if (!badge.stamped && badge.time >= StampAt) {
        badge.stamped = true;
        badge.stamp.target = 1.0f;
        badge.stamp.Kick(9.0f);
        badge.tilt.Kick(1.1f);
        badge.scale.Kick(-1.6f); // the stamp's thump squashes the card
    }
    if (pinned && badge.time >= ChipAt && badge.chip.target == 0.0f) {
        badge.chip.target = 1.0f;
        badge.chip.Kick(2.0f);
    } else if (!pinned && badge.chip.target != 0.0f) {
        badge.chip.target = 0.0f;
    }
    if (!pinned && badge.time >= LeaveAt && !badge.leaving) {
        badge.leaving = true;
        badge.scale.target = 0.0f;
        badge.scale.Kick(1.8f); // a little hop before it pops away
        badge.tilt.Kick(2.2f);
    }
    if (pinned && badge.leaving) {
        badge.leaving = false;
        badge.scale.target = 1.0f;
    }

    // Fixed 240 Hz spring steps.
    constexpr float Step = 1.0f / 240.0f;
    badge.step_left = std::min(badge.step_left + dt, 0.25f);
    while (badge.step_left >= Step) {
        badge.step_left -= Step;
        for (Spring* s : {&badge.scale, &badge.tilt, &badge.old_text, &badge.new_text, &badge.stamp, &badge.spin,
                          &badge.chip}) {
            s->Step(Step);
        }
    }
    if (!badge.Visible()) {
        badge.started = false;
        return;
    }

    namespace Cr = Lbp3Ui::Craft;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    ImFont* letters = font_lettering ? font_lettering : Lbp3Ui::DisplayBold();
    if (!letters) letters = ImGui::GetFont();

    const float s = std::max(badge.scale.x, 0.0f);
    const float chip = std::clamp(badge.chip.x, 0.0f, 1.2f);
    const float angle = badge.tilt.x;
    // Full badge 360 x 112 at 1080p; the chip is 190 x 64.
    const float w = (360.0f + (190.0f - 360.0f) * chip) * k, h = (112.0f + (64.0f - 112.0f) * chip) * k;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 center(viewport->Pos.x + 28.0f * k + w * 0.5f, viewport->Pos.y + 24.0f * k + h * 0.5f);
    const int first = draw->VtxBuffer.Size;

    // The cardboard cut-out: hard shadow, chunky ink outline, card, fibres, stitches.
    Cr::Sticker(draw, center, ImVec2(w, h), 0.0f, 16.0f * k, Cr::Card, Cr::Ink, 4.0f * k, ImVec2(6.0f * k, 7.0f * k),
                IM_COL32(0, 0, 0, 160));
    Cr::Sticker(draw, ImVec2(center.x, center.y + h * 0.25f), ImVec2(w - 6.0f * k, h * 0.45f), 0.0f, 12.0f * k,
                Alpha(Cr::CardDark, 0.4f));
    Cr::Speckle(draw, center, ImVec2(w - 8.0f * k, h - 8.0f * k), 0.0f, 9.0f * k, 1130u);
    Cr::Stitch(draw, center, ImVec2(w, h), 0.0f, 16.0f * k, 7.0f * k, Cr::Paper, 2.2f * k, 7.0f * k, 5.0f * k);

    // Medallion on the left.
    const float r = h * 0.36f;
    const ImVec2 medal(center.x - w * 0.5f + r + 14.0f * k, center.y);
    Medallion(draw, medal, r, badge.spin.x, k);

    // The version: v1.28 squashes away, v1.30 springs in.
    const float text_left = medal.x + r + 14.0f * k;
    const float text_w = center.x + w * 0.5f - 14.0f * k - text_left;
    const float version_size = (46.0f + (30.0f - 46.0f) * chip) * k;
    const ImVec2 version_at(text_left + text_w * 0.5f, center.y - h * (0.16f - 0.16f * chip));
    const ImVec2 shadow(3.0f * k, 4.0f * k);
    if (badge.old_text.x > 0.02f) {
        InkText(draw, letters, version_size, version_at, Cr::Paper, GameVersion, std::max(badge.old_text.x, 0.0f),
                1.0f + (1.0f - std::clamp(badge.old_text.x, 0.0f, 1.0f)) * 0.25f, 0.0f, 3.0f * k, shadow, Cr::Ink,
                IM_COL32(0, 0, 0, 150));
    }
    if (badge.new_text.x > 0.02f) {
        const float n = badge.new_text.x;
        InkText(draw, letters, version_size, version_at, Cr::OrangeLight, ShownVersion, n, 2.0f - std::min(n, 1.3f),
                0.0f, 3.0f * k, shadow, Cr::Ink, IM_COL32(0, 0, 0, 150));
    }

    // REIMAGINED: a red sticker stamped under the version (hidden in the chip, where it is a small R).
    if (badge.stamp.x > 0.02f) {
        const float st = badge.stamp.x;
        const float drop = 1.0f + std::max(0.0f, 1.0f - st) * 1.6f; // starts big, slams down to size
        if (chip < 0.5f) {
            const float a = 1.0f - chip * 2.0f;
            const float size = 22.0f * k * drop;
            const ImVec2 at(version_at.x, center.y + h * 0.26f);
            const ImVec2 box = ImVec2(Cr::TextSize(letters, 22.0f * k, Edition).x + 26.0f * k, 32.0f * k);
            Cr::Sticker(draw, at, ImVec2(box.x * drop, box.y * drop), -0.06f, 7.0f * k, Alpha(Cr::Red, a), Alpha(Cr::Ink, a),
                        3.0f * k, ImVec2(4.0f * k, 5.0f * k), Alpha(IM_COL32(0, 0, 0, 150), a));
            Cr::Stitch(draw, at, ImVec2(box.x * drop, box.y * drop), -0.06f, 7.0f * k, 4.0f * k,
                       Alpha(IM_COL32(255, 220, 200, 255), a), 1.5f * k, 5.0f * k, 4.0f * k);
            InkText(draw, letters, size, at, Alpha(Cr::Paper, a), Edition, 1.0f, 1.0f, -0.06f, 2.0f * k,
                    ImVec2(0, 0), Alpha(Cr::RedDeep, a), 0);
        } else {
            const float a = (chip - 0.5f) * 2.0f;
            const ImVec2 at(center.x + w * 0.5f - 8.0f * k, center.y - h * 0.5f + 6.0f * k);
            draw->AddCircleFilled(ImVec2(at.x + 2.0f * k, at.y + 3.0f * k), 15.0f * k * st, Alpha(IM_COL32(0, 0, 0, 150), a));
            draw->AddCircleFilled(at, 15.0f * k * st, Alpha(Cr::Ink, a));
            draw->AddCircleFilled(at, 12.0f * k * st, Alpha(Cr::Red, a));
            InkText(draw, letters, 18.0f * k, at, Alpha(Cr::Paper, a), "R", st, st, 0.0f, 1.0f * k, ImVec2(0, 0),
                    Alpha(Cr::RedDeep, a), 0);
        }
    }

    // The whole badge springs from its top-left corner and wobbles as one piece of card.
    const ImVec2 pivot(center.x - w * 0.5f, center.y - h * 0.5f);
    TransformVertices(draw, first, pivot, s, s, angle);
}

SunPass CurrentSun() {
    const Values& v = Get();
    SunPass sun;
    if (!v.sun_raycast) return sun;
    // Pitch 90 puts the sun straight up (above the top edge); yaw swings it left / right. A low sun sits near the
    // horizon in the middle of the picture, as the game's side-on camera sees it.
    const float pitch = std::clamp(v.sun_pitch.load(), 0.0f, 90.0f) * Pi / 180.0f;
    const float yaw = std::clamp(v.sun_yaw.load(), -90.0f, 90.0f) * Pi / 180.0f;
    sun.dir_x = 0.5f + std::sin(yaw) * 0.75f;
    sun.dir_y = 0.55f - std::sin(pitch) * 0.85f;
    sun.intensity = std::clamp(v.sun_intensity.load(), 0.0f, 2.0f);
    sun.scatter = std::clamp(v.sun_scatter.load(), 0.0f, 1.0f);
    sun.softness = std::clamp(v.sun_shadow_softness.load(), 0.0f, 1.0f);
    sun.samples = unsigned(SunSamples[std::clamp(v.sun_quality.load(), 0, SunQualityCount - 1)]);
    return sun;
}

} // namespace Reimagined
