// SPDX-License-Identifier: GPL-2.0-or-later
// lbppc (merge M-R7): the runtime functions the in-game menu's Players / Trophies / Recording pages read
// (lbp3gpu_set_runtime, gpu/lbp3gpu.h). Each returns "nothing" until the runtime has handed them over (renderer tests,
// which link the menu without a runtime, never do).
#pragma once

#include "../lbp3gpu.h"

namespace Lbp3Runtime {
/// The services the runtime set, or nullptr.
const Lbp3RuntimeServices* Services();
inline int TrophyCount(char* title, uint64_t size) {
    const auto* s = Services();
    return s && s->trophy_count ? s->trophy_count(title, size) : 0;
}
inline bool TrophyGet(int index, RuntimeTrophy* out) {
    const auto* s = Services();
    return s && s->trophy_get && s->trophy_get(index, out) != 0;
}
/// Player `player` (0..3); returns the session's local player count (LBPPC_LOCAL_PLAYERS), 0 without a runtime.
inline int PadPlayer(int player, Lbp3PadPlayer* out) {
    const auto* s = Services();
    return s && s->pad_player ? s->pad_player(player, out) : 0;
}
/// LBP3 Reimagined: the place text ("In the Pod", "Playing ...", "Loading", ...); false without a runtime.
inline bool Place(char* details, size_t details_size, char* state, size_t state_size) {
    const auto* s = Services();
    if (!s || !s->place) return false;
    s->place(details, details_size, state, state_size);
    return true;
}
/// LBP3 Reimagined: the loaded level's sun and live Global Lighting; false without a runtime or a level.
inline bool Environment(Lbp3Environment* out) {
    const auto* s = Services();
    return s && s->environment && s->environment(out) != 0;
}
/// LBP3 Reimagined: the loaded level's tags (up to max); 0 without a runtime or a level.
inline int Tags(Lbp3Tag* out, int max) {
    const auto* s = Services();
    return s && s->tags ? s->tags(out, max) : 0;
}
/// LBP3 Reimagined: the level's view-projection (row-major); false while it is not known.
inline bool Camera(float out[16]) {
    const auto* s = Services();
    return s && s->camera && s->camera(out) != 0;
}
inline const char* UserDir() {
    const auto* s = Services();
    return s && s->user_dir ? s->user_dir() : nullptr;
}
} // namespace Lbp3Runtime
