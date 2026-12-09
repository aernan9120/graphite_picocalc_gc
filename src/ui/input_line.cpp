#include "ui/input_line.hpp"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "gfx/radical.hpp"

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

int matching_close_in(const char* buf, size_t len, size_t open) {
    int depth = 0;
    for (size_t i = open; i < len; ++i) {
        if (buf[i] == '(') {
            ++depth;
        } else if (buf[i] == ')' && --depth == 0) {
            return static_cast<int>(i);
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

// A square-root box is the text "sqrt(...)" with its ')' matched; *close
// is where that is.
constexpr size_t kRootOpen = 5;  // strlen("sqrt(")

bool root_at(const char* buf, size_t len, size_t at, size_t* close) {
    if (at + kRootOpen >= len || std::memcmp(buf + at, "sqrt(", kRootOpen) != 0) {
        return false;
    }
    const int c = matching_close_in(buf, len, at + kRootOpen - 1);
    if (c < 0) {
        return false;
    }
    *close = static_cast<size_t>(c);
    return true;
}

bool root_close_at(const char* buf, size_t len, size_t close) {
    if (close >= len || buf[close] != ')') {
        return false;
    }
    const int open = matching_open_in(buf, close);
    return open >= 4 && std::memcmp(buf + open - 4, "sqrt", 4) == 0;
}

// A fraction box is the text "((num)/(den))" with the parens matched:
// the numerator runs [at+2, num_end), the denominator [num_end+3,
// den_end), and the whole box ends with den_end+1.
bool fraction_at(const char* buf, size_t len, size_t at, size_t* num_end, size_t* den_end) {
    if (at + 1 >= len || buf[at] != '(' || buf[at + 1] != '(') {
        return false;
    }
    if (at > 0 && buf[at - 1] == '^') {
        return false;  // that outer '(' belongs to an exponent box
    }
    if (at >= 4 && std::memcmp(buf + at - 4, "sqrt", 4) == 0) {
        return false;  // ... or to a root's
    }
    const int m1 = matching_close_in(buf, len, at + 1);
    if (m1 < 0 || static_cast<size_t>(m1) + 2 >= len || buf[m1 + 1] != '/' || buf[m1 + 2] != '(') {
        return false;
    }
    const int m2 = matching_close_in(buf, len, static_cast<size_t>(m1) + 2);
    if (m2 < 0 || static_cast<size_t>(m2) + 1 >= len || buf[m2 + 1] != ')' ||
        matching_close_in(buf, len, at) != m2 + 1) {
        return false;
    }
    *num_end = static_cast<size_t>(m1);
    *den_end = static_cast<size_t>(m2);
    return true;
}

// The innermost fraction whose numerator (part 0) or denominator (part
// 1) holds cursor position `pos`; returns its start or -1.
int fraction_around(const char* buf, size_t len, size_t pos, int part, size_t* num_end,
                    size_t* den_end) {
    for (int i = static_cast<int>(pos) - 2; i >= 0; --i) {
        size_t m1 = 0;
        size_t m2 = 0;
        if (!fraction_at(buf, len, static_cast<size_t>(i), &m1, &m2)) {
            continue;
        }
        const bool in = part == 0 ? (pos >= static_cast<size_t>(i) + 2 && pos <= m1)
                                  : (pos >= m1 + 3 && pos <= m2);
        if (in) {
            *num_end = m1;
            *den_end = m2;
            return i;
        }
    }
    return -1;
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

bool InputLine::insert_fraction() {
    if (len_ + 7 >= kCapacity) {
        return false;
    }
    for (const char c : {'(', '(', ')', '/', '(', ')', ')'}) {
        insert(c);
    }
    cursor_ -= 5;  // into the numerator
    return true;
}

bool InputLine::insert_root() {
    if (len_ + kRootOpen + 1 >= kCapacity) {
        return false;
    }
    for (const char c : {'s', 'q', 'r', 't', '(', ')'}) {
        insert(c);
    }
    --cursor_;  // under the bar
    return true;
}

// Where a fraction starting at `at` ends its numerator / denominator, if
// `at` starts one.
bool InputLine::fraction(size_t at, size_t* num_end, size_t* den_end) const {
    return fraction_at(buf_, len_, at, num_end, den_end);
}

bool InputLine::in_fraction() const {
    size_t m1 = 0;
    size_t m2 = 0;
    return fraction_around(buf_, len_, cursor_, 0, &m1, &m2) >= 0 ||
           fraction_around(buf_, len_, cursor_, 1, &m1, &m2) >= 0;
}

// The exponent- and fraction-box keys. Returns the on_key result;
// *handled false means the key is not one of them and takes the plain
// path.
bool InputLine::math_key(const platform::KeyEvent& ev, bool* handled) {
    using platform::Key;
    *handled = true;
    size_t m1 = 0;
    size_t m2 = 0;
    size_t rc = 0;
    // A fraction ending its numerator / denominator at `c`, if any.
    auto num_close = [&](size_t c) {
        if (c >= len_ || buf_[c] != ')') {
            return false;
        }
        const int o = matching_open_in(buf_, c);
        return o >= 1 && fraction(static_cast<size_t>(o) - 1, &m1, &m2) && m1 == c;
    };
    auto den_close = [&](size_t c) {
        if (c + 1 >= len_ || buf_[c] != ')' || buf_[c + 1] != ')') {
            return false;
        }
        const int o = matching_open_in(buf_, c + 1);
        return o >= 0 && fraction(static_cast<size_t>(o), &m1, &m2) && m2 == c;
    };
    switch (ev.key) {
        case Key::kF7:  // Shift+F2: a stacked n/d fraction box
            return insert_fraction();
        case Key::kF8:  // Shift+F3: a square root
            return insert_root();
        case Key::kRight:
            // Left side -> numerator -> denominator -> right side.
            if (fraction(cursor_, &m1, &m2)) {
                cursor_ += 2;
                return true;
            }
            if (num_close(cursor_)) {
                cursor_ += 3;
                return true;
            }
            if (den_close(cursor_)) {
                cursor_ += 2;
                return true;
            }
            // Under a root's bar; its far end is a plain step.
            if (root_at(buf_, len_, cursor_, &rc)) {
                cursor_ += kRootOpen;
                return true;
            }
            // Into an exponent box: skip the hidden "^(" in one step.
            if (is_exponent_open(cursor_)) {
                cursor_ += 2;
                return true;
            }
            break;
        case Key::kLeft:
            // Right side -> denominator -> numerator -> left side.
            if (cursor_ >= 2 && den_close(cursor_ - 2)) {
                cursor_ -= 2;
                return true;
            }
            if (cursor_ >= 3 && num_close(cursor_ - 3)) {
                cursor_ -= 3;
                return true;
            }
            if (cursor_ >= 2 && fraction(cursor_ - 2, &m1, &m2)) {
                cursor_ -= 2;
                return true;
            }
            if (cursor_ >= kRootOpen && root_at(buf_, len_, cursor_ - kRootOpen, &rc)) {
                cursor_ -= kRootOpen;
                return true;
            }
            // Out of the front of a box: back over the hidden "^(".
            if (cursor_ >= 2 && is_exponent_open(cursor_ - 2)) {
                cursor_ -= 2;
                return true;
            }
            break;
        case Key::kUp: {
            const int f = fraction_around(buf_, len_, cursor_, 1, &m1, &m2);
            if (f < 0) {
                break;
            }
            cursor_ = m1;  // denominator -> end of the numerator
            return true;
        }
        case Key::kDown: {
            const int f = fraction_around(buf_, len_, cursor_, 0, &m1, &m2);
            if (f < 0) {
                break;
            }
            cursor_ = m2;  // numerator -> end of the denominator
            return true;
        }
        case Key::kBackspace:
            // Start of a numerator: an empty fraction goes entirely, a
            // filled one is left to its left side.
            if (cursor_ >= 2 && fraction(cursor_ - 2, &m1, &m2)) {
                if (m1 == cursor_ && m2 == m1 + 3) {
                    erase(cursor_ - 2, 7);
                } else {
                    cursor_ -= 2;
                }
                return true;
            }
            // Start of a denominator: back to the numerator's end (an
            // empty fraction goes entirely).
            if (cursor_ >= 3 && num_close(cursor_ - 3)) {
                const size_t f = static_cast<size_t>(matching_open_in(buf_, m1)) - 1;
                if (m1 == f + 2 && m2 == cursor_) {
                    erase(f, 7);
                } else {
                    cursor_ -= 3;
                }
                return true;
            }
            // Just after a fraction: step into the denominator.
            if (cursor_ >= 2 && den_close(cursor_ - 2)) {
                cursor_ -= 2;
                return true;
            }
            if (cursor_ >= kRootOpen && root_at(buf_, len_, cursor_ - kRootOpen, &rc)) {
                if (rc == cursor_) {
                    erase(cursor_ - kRootOpen, kRootOpen + 1);  // an empty root
                } else {
                    cursor_ -= kRootOpen;
                }
                return true;
            }
            if (cursor_ >= 1 && root_close_at(buf_, len_, cursor_ - 1)) {
                --cursor_;
                return true;
            }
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
            if (fraction(cursor_, &m1, &m2)) {
                if (m1 == cursor_ + 2 && m2 == m1 + 3) {
                    erase(cursor_, 7);
                } else {
                    cursor_ += 2;
                }
                return true;
            }
            if (num_close(cursor_) || den_close(cursor_)) {
                return false;  // the hidden parts of a fraction stay
            }
            if (root_at(buf_, len_, cursor_, &rc)) {
                if (rc == cursor_ + kRootOpen) {
                    erase(cursor_, kRootOpen + 1);
                } else {
                    cursor_ += kRootOpen;
                }
                return true;
            }
            if (root_close_at(buf_, len_, cursor_)) {
                return false;
            }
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
    const bool changed = edit_key(ev);
    // Typing can complete a "sqrt(...)" around the cursor; its name is
    // then hidden, so the cursor moves under the bar.
    if (math_print_) {
        size_t rc = 0;
        for (size_t k = 1; k < kRootOpen && k <= cursor_; ++k) {
            if (root_at(buf_, len_, cursor_ - k, &rc)) {
                cursor_ += kRootOpen - k;
                break;
            }
        }
    }
    return changed;
}

bool InputLine::edit_key(const platform::KeyEvent& ev) {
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


namespace {

// Math-entry layout (draw_math_text). Every character gets a cell — its
// pixel x, the top y of its glyph, and whether it draws in the small
// font — and so does the end position, which is where the cursor can go.
// Box syntax ("^(", the fraction's parens and slash) is hidden. Static,
// not on core 0's stack; rendering is single-threaded on core 0.
struct Cell {
    int16_t x;
    int16_t y;
    bool small;
    bool hidden;
};
// Things drawn besides glyphs: fraction bars and empty-box placeholders.
struct Mark {
    int16_t x;
    int16_t y;
    int16_t w;  // a bar's width; 0: a placeholder box; -1 / 1 with h: a
                // bracket; more with h: a root sign and its bar
    bool small;
    int16_t h = 0;  // a bracket's (w < 0: left) or root's height
};
constexpr int kMaxMarks = 64;
constexpr int kBracketW = 4;
// Boxes nested deeper than this show as plain text: the layout recurses,
// and core 0's stack is small.
constexpr int kMaxNesting = 4;
constexpr int kSmallW = 5;
constexpr int kSmallH = 8;

struct Extent {
    int w;
    int top;
    int bot;  // exclusive
};

struct MathLayout {
    const char* buf;
    size_t len;
    int main_w;
    int main_h;
    Cell* cells;
    Mark* marks;
    int nmarks = 0;

    void cell(bool place, size_t k, int x, int y, bool small, bool hidden) {
        if (place) {
            cells[k] = {static_cast<int16_t>(x), static_cast<int16_t>(y), small, hidden};
        }
    }
    void mark(bool place, int x, int y, int w, bool small, int h = 0) {
        if (place && nmarks < kMaxMarks) {
            marks[nmarks++] = {static_cast<int16_t>(x), static_cast<int16_t>(y),
                               static_cast<int16_t>(w), small, static_cast<int16_t>(h)};
        }
    }

    // Lay out [b, e) from x0 with glyph tops at `ref`; `place` writes the
    // cells and marks, otherwise this only measures. `box`: [b, e) is the
    // inside of a box, so its end position is a hidden ')' and an empty
    // one shows a placeholder.
    // Fractions keep the size of the line they are in, so the result can
    // be taller than a line; its extent says how tall.
    Extent lay(size_t b, size_t e, bool small, int x0, int ref, bool place, bool box,
               int nest = 0) {
        const int gw = small ? kSmallW : main_w;
        const int gh = small ? kSmallH : main_h;
        const bool boxes = nest < kMaxNesting;
        int px = x0;
        int top = ref;
        int bot = ref + gh;
        if (b == e && box) {
            cell(place, e, px, ref, small, true);
            mark(place, px, ref, 0, small);
            return {gw + 1, top, bot};
        }
        size_t i = b;
        int frac_top = ref;  // top of a fraction just before `i`
        bool after_frac = false;
        while (i < e) {
            size_t m1 = 0;
            size_t m2 = 0;
            const char ch = buf[i];
            if (boxes && ch == '(' && fraction_at(buf, len, i, &m1, &m2) && m2 + 1 < e) {
                const Extent n = lay(i + 2, m1, small, 0, 0, false, true, nest + 1);
                const Extent d = lay(m1 + 3, m2, small, 0, 0, false, true, nest + 1);
                // Raised to a power, it needs brackets: without them the
                // exponent reads as the numerator's.
                const bool raised = m2 + 2 < e && buf[m2 + 2] == '^';
                const int inner = n.w > d.w ? n.w : d.w;
                const int bw = inner + 2;
                const int bar = ref + gh / 2;
                const int nref = bar - 1 - n.bot;
                const int dref = bar + 2 - d.top;
                cell(place, i, px, ref, small, true);
                cell(place, i + 1, px, ref, small, true);
                if (raised) {
                    const int ft = nref + n.top;
                    const int fh = dref + d.bot - ft;
                    mark(place, px, ft, -1, small, fh);
                    px += kBracketW;
                    mark(place, px + bw + 1, ft, 1, small, fh);
                }
                if (place) {
                    lay(i + 2, m1, small, px + 1 + (inner - n.w) / 2, nref, true, true, nest + 1);
                    lay(m1 + 3, m2, small, px + 1 + (inner - d.w) / 2, dref, true, true, nest + 1);
                }
                cell(place, m1 + 1, px, ref, small, true);
                cell(place, m1 + 2, px, ref, small, true);
                cell(place, m2 + 1, px + bw, ref, small, true);
                mark(place, px, bar, bw, small);
                frac_top = nref + n.top;
                after_frac = true;
                top = nref + n.top < top ? nref + n.top : top;
                bot = dref + d.bot > bot ? dref + d.bot : bot;
                px += bw + 1 + (raised ? kBracketW : 0);
                i = m2 + 2;
                continue;
            }
            // Exponents sit near the top of a main line, above a small one,
            // and at the top of a fraction or root they raise.
            int eref = small ? ref - 3 : ref + 1;
            if (after_frac && frac_top < eref) {
                eref = frac_top;
            }
            after_frac = false;
            size_t rc = 0;
            if (boxes && ch == 's' && root_at(buf, len, i, &rc) && rc < e) {
                const int sign = small ? kSmallW : main_w;
                for (size_t k = i; k < i + kRootOpen; ++k) {
                    cell(place, k, px, ref, small, true);
                }
                const Extent c = lay(i + kRootOpen, rc, small, px + sign, ref, place, true,
                                     nest + 1);
                const int rt = c.top - 2;  // the bar covers everything inside
                const int rw = sign + c.w + 1;
                mark(place, px, rt, rw, small, c.bot - rt);
                top = rt < top ? rt : top;
                bot = c.bot > bot ? c.bot : bot;
                frac_top = rt;
                after_frac = true;
                px += rw + 1;
                i = rc + 1;
                continue;
            }
            if (boxes && ch == '^') {
                cell(place, i, px, ref, small, true);
                Extent x{0, eref, eref + kSmallH};
                size_t next = 0;
                if (exponent_open_at(buf, len, i)) {
                    int close = matching_close_in(buf, len, i + 1);
                    const bool closed = close >= 0 && static_cast<size_t>(close) < e;
                    const size_t ce = closed ? static_cast<size_t>(close) : e;
                    cell(place, i + 1, px, eref, true, true);
                    // One holding a fraction grows upward, off the baseline.
                    const Extent in = lay(i + 2, ce, true, 0, 0, false, closed, nest + 1);
                    eref -= in.bot - kSmallH;
                    if (place) {
                        lay(i + 2, ce, true, px, eref, true, closed, nest + 1);
                    }
                    x = {in.w, eref + in.top, eref + in.bot};
                    next = closed ? ce + 1 : e;
                } else {
                    // A bare exponent (recalled "x^2", "x^-1"): raise its atom.
                    size_t ea = i + 1;
                    if (ea < e && buf[ea] == '-') {
                        ++ea;
                    }
                    while (ea < e && (std::isalnum(static_cast<unsigned char>(buf[ea])) != 0 ||
                                      buf[ea] == '.')) {
                        ++ea;
                    }
                    if (ea == i + 1 && ea < e) {
                        ++ea;  // a single other character
                    }
                    if (ea == i + 1) {
                        mark(place, px, eref, 0, true);  // "^" at the very end
                        x.w = kSmallW + 1;
                    } else {
                        x = lay(i + 1, ea, true, px, eref, place, false, nest + 1);
                    }
                    next = ea;
                }
                top = x.top < top ? x.top : top;
                bot = x.bot > bot ? x.bot : bot;
                px += x.w;
                i = next;
                continue;
            }
            cell(place, i, px, ref, small, false);
            px += gw;
            ++i;
        }
        cell(place, e, px, ref, small, box);
        return {px - x0, top, bot};
    }
};

Cell g_cells[InputLine::kCapacity + 1];
Mark g_marks[kMaxMarks];

}  // namespace

MathExtent measure_math_text(const gfx::Font& font, const char* buf, int cursor,
                             bool math_print) {
    MathExtent out{0, font.height(), 0, font.height()};
    size_t len = std::strlen(buf);
    if (len > InputLine::kCapacity - 1) {
        len = InputLine::kCapacity - 1;
    }
    if (!math_print || len == 0) {
        return out;
    }
    MathLayout lay{buf, len, font.width(), font.height(), g_cells, g_marks};
    const Extent e = lay.lay(0, len, false, 0, 0, true, false);
    out.top = e.top;
    out.bot = e.bot;
    if (cursor >= 0) {
        const Cell& c = g_cells[cursor];
        out.cursor_top = c.y;
        out.cursor_bot = c.y + (c.small ? kSmallH : font.height());
    }
    return out;
}

bool draw_math_text(gfx::Framebuffer& fb, int x, int y, int w, const gfx::Font& font,
                    const char* buf, int cursor, bool math_print, platform::Color color,
                    const platform::Color* bg) {
    using namespace platform::colors;
    const gfx::Font& small = gfx::small_font();
    size_t len = std::strlen(buf);
    if (len > InputLine::kCapacity - 1) {
        len = InputLine::kCapacity - 1;
    }
    auto glyph = [&](const gfx::Font& f, int gx, int gy, char ch) {
        if (bg != nullptr) {
            f.draw_char(fb, gx, gy, ch, color, *bg);
        } else {
            f.draw_char(fb, gx, gy, ch, color);
        }
    };

    Cell* const cells = g_cells;
    Mark* const marks = g_marks;
    MathLayout lay{buf, len, font.width(), font.height(), cells, marks};
    if (math_print) {
        lay.lay(0, len, false, 0, y, true, false);
    } else {
        for (size_t i = 0; i <= len; ++i) {
            cells[i] = {static_cast<int16_t>(i * font.width()), static_cast<int16_t>(y), false,
                        false};
        }
    }

    // Horizontal scroll: keep the cursor in view.
    int off = 0;
    if (cursor >= 0) {
        const int cur_px = cells[cursor].x;
        if (cur_px + 2 > w) {
            off = cur_px + 2 - w;
        }
    }

    for (int k = 0; k < lay.nmarks; ++k) {
        const Mark& mk = marks[k];
        const int mx = x + mk.x - off;
        if (mk.h > 0 && mk.w > 1) {
            const int sign = mk.small ? small.width() : font.width();
            if (mx >= x && mx + sign <= x + w) {
                gfx::draw_radical_sign(fb, mx, mk.y, mk.y + mk.h, sign, color);
            }
            const int x0 = mx + sign - 2 < x ? x : mx + sign - 2;
            const int x1 = mx + mk.w > x + w ? x + w : mx + mk.w;
            if (x1 > x0) {
                fb.fill_rect(x0, mk.y, x1 - x0, 1, color);
            }
            continue;
        }
        if (mk.h > 0) {
            if (mx >= x && mx + 3 <= x + w) {
                fb.fill_rect(mk.w < 0 ? mx : mx + 2, mk.y + 1, 1, mk.h - 2, color);
                fb.fill_rect(mx + 1, mk.y, 1, 1, color);
                fb.fill_rect(mx + 1, mk.y + mk.h - 1, 1, 1, color);
            }
            continue;
        }
        if (mk.w > 0) {
            // A fraction bar, clipped to the line.
            const int x0 = mx < x ? x : mx;
            const int x1 = mx + mk.w > x + w ? x + w : mx + mk.w;
            if (x1 > x0) {
                fb.fill_rect(x0, mk.y, x1 - x0, 1, color);
            }
            continue;
        }
        // An empty box: a dotted outline, most of a character's size.
        const int bw = mk.small ? 5 : 7;
        const int bh = mk.small ? 7 : 13;
        const int by = mk.small ? mk.y : mk.y + 1;
        if (mx < x || mx + bw > x + w) {
            continue;
        }
        for (int k2 = 0; k2 < bw; k2 += 2) {
            fb.fill_rect(mx + k2, by, 1, 1, kGrayLine);
            fb.fill_rect(mx + k2, by + bh - 1, 1, 1, kGrayLine);
        }
        for (int k2 = 0; k2 < bh; k2 += 2) {
            fb.fill_rect(mx, by + k2, 1, 1, kGrayLine);
            fb.fill_rect(mx + bw - 1, by + k2, 1, 1, kGrayLine);
        }
    }

    bool clipped = false;
    for (size_t i = 0; i < len; ++i) {
        const Cell& c = cells[i];
        if (c.hidden) {
            continue;
        }
        const int cx = x + c.x - off;
        const int gw = c.small ? small.width() : font.width();
        if (cx + gw > x + w) {
            clipped = true;
            continue;
        }
        if (cx < x) {
            continue;
        }
        glyph(c.small ? small : font, cx, c.y, buf[i]);
    }

    if (cursor >= 0) {
        const Cell& c = cells[cursor];
        const int cur_x = x + c.x - off;
        if (c.small) {
            fb.fill_rect(cur_x, c.y, 1, small.height(), kCursor);
        } else {
            fb.fill_rect(cur_x, c.y, 2, font.height(), kCursor);
        }
    }
    return clipped;
}

MathExtent InputLine::measure(const gfx::Font& font) const {
    return measure_math_text(font, buf_, static_cast<int>(cursor_), math_print_);
}

void InputLine::render(gfx::Framebuffer& fb, int x, int y, int w, const gfx::Font& font,
                       bool focused) const {
    const platform::Color black = platform::colors::kBlack;
    draw_math_text(fb, x, y, w, font, buf_, focused ? static_cast<int>(cursor_) : -1,
                   math_print_, platform::colors::kWhite, &black);
}

}  // namespace ui
