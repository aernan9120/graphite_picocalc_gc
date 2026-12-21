#pragma once

#include <cstddef>
#include <cstdint>

#include "platform/display.hpp"
#include "ui/input_line.hpp"
#include "ui/screen.hpp"

namespace apps {

// Shared machinery for the per-mode function editors (Y=, parametric,
// polar): a list of expression fields with enable checkboxes, inline
// InputLine editing, and dirty-band row invalidation. Subclasses define
// what a field is (task 2.5 extraction; the Y= editor's behavior is the
// reference).
//
// Keys: UP/DOWN select (the list scrolls when it is taller than the
// screen); ENTER/F1 edit (ENTER commits, ESC cancels);
// F2 toggles enable; F3 clears; F4 pushes the graph screen; ESC pops.
//
// Same contract as the list editor: refresh_valid() from
// on_activate()/on_key, render() only draws. field_valid() compiles the
// expression, and render() runs once per 16-px strip on the Pico 1 —
// calling it from there cost ~140 compiles a frame and, far worse, put
// Engine::compile's stack frame under the renderer, which overran core 0
// into core 1's stack and hung the machine (D47).
class SlotEditorScreen : public ui::Screen {
public:
    void on_activate() override;
    bool on_key(const platform::KeyEvent& ev) override;
    void render(gfx::Framebuffer& fb) override;
    const char* status_title(char* /*buf*/, std::size_t /*cap*/) const override { return title(); }

protected:
    SlotEditorScreen(int field_count, int row_h) : field_count_(field_count), row_h_(row_h) {
        track_dirty();
    }

    // ---- Per-mode hooks ----
    virtual const char* title() const = 0;
    // Write field i's label (e.g. "Y1=") into buf.
    virtual void field_label(int i, char* buf, size_t buf_len) const = 0;
    virtual platform::Color field_label_color(int i) const = 0;
    virtual const char* field_text(int i) const = 0;
    // Commit edited text (handles auto-enable + persistence).
    virtual void set_field_text(int i, const char* s) = 0;
    virtual void toggle_field(int i) = 0;  // F2 (handles persistence)
    virtual void clear_field(int i) = 0;   // F3 (handles persistence)
    virtual bool field_checked(int i) const = 0;
    virtual bool field_has_checkbox(int /*i*/) const { return true; }
    // Whether field i's text is a valid expression (drawn white; invalid
    // → red). Default: compiles under the plain engine. The sequence
    // editor overrides this — recursive refs like u(n-1) are valid
    // sequence definitions the plain engine rejects.
    virtual bool field_valid(int i, const char* text) const;
    // Label column width in characters (expr text starts after it).
    virtual int label_width_chars() const { return 4; }
    // Called after a commit; may move selection / re-enter editing
    // (parametric auto-focuses the paired field here).
    virtual void after_commit(int /*i*/) {}
    // Unhandled non-editing keys reach the subclass (the Y= editor's
    // shade-style cycle, 4D.11). Return true when consumed.
    virtual bool field_key(int /*i*/, const platform::KeyEvent& /*ev*/) { return false; }
    // Optional one-char marker drawn left of the checkbox (shade style).
    virtual char field_marker(int /*i*/) const { return 0; }
    // Softkey bar text (Y= appends its shade key).
    virtual const char* softkey_text() const { return "ENTER:EDIT SPC:SEL DEL:CLR F5:GRPH"; }

    void invalidate_row(int i);
    // Rows that fit, from top_, between the status bar and the softkey bar;
    // longer lists (Y= has 15 slots) scroll to keep the selection in view.
    int visible_rows() const { return rows_from(top_); }
    void begin_edit();
    // Re-run field_valid() over every field and cache the answers.
    // Whole-table rather than per-row: the sequence editor's commit and
    // clear rewrite paired seed rows, so the touched index is not the
    // only one that can change. At <= kMaxFields compiles, off the
    // render path, precision is not worth a stale bit.
    void refresh_valid();

    int selected_ = 0;
    bool editing_ = false;
    ui::InputLine input_{true};  // math entry: MathPrint exponent boxes

private:
    void commit_edit();
    bool handle_key(const platform::KeyEvent& ev);
    // Move top_ so selected_ is on screen; repaints everything if it moved.
    void scroll_to_selected();
    int row_y(int i) const;
    int rows_from(int top) const;
    int row_h(int i) const { return i < kMaxFields ? heights_[i] : row_h_; }
    // Re-measure every row (one holding a stacked fraction is taller than
    // row_h_); repaints everything if any changed.
    void update_heights();

    // Widest editor today is the parametric one at 2 * kParametricSlots
    // = 12; valid_mask_ is one bit per field.
    static constexpr int kMaxFields = 16;

    bool cached_valid(int i) const { return (valid_mask_ & (1U << i)) != 0; }

    int field_count_;
    int row_h_;
    int top_ = 0;  // first visible field
    uint16_t heights_[kMaxFields] = {};
    uint8_t text_dy_[kMaxFields] = {};  // the line's drop within its row
    uint16_t valid_mask_ = 0;
};

}  // namespace apps
