#pragma once

#include <cstdint>

namespace render {

// Font metrics needed to size a layout tree, decoupled from gfx so the
// builder is host-testable without the framebuffer.
struct Metrics {
    int char_w;
    int char_h;
};

enum class NodeType : uint8_t {
    kText,
    kHBox,
    kFraction,
    kSuperscript,
    kParen,
    kRadical,  // paren.child under a root sign and bar
};

// Single fixed-size node (pool-friendly). Fields are interpreted by
// type. An HBox's child list is a separate pool allocation of exactly its
// length: inline, a 32-slot array made every node ~140 B on the board
// (264 B on a 64-bit host), so the 8 KB pool held ~58 nodes and a
// polynomial like x^5-8x^4+28x^3-56x^2+64x-32 ran it dry (HW 2026-12-06).
struct LayoutNode {
    static constexpr int kMaxText = 28;
    static constexpr int kMaxChildren = 32;  // children per HBox

    NodeType type;
    int width = 0;
    int height = 0;
    int baseline = 0;  // Pixels from node top down to the math baseline

    union {
        struct {
            char text[kMaxText];
        } t;
        struct {
            LayoutNode** items;  // `count` entries, pool-allocated
            int count;
        } h;
        struct {
            LayoutNode* a;  // Fraction numerator / superscript base
            LayoutNode* b;  // Fraction denominator / superscript exponent
        } bin;
        struct {
            LayoutNode* child;
        } paren;
    };

    LayoutNode() : type(NodeType::kText) { t.text[0] = 0; }
};

}  // namespace render
