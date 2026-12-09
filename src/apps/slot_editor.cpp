#include "apps/slot_editor.hpp"

#include <cstring>

#include "gfx/font.hpp"
#include "ui/chrome.hpp"
#include "ui/screen_manager.hpp"
#include "math/engine.hpp"
#include "apps/graph_screen.hpp"
#include "apps/mode_screen.hpp"
#include "apps/nav.hpp"
#include "apps/window_screen.hpp"

namespace apps {

namespace {
constexpr int kStatusH = 16;
constexpr int kTopY = 24;

// A row whose expression doesn't compile is drawn red instead of being
// silently skipped at plot time (HW feedback 2026-07-18). Same engine
// compile the recompute path uses; empty rows are fine.
bool field_compiles(const char* text) {
    if (text == nullptr || text[0] == 0) {
        return true;
    }
    // Syntax validity only — a stale complex value in the sweep
    // variable must not flag a valid expression red (4D.15).
    void* h = math::engine().compile(text, math::Engine::kNoComplexCheck);
    if (h == nullptr) {
        return false;
    }
    math::engine().free_compiled(h);
    return true;
}
}  // namespace

bool SlotEditorScreen::field_valid(int /*i*/, const char* text) const {
    return field_compiles(text);
}

void SlotEditorScreen::refresh_valid() {
    const int n = field_count_ < kMaxFields ? field_count_ : kMaxFields;
    uint16_t mask = 0;
    for (int i = 0; i < n; ++i) {
        if (field_valid(i, field_text(i))) {
            mask = static_cast<uint16_t>(mask | (1U << i));
        }
    }
    valid_mask_ = mask;
}

void SlotEditorScreen::on_activate() {
    editing_ = false;
    // Fields can change while this screen is off the stack; activate()
    // runs on every push/pop/replace that surfaces it.
    refresh_valid();
    update_heights();
    scroll_to_selected();
}

// Softkey bar height; rows end above it.
constexpr int kSoftkeyH = 20;

int SlotEditorScreen::rows_from(int top) const {
    // +2: a row's selection band starts 2 px above its text.
    int room = platform::kScreenH - kSoftkeyH - kTopY + 2;
    int rows = 0;
    while (top + rows < field_count_ && row_h(top + rows) <= room) {
        room -= row_h(top + rows);
        ++rows;
    }
    return rows > 0 ? rows : 1;
}

int SlotEditorScreen::row_y(int i) const {
    int y = kTopY;
    for (int k = top_; k < i; ++k) {
        y += row_h(k);
    }
    return y;
}

void SlotEditorScreen::update_heights() {
    const auto& font = gfx::main_font();
    bool changed = false;
    for (int i = 0; i < field_count_ && i < kMaxFields; ++i) {
        const bool edited = editing_ && i == selected_;
        const ui::MathExtent e = edited
                                     ? input_.measure(font)
                                     : ui::measure_math_text(font, field_text(i), -1, true);
        const int need = e.bot - e.top + 6;
        const auto h = static_cast<uint16_t>(need > row_h_ ? need : row_h_);
        const auto dy = static_cast<uint8_t>(e.top < 0 ? -e.top : 0);
        changed = changed || h != heights_[i] || dy != text_dy_[i];
        heights_[i] = h;
        text_dy_[i] = dy;
    }
    if (changed) {
        invalidate_all();
    }
}

// Row i's band for partial redraw, including the selection fill that
// starts 2 px above the row text. Off-screen rows have nothing to redraw.
void SlotEditorScreen::invalidate_row(int i) {
    if (i < top_ || i >= top_ + visible_rows()) {
        return;
    }
    invalidate(row_y(i) - 2, row_y(i) + row_h(i) - 2);
}

void SlotEditorScreen::scroll_to_selected() {
    int top = selected_ < top_ ? selected_ : top_;
    while (selected_ >= top + rows_from(top)) {
        ++top;
    }
    // Rows that shrank must not leave blank space below the last one.
    while (top > 0 && top - 1 + rows_from(top - 1) >= field_count_) {
        --top;
    }
    if (top != top_) {
        top_ = top;
        invalidate_all();  // every visible row moved
    }
}

void SlotEditorScreen::begin_edit() {
    editing_ = true;
    input_.set_text(field_text(selected_));
}

void SlotEditorScreen::commit_edit() {
    set_field_text(selected_, input_.text());
    editing_ = false;
    refresh_valid();
}

bool SlotEditorScreen::on_key(const platform::KeyEvent& ev) {
    const bool handled = handle_key(ev);
    // Selection can move from the base keys or from a subclass hook
    // (parametric's after_commit focuses the paired row).
    update_heights();
    scroll_to_selected();
    return handled;
}

bool SlotEditorScreen::handle_key(const platform::KeyEvent& ev) {
    using platform::Key;
    if (!ev.pressed) {
        return false;
    }

    if (editing_) {
        if (ev.key == Key::kEnter) {
            const int committed = selected_;
            commit_edit();
            invalidate_row(committed);
            after_commit(committed);
            return true;
        }
        if (ev.key == Key::kEscape) {
            editing_ = false;
            invalidate_row(selected_);
            return true;
        }
        if (input_.on_key(ev)) {
            invalidate_row(selected_);
            return true;
        }
        return false;
    }

    switch (ev.key) {
        case Key::kUp:
            if (selected_ > 0) {
                invalidate_row(selected_);
                --selected_;
                invalidate_row(selected_);
            }
            return true;
        case Key::kDown:
            if (selected_ < field_count_ - 1) {
                invalidate_row(selected_);
                ++selected_;
                invalidate_row(selected_);
            }
            return true;
        // 2026-07-18 remap: row ops move to non-F keys (ENTER edit,
        // SPACE toggle, DEL clear) so F2-F5 can follow the global
        // scheme. F1 (the global "editor" key) is swallowed — we're
        // already here.
        case Key::kEnter:
            begin_edit();
            invalidate_row(selected_);
            return true;
        case Key::kSpace:
            toggle_field(selected_);
            refresh_valid();
            invalidate_row(selected_);
            return true;
        case Key::kDel:
            clear_field(selected_);
            refresh_valid();
            invalidate_row(selected_);
            return true;
        case Key::kF1:
            return true;
        case Key::kF2:
            ui::screen_manager().push(&window_screen());
            return true;
        case Key::kF3:
            ui::screen_manager().push(&mode_screen());
            return true;
        case Key::kF4:
            goto_graph_trace();
            return true;
        case Key::kF5:
            // Toggle-style jump: popping back when the graph is right
            // beneath keeps repeated editor<->graph hops from stacking.
            ui::screen_manager().switch_to(&graph_screen());
            return true;
        case Key::kEscape:
            ui::screen_manager().pop();
            return true;
        default:
            if (field_key(selected_, ev)) {
                refresh_valid();
                invalidate_row(selected_);
                return true;
            }
            return false;
    }
}

void SlotEditorScreen::render(gfx::Framebuffer& fb) {
    using namespace platform::colors;
    const auto& font = gfx::main_font();

    fb.clear(kBlack);
    // The shared bar, not a local copy of its first two lines. Five files
    // had grown that copy and every one of them silently dropped D26's
    // SD/PSRAM health indicators (#62) -- so a failing card was invisible
    // on exactly the screens a user might be sitting on.
    ui::draw_status_bar(fb, title());

    const int vis = visible_rows();
    for (int i = top_; i < top_ + vis && i < field_count_; ++i) {
        const int row = row_y(i);
        const int y = row + (i < kMaxFields ? text_dy_[i] : 0);
        const bool sel = (i == selected_);
        if (sel) {
            fb.fill_rect(0, row - 2, platform::kScreenW, row_h(i),
                         platform::Color::from_rgb(0, 0, 60));
        }

        char label[12];  // "u(nMin)=" needs 9 (4D.8)
        field_label(i, label, sizeof(label));
        font.draw_string(fb, 4, y, label, field_label_color(i));

        const int expr_x = 4 + label_width_chars() * font.width();
        if (sel && editing_) {
            input_.render(fb, expr_x, y, platform::kScreenW - expr_x - 20, font, true);
        } else {
            const char* text = field_text(i);
            const platform::Color color = cached_valid(i) ? kWhite : kRed;
            // Drawn as math entry shows it (raised exponents), clipped to
            // the space left of the enable checkbox — long expressions
            // (stored regression models) ran beneath it (HW 2026-07-19).
            // A clipped one ends in an ellipsis glyph.
            const int avail = platform::kScreenW - 20 - expr_x;
            const int text_w = avail - font.width();
            if (ui::draw_math_text(fb, expr_x, y, text_w, font, text, -1, true, color, nullptr)) {
                font.draw_char(fb, expr_x + text_w, y, gfx::kGlyphEllipsis, color);
            }
        }

        // Enable checkbox at the right edge; shade marker beside it.
        if (field_has_checkbox(i)) {
            const int box_x = platform::kScreenW - 16;
            fb.draw_rect(box_x, y, 12, 12, kGrayLine);
            if (field_checked(i)) {
                fb.fill_rect(box_x + 3, y + 3, 6, 6, kGreen);
            }
            const char marker = field_marker(i);
            if (marker != 0) {
                font.draw_char(fb, box_x - font.width() - 2, y, marker, field_label_color(i));
            }
        }
    }

    // Scroll position: a thin bar on the right edge, only when the list
    // is taller than the screen.
    if (field_count_ > vis) {
        const int track_top = kTopY - 2;
        const int track_h = row_y(top_ + vis) - kTopY;
        const int thumb_h = track_h * vis / field_count_;
        const int thumb_y = track_top + track_h * top_ / field_count_;
        const auto track = platform::Color::from_rgb(40, 40, 40);
        fb.fill_rect(platform::kScreenW - 2, track_top, 2, track_h, track);
        fb.fill_rect(platform::kScreenW - 2, thumb_y, 2, thumb_h, kGrayLine);
    }

    // Softkey bar
    const int sk = platform::kScreenH - kSoftkeyH;
    fb.fill_rect(0, sk, platform::kScreenW, kSoftkeyH, platform::Color::from_rgb(30, 30, 30));
    font.draw_string(fb, 2, sk + 4, softkey_text(), kGrayLine);
}

}  // namespace apps
