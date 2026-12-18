// LBP3 Reimagined: a small look at the game's own frame (before the overlay is drawn on it), a few times a second
// while asked for: Reimagined's import screen follows the game's own import screen, and shows its real progress.
// Copyright (C) LBPPC contributors. GPL-2.0-or-later.
#pragma once

#include <cstdint>

namespace FramePeek {

constexpr int Columns = 32, Rows = 18;

struct Sample {
    uint32_t seq = 0;                  // 0: none yet
    float cells[Rows][Columns][3]{};   // the frame's average colour in a 32 x 18 grid, 0..255
    float bar = -1.0f;                 // the game's import bar, 0..1; -1: no bar on the screen
};

void Want(bool want);                  // Reimagined: start / stop looking
bool Wanted();                         // the presenter: whether to look
void Store(Sample& sample);            // the presenter: a new look (numbered here)
bool Latest(Sample& out);              // Reimagined: the last look

} // namespace FramePeek
