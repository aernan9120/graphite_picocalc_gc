// InputLine's MathPrint exponent and fraction boxes (2026-12-06): the key handling
// only. Drawing is checked on screen (graphite-shot); the gfx calls
// render() needs are stubbed below so this links without the Pico SDK.
#include <cstdio>
#include <cstring>

#include "gfx/font.hpp"
#include "gfx/framebuffer.hpp"
#include "ui/input_line.hpp"

namespace gfx {
void Font::draw_char(Framebuffer&, int, int, char, Color, Color) const {}
void Font::draw_char(Framebuffer&, int, int, char, Color) const {}
const Font& main_font() {
    static const uint8_t kData[2] = {8, 16};
    static const Font font(kData);
    return font;
}
const Font& small_font() {
    static const uint8_t kData[2] = {5, 8};
    static const Font font(kData);
    return font;
}
void Framebuffer::fill_rect(int, int, int, int, Color) {}
void Framebuffer::draw_line(int, int, int, int, Color) {}
}  // namespace gfx

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++g_failures;
    }
}

platform::KeyEvent key(platform::Key k) {
    platform::KeyEvent ev{};
    ev.key = k;
    ev.pressed = true;
    return ev;
}

platform::KeyEvent ch(char c) {
    platform::KeyEvent ev{};
    ev.key = platform::Key::kPrintable;
    ev.ch = c;
    ev.pressed = true;
    return ev;
}

void type(ui::InputLine& in, const char* s) {
    for (; *s != 0; ++s) {
        in.on_key(ch(*s));
    }
}

void check_text(const ui::InputLine& in, const char* want, const char* what) {
    ++g_checks;
    if (std::strcmp(in.text(), want) != 0) {
        std::printf("FAIL: %s: \"%s\" (expected \"%s\")\n", what, in.text(), want);
        ++g_failures;
    }
}

}  // namespace

