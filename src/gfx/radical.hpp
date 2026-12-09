#pragma once

#include "gfx/framebuffer.hpp"

namespace gfx {

// The hook of a square-root sign, `w` px wide, between rows `top` and
// `bot` (exclusive); it ends at (x + w - 2, top), where the bar over the
// radicand starts. Shared by math entry and the history's typesetter.
inline void draw_radical_sign(Framebuffer& fb, int x, int top, int bot, int w, Color c) {
    const int b = bot - (w >= 8 ? 4 : 1);  // a full-size glyph's baseline
    const int foot = x + w / 2 - 1;
    const int lead = w >= 8 ? x + 1 : x;
    if (lead > x) {
        fb.draw_line(x, b - 4, lead, b - 5, c);
    }
    fb.draw_line(lead, b - (w >= 8 ? 5 : 3), foot, b, c);
    fb.draw_line(foot, b, x + w - 2, top, c);
}

}  // namespace gfx
