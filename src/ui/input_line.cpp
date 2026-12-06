#include "ui/input_line.hpp"

#include <cctype>
#include <cstdint>
#include <cstring>

namespace ui {

namespace {

int matching_open_in(const char* buf, size_t close) {
    int depth = 0;
    for (int i = static_cast<int>(close); i >= 0; --i) {
        if (buf[i] == ')') {
            ++depth;
        } else if (buf[i] == '(' && --depth == 0) {
            return i;
        }
    }
    return -1;
}

bool exponent_open_at(const char* buf, size_t len, size_t at) {
    return at + 1 < len && buf[at] == '^' && buf[at + 1] == '(';
}

bool exponent_close_at(const char* buf, size_t len, size_t close) {
    if (close >= len || buf[close] != ')') {
        return false;
    }
    const int open = matching_open_in(buf, close);
    return open >= 1 && buf[open - 1] == '^';
}

}  // namespace

bool InputLine::insert(char c) {
    if (len_ + 1 >= kCapacity) {
        return false;
    }
    std::memmove(buf_ + cursor_ + 1, buf_ + cursor_, len_ - cursor_ + 1);
    buf_[cursor_] = c;
    ++len_;
    ++cursor_;
    return true;
}

void InputLine::erase(size_t at, size_t n) {
    std::memmove(buf_ + at, buf_ + at + n, len_ - at - n + 1);
    len_ -= n;
    if (cursor_ > at + n) {
        cursor_ -= n;
    } else if (cursor_ > at) {
        cursor_ = at;
    }
}

bool InputLine::is_exponent_close(size_t close) const {
    return exponent_close_at(buf_, len_, close);
}

bool InputLine::insert_exponent() {
    if (len_ + 3 >= kCapacity) {
        return false;
    }
    insert('^');
    insert('(');
    insert(')');
    --cursor_;  // inside the box
    return true;
}

// The exponent-box keys. Returns the on_key result; *handled false means
// the key is not one of them and takes the plain path.
bool InputLine::math_key(const platform::KeyEvent& ev, bool* handled) {
    using platform::Key;
    *handled = true;
    switch (ev.key) {
        case Key::kRight:
            // Into a box: skip the hidden "^(" in one step.
            if (is_exponent_open(cursor_)) {
                cursor_ += 2;
                return true;
            }
            break;
        case Key::kLeft:
            // Out of the front of a box: back over the hidden "^(".
            if (cursor_ >= 2 && is_exponent_open(cursor_ - 2)) {
                cursor_ -= 2;
                return true;
            }
            break;
        case Key::kBackspace:
            if (cursor_ >= 2 && is_exponent_open(cursor_ - 2)) {
                if (is_exponent_close(cursor_)) {
                    erase(cursor_ - 2, 3);  // an empty box goes entirely
                } else {
                    cursor_ -= 2;  // leave a filled box; never unwrap it
                }
                return true;
            }
            if (cursor_ >= 1 && is_exponent_close(cursor_ - 1)) {
                --cursor_;  // step into the box rather than delete its end
                return true;
            }
            break;
        case Key::kDel:
            if (is_exponent_open(cursor_)) {
                if (is_exponent_close(cursor_ + 2)) {
                    erase(cursor_, 3);
                } else {
                    cursor_ += 2;
                }
                return true;
            }
            if (is_exponent_close(cursor_)) {
                return false;  // the hidden end of a box is not deletable
            }
            break;
        default:
            if (ev.ch == '^') {
                return insert_exponent();
            }
            break;
    }
    *handled = false;
    return false;
}

bool InputLine::on_key(const platform::KeyEvent& ev) {
    using platform::Key;
    if (!ev.pressed) {
        return false;
    }
    if (math_print_) {
        bool handled = false;
        const bool changed = math_key(ev, &handled);
        if (handled) {
            return changed;
        }
    }
    switch (ev.key) {
        case Key::kLeft:
            if (cursor_ > 0) {
                --cursor_;
                return true;
            }
            return false;
        case Key::kRight:
            if (cursor_ < len_) {
                ++cursor_;
                return true;
            }
            return false;
        case Key::kHome:
            cursor_ = 0;
            return true;
        case Key::kBackspace:
            if (cursor_ > 0) {
                std::memmove(buf_ + cursor_ - 1, buf_ + cursor_, len_ - cursor_ + 1);
                --len_;
                --cursor_;
                return true;
            }
            return false;
        case Key::kDel:
            if (cursor_ < len_) {
                std::memmove(buf_ + cursor_, buf_ + cursor_ + 1, len_ - cursor_);
                --len_;
                return true;
            }
            return false;
        default:
            if (ev.ch != 0) {
                return insert(ev.ch);
            }
            return false;
    }
}

void InputLine::clear() {
    buf_[0] = 0;
    len_ = 0;
    cursor_ = 0;
}

void InputLine::set_text(const char* s) {
    std::strncpy(buf_, s, kCapacity - 1);
    buf_[kCapacity - 1] = 0;
    len_ = std::strlen(buf_);
    cursor_ = len_;
}


bool draw_math_text(gfx::Framebuffer& fb, int x, int y, int w, const gfx::Font& font,
                    const char* buf, int cursor, bool math_print, platform::Color color,
                    const platform::Color* bg) {
    using namespace platform::colors;
    const gfx::Font& small = gfx::small_font();
    const int cw = font.width();
    size_t len_ = std::strlen(buf);
    if (len_ > InputLine::kCapacity - 1) {
        len_ = InputLine::kCapacity - 1;
    }
    auto is_exponent_open = [&](size_t at) { return exponent_open_at(buf, len_, at); };
    auto is_exponent_close = [&](size_t at) { return exponent_close_at(buf, len_, at); };
    auto glyph = [&](const gfx::Font& f, int gx, int gy, char ch) {
        if (bg != nullptr) {
            f.draw_char(fb, gx, gy, ch, color, *bg);
        } else {
            f.draw_char(fb, gx, gy, ch, color);
        }
    };

    // Lay the line out first: a pixel x and a level (0 = baseline, 1+ =
    // exponent) for every character and for the end position. Static, not
    // on core 0's stack; rendering is single-threaded on core 0.
    struct Cell {
        int16_t x;
        int8_t level;
        bool hidden;
    };
    static Cell cells[InputLine::kCapacity + 1];
    static int8_t box_depth[InputLine::kCapacity];  // paren depth each open box closes at
    // An exponent box with nothing in it yet draws as a small dotted box.
    constexpr int kBoxW = 6;
    int boxes = 0;
    int depth = 0;
    int level = 0;
    int atom_end = -1;  // a bare "^2" raises its atom up to here
    int px = 0;
    for (size_t i = 0; i <= len_; ++i) {
        Cell& c = cells[i];
        if (static_cast<int>(i) == atom_end) {
            --level;
            atom_end = -1;
        }
        c.x = static_cast<int16_t>(px);
        c.level = static_cast<int8_t>(level);
        c.hidden = false;
        if (i == len_) {
            break;
        }
        const char ch = buf[i];
        if (!math_print) {
            px += cw;
            continue;
        }
        if (ch == '^' && atom_end < 0) {
            c.hidden = true;
            if (is_exponent_open(i)) {
                cells[i + 1] = {static_cast<int16_t>(px), static_cast<int8_t>(level + 1), true};
                ++i;
                ++depth;
                ++level;
                if (boxes < static_cast<int>(InputLine::kCapacity)) {
                    box_depth[boxes++] = static_cast<int8_t>(depth);
                }
                continue;
            }
            // A bare exponent (recalled "x^2", "x^-1"): raise its atom.
            size_t e = i + 1;
            if (e < len_ && buf[e] == '-') {
                ++e;
            }
            while (e < len_ &&
                   (std::isalnum(static_cast<unsigned char>(buf[e])) != 0 || buf[e] == '.')) {
                ++e;
            }
            if (e == i + 1 && e < len_) {
                ++e;  // a single other character
            }
            ++level;
            atom_end = static_cast<int>(e);
            if (e == i + 1) {
                px += kBoxW;  // "^" at the very end: an empty box
            }
            continue;
        }
        if (ch == '(') {
            ++depth;
        } else if (ch == ')') {
            if (boxes > 0 && box_depth[boxes - 1] == depth) {
                c.hidden = true;  // the box's end; it keeps the box's level
                if (buf[i - 1] == '(') {
                    px += kBoxW;  // an empty box: the cursor sits in it
                }
                --boxes;
                --level;
                --depth;
                continue;
            }
            --depth;
        }
        px += level > 0 ? small.width() : cw;
    }

    // Horizontal scroll: keep the cursor in view.
    int off = 0;
    if (cursor >= 0) {
        const int cur_px = cells[cursor].x;
        if (cur_px + 2 > w) {
            off = cur_px + 2 - w;
        }
    }

    // Exponents draw in the small font at the top of the line, a second
    // level a little higher still.
    auto top_of = [&](int lv) { return lv <= 0 ? y : (lv == 1 ? y + 1 : y - 2); };
    bool clipped = false;
    for (size_t i = 0; i < len_; ++i) {
        const Cell& c = cells[i];
        const int cx = x + c.x - off;
        if (c.hidden) {
            // An empty box: draw its placeholder.
            const bool empty_box = buf[i] == '(' && i + 1 < len_ && is_exponent_close(i + 1);
            const bool bare_end = buf[i] == '^' && i + 1 == len_;
            if ((empty_box || bare_end) && cx >= x && cx + kBoxW <= x + w) {
                const int by = top_of(bare_end ? c.level + 1 : c.level);
                for (int k = 0; k < 5; k += 2) {
                    fb.fill_rect(cx + k, by, 1, 1, kGrayLine);
                    fb.fill_rect(cx + k, by + 7, 1, 1, kGrayLine);
                }
                for (int k = 0; k < 8; k += 2) {
                    fb.fill_rect(cx, by + k, 1, 1, kGrayLine);
                    fb.fill_rect(cx + 4, by + k, 1, 1, kGrayLine);
                }
            }
            continue;
        }
        const bool raised = c.level > 0;
        const int gw = raised ? small.width() : cw;
        if (cx + gw > x + w) {
            clipped = true;
            continue;
        }
        if (cx < x) {
            continue;
        }
        if (raised) {
            glyph(small, cx, top_of(c.level), buf[i]);
        } else {
            glyph(font, cx, y, buf[i]);
        }
    }

    if (cursor >= 0) {
        const Cell& c = cells[cursor];
        const int cur_x = x + c.x - off;
        if (c.level > 0) {
            fb.fill_rect(cur_x, top_of(c.level), 1, small.height(), kCursor);
        } else {
            fb.fill_rect(cur_x, y, 2, font.height(), kCursor);
        }
    }
    return clipped;
}

void InputLine::render(gfx::Framebuffer& fb, int x, int y, int w, const gfx::Font& font,
                       bool focused) const {
    const platform::Color black = platform::colors::kBlack;
    draw_math_text(fb, x, y, w, font, buf_, focused ? static_cast<int>(cursor_) : -1,
                   math_print_, platform::colors::kWhite, &black);
}

}  // namespace ui
