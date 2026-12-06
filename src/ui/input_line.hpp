#pragma once

#include <cstddef>

#include "platform/keyboard.hpp"
#include "gfx/font.hpp"
#include "gfx/framebuffer.hpp"

namespace ui {

// Single-line text editor with cursor (task 2.8): insert, backspace,
// delete, left/right/home, horizontal scroll for long content.
class InputLine {
public:
    static constexpr size_t kCapacity = 128;

    InputLine() = default;
    // math_print: see set_math_print().
    explicit InputLine(bool math_print) : math_print_(math_print) {}

    // Returns true if the event modified state (needs redraw).
    bool on_key(const platform::KeyEvent& ev);

    void clear();
    void set_text(const char* s);
    const char* text() const { return buf_; }
    size_t length() const { return len_; }
    bool empty() const { return len_ == 0; }

    // Draw within [x, x+w); y is the text baseline top. Shows a block
    // cursor at the insertion point when focused.
    void render(gfx::Framebuffer& fb, int x, int y, int w, const gfx::Font& font,
                bool focused) const;

    // TI-84 MathPrint-style exponents, for math entry (home, Y=). Typing
    // '^' opens an exponent box: it inserts "^()" with the cursor inside,
    // and the box's contents draw small and raised with the "^(" and ")"
    // hidden, so it is always visible what is in the exponent. RIGHT at
    // the end of the box steps out of it, LEFT steps back in. The text
    // itself stays ordinary — "x^(3)+x^2" — so every parser, the
    // history and saved files are unaffected; a recalled "x^2" draws its
    // exponent raised too. Off by default (notes, file names, scripts).
    void set_math_print(bool on) { math_print_ = on; }

private:
    char buf_[kCapacity] = {};
    size_t len_ = 0;
    size_t cursor_ = 0;
    bool math_print_ = false;

    bool insert(char c);
    bool insert_exponent();
    void erase(size_t at, size_t n);
    // Is the ')' at `close` the hidden end of an exponent box "^(...)"?
    bool is_exponent_close(size_t close) const;
    // Is there an exponent box opening "^(" at `at`?
    bool is_exponent_open(size_t at) const {
        return at + 1 < len_ && buf_[at] == '^' && buf_[at + 1] == '(';
    }
    bool math_key(const platform::KeyEvent& ev, bool* handled);
};

// Draw `text` as math entry shows it (exponent boxes raised in the small
// font when math_print), clipped to [x, x+w). cursor >= 0 draws the
// cursor there and scrolls to keep it in view; bg nullptr draws the glyphs
// over what is already there. Returns true if text ran past the right edge.
bool draw_math_text(gfx::Framebuffer& fb, int x, int y, int w, const gfx::Font& font,
                    const char* text, int cursor, bool math_print, platform::Color color,
                    const platform::Color* bg);

}  // namespace ui