int main() {
    using platform::Key;

    // '^' opens a box with the cursor inside; RIGHT leaves it.
    {
        ui::InputLine in(true);
        type(in, "x^3");
        check_text(in, "x^(3)", "^ opens a box, typing fills it");
        in.on_key(key(Key::kRight));
        type(in, "+x^2");
        in.on_key(key(Key::kRight));
        type(in, "+22");
        check_text(in, "x^(3)+x^(2)+22", "RIGHT exits the box: rest stays on the baseline");
    }
    // Math inside the exponent, and nesting.
    {
        ui::InputLine in(true);
        type(in, "2^x+1");
        in.on_key(key(Key::kRight));
        type(in, "*3");
        check_text(in, "2^(x+1)*3", "a sum in the exponent");
        in.clear();
        type(in, "e^-x^2");
        in.on_key(key(Key::kRight));
        in.on_key(key(Key::kRight));
        type(in, "+1");
        check_text(in, "e^(-x^(2))+1", "a nested exponent, two RIGHTs out");
    }
    // LEFT steps back into a box; RIGHT skips the hidden "^(".
    {
        ui::InputLine in(true);
        type(in, "x^2");
        in.on_key(key(Key::kRight));
        in.on_key(key(Key::kLeft));  // back into the box, after the 2
        type(in, "1");
        check_text(in, "x^(21)", "LEFT re-enters the box at its end");
        in.on_key(key(Key::kHome));
        in.on_key(key(Key::kRight));  // past x
        in.on_key(key(Key::kRight));  // over "^(" into the box
        type(in, "5");
        check_text(in, "x^(521)", "RIGHT enters at the box's start");
    }
    // Backspace: an empty box goes whole; a filled one is never unwrapped.
    {
        ui::InputLine in(true);
        type(in, "x^");
        in.on_key(key(Key::kBackspace));
        check_text(in, "x", "backspace removes an empty box");
        type(in, "^2");
        in.on_key(key(Key::kRight));
        in.on_key(key(Key::kBackspace));  // steps into the box
        check_text(in, "x^(2)", "backspace after a box steps in");
        in.on_key(key(Key::kBackspace));  // deletes the 2
        check_text(in, "x^()", "then deletes inside it");
        in.on_key(key(Key::kBackspace));  // the empty box goes
        check_text(in, "x", "and the emptied box goes too");
    }
    // Fractions (Shift+F2 = F7): numerator, DOWN to the denominator,
    // RIGHT out of the box.
    {
        ui::InputLine in(true);
        in.on_key(key(Key::kF7));
        check_text(in, "(()/())", "F7 inserts an empty fraction");
        type(in, "5x+22");
        in.on_key(key(Key::kDown));
        type(in, "22x-3");
        in.on_key(key(Key::kRight));
        type(in, "+1");
        check_text(in, "((5x+22)/(22x-3))+1", "fill top, DOWN, fill bottom, RIGHT out");
    }
    // RIGHT walks left side -> numerator -> denominator -> right side.
    {
        ui::InputLine in(true);
        in.on_key(key(Key::kF7));
        type(in, "1");
        in.on_key(key(Key::kRight));  // numerator end -> denominator start
        type(in, "2");
        check_text(in, "((1)/(2))", "RIGHT from the numerator's end enters the denominator");
        in.on_key(key(Key::kHome));
        in.on_key(key(Key::kRight));  // into the numerator
        type(in, "a");
        check_text(in, "((a1)/(2))", "RIGHT from the left side enters the numerator");
    }
    // LEFT walks the reverse; UP goes back to the numerator.
    {
        ui::InputLine in(true);
        in.set_text("((ab)/(cd))");
        in.on_key(key(Key::kLeft));  // right side -> denominator end
        type(in, "1");
        check_text(in, "((ab)/(cd1))", "LEFT from the right side enters the denominator");
        for (int i = 0; i < 4; ++i) {
            in.on_key(key(Key::kLeft));  // to the start, then the numerator's end
        }
        type(in, "2");
        check_text(in, "((ab2)/(cd1))", "LEFT from the denominator's start reaches the numerator");
        for (int i = 0; i < 4; ++i) {
            in.on_key(key(Key::kLeft));  // to the start, then the left side
        }
        type(in, "3");
        check_text(in, "3((ab2)/(cd1))", "LEFT from the numerator's start leaves the box");
        in.set_text("((a)/(b))");
        in.on_key(key(Key::kLeft));
        ++g_checks;
        if (!in.in_fraction()) {
            std::printf("FAIL: in_fraction in the denominator\n");
            ++g_failures;
        }
        in.on_key(key(Key::kUp));
        type(in, "x");
        check_text(in, "((ax)/(b))", "UP moves to the numerator");
    }
    // Backspace: an empty fraction goes whole; a filled one stays.
    {
        ui::InputLine in(true);
        type(in, "2");
        in.on_key(key(Key::kF7));
        in.on_key(key(Key::kBackspace));
        check_text(in, "2", "backspace removes an empty fraction");
        in.on_key(key(Key::kF7));
        type(in, "1");
        in.on_key(key(Key::kDown));
        in.on_key(key(Key::kBackspace));  // denominator start -> numerator end
        check_text(in, "2((1)/())", "backspace in an empty denominator steps back");
        in.on_key(key(Key::kBackspace));
        check_text(in, "2(()/())", "then deletes the numerator");
        in.on_key(key(Key::kDown));
        in.on_key(key(Key::kBackspace));
        check_text(in, "2", "and an emptied fraction goes");
    }
    // An exponent holding "(a)/(b)" typed by hand is not a fraction box.
    {
        ui::InputLine in(true);
        type(in, "x^(a)/(b)");
        for (int i = 0; i < 7; ++i) {
            in.on_key(key(Key::kLeft));
        }
        type(in, "1");
        check_text(in, "x^(1(a)/(b))", "LEFT stops at the exponent box's start");
    }
    // A stacked fraction reports its height, so the screen makes room.
    {
        ui::InputLine in(true);
        type(in, "x+1");
        const int one = in.measure(gfx::main_font()).bot - in.measure(gfx::main_font()).top;
        in.on_key(key(Key::kF7));
        const ui::MathExtent f = in.measure(gfx::main_font());
        in.on_key(key(Key::kF7));  // a fraction in the numerator
        const ui::MathExtent ff = in.measure(gfx::main_font());
        ++g_checks;
        if (one != gfx::main_font().height() || f.bot - f.top <= 2 * one ||
            ff.top >= f.top || ff.bot != f.bot || ff.cursor_top != ff.top) {
            std::printf("FAIL: measured heights %d / %d..%d / %d..%d cursor %d\n", one, f.top,
                        f.bot, ff.top, ff.bot, ff.cursor_top);
            ++g_failures;
        }
        // Nested past the cap: still bounded, every key still lands.
        for (int i = 0; i < 12; ++i) {
            in.on_key(key(Key::kF7));
            (void)in.measure(gfx::main_font());
        }
        type(in, "7");
        ++g_checks;
        if (std::strstr(in.text(), "((7)/())") == nullptr) {
            std::printf("FAIL: deep nesting: %s\n", in.text());
            ++g_failures;
        }
    }
    // Square roots (Shift+F3 = F8): arrows step in and out at the ends.
    {
        ui::InputLine in(true);
        type(in, "2");
        in.on_key(key(Key::kF8));
        type(in, "x+1");
        in.on_key(key(Key::kRight));
        type(in, "+3");
        check_text(in, "2sqrt(x+1)+3", "F8, fill, RIGHT out");
        in.on_key(key(Key::kHome));
        in.on_key(key(Key::kRight));
        in.on_key(key(Key::kRight));  // in, past the hidden name
        type(in, "5");
        check_text(in, "2sqrt(5x+1)+3", "RIGHT enters at the root's start");
        in.on_key(key(Key::kLeft));
        in.on_key(key(Key::kLeft));  // out of the front
        type(in, "7");
        check_text(in, "27sqrt(5x+1)+3", "LEFT leaves by the front");
        in.set_text("sqrt(x)");
        in.on_key(key(Key::kLeft));
        type(in, "y");
        check_text(in, "sqrt(xy)", "LEFT enters from the right");
    }
    // Roots: backspace, fractions inside, and typing the name by hand.
    {
        ui::InputLine in(true);
        type(in, "1");
        in.on_key(key(Key::kF8));
        in.on_key(key(Key::kBackspace));
        check_text(in, "1", "backspace removes an empty root");
        in.set_text("sqrt(5)");
        in.on_key(key(Key::kBackspace));  // steps in
        in.on_key(key(Key::kBackspace));
        in.on_key(key(Key::kBackspace));
        check_text(in, "", "backspace steps in, clears it, then removes it");
        in.on_key(key(Key::kF8));
        in.on_key(key(Key::kF7));
        type(in, "1");
        in.on_key(key(Key::kDown));
        type(in, "2");
        in.on_key(key(Key::kRight));  // out of the fraction, still in the root
        type(in, "+3");
        in.on_key(key(Key::kRight));
        type(in, "^2");
        check_text(in, "sqrt(((1)/(2))+3)^(2)", "a fraction in a root, then a power of it");
        in.set_text("(9)");
        in.on_key(key(Key::kHome));
        type(in, "sqrt4");
        check_text(in, "sqrt(49)", "a name typed before parens becomes a root, cursor inside");
        in.set_text("sqrt((1)/(2))");
        for (int i = 0; i < 8; ++i) {
            in.on_key(key(Key::kLeft));  // through the root's 7 characters, and out
        }
        in.on_key(key(Key::kLeft));
        type(in, "3");
        check_text(in, "3sqrt((1)/(2))", "a root's own paren is not a fraction's");
    }
    // Off by default: '^' is just a character (notes, file names).
    {
        ui::InputLine in;
        type(in, "x^2+1");
        check_text(in, "x^2+1", "plain line: no boxes");
    }

    std::printf("test_input_line: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
