// InputLine's MathPrint exponent boxes (2026-12-06): the key handling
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
const Font& small_font() {
    static const uint8_t kData[2] = {5, 8};
    static const Font font(kData);
    return font;
}
void Framebuffer::fill_rect(int, int, int, int, Color) {}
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
    // Off by default: '^' is just a character (notes, file names).
    {
        ui::InputLine in;
        type(in, "x^2+1");
        check_text(in, "x^2+1", "plain line: no boxes");
    }

    std::printf("test_input_line: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
