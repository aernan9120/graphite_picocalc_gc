#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>

#include "platform/io_scratch.hpp"
#include "platform/storage.hpp"
#include "math/lists.hpp"
#include "math/named_lists.hpp"
#include "graph/graph_state.hpp"

namespace graph {

namespace {

constexpr const char* kPath = "/picocalc/graphstate.dat";

// Bump when the GraphState layout changes ("PCG8", ...): old images
// then fail to load and callers fall back to defaults/migration.
// PCG3 (2026-07-18): + axis_labels. PCG4 (2026-07-19): + stat_plots.
// PCG5 (2026-07-20): + number (Phase 4C NumberMode).
// PCG6 (2026-07-26): + sequence mode (SeqFunctions, n range, style)
// and the reserved Batch 4 shading fields (one reset, not two — D38).
// PCG7 (2026-12-06): Y= slots 7 -> 15 (Pico 2). PCG6 files are
// migrated, not reset (migrate_v6 below). The Pico 1 keeps 7 slots, so
// its layout *is* PCG6 and it goes on writing that magic: its files stay
// readable by older firmware, and a Pico 2 migrates them.
constexpr char kMagicV6[4] = {'P', 'C', 'G', '6'};
constexpr char kMagicV7[4] = {'P', 'C', 'G', '7'};
constexpr bool kIsV6Layout = kFunctionSlots == kFunctionSlotsV6;
constexpr const char* kMagic = kIsV6Layout ? kMagicV6 : kMagicV7;

struct Header {
    char magic[4] = {};
    uint32_t size = 0;
};

using GraphStateV6 = GraphStateLayout<kFunctionSlotsV6>;

// The PCG6 file: header + the 7-slot state, written in one piece.
struct ImageV6 {
    Header header;
    GraphStateV6 state;
};

static_assert(std::is_trivially_copyable_v<GraphState>, "raw image dump requires POD state");
static_assert(std::is_trivially_copyable_v<GraphStateV6>, "raw image dump requires POD state");
// The PCG6 layout is frozen: if this fires, a field was added to
// GraphStateLayout, which needs a new magic and its own migration.
static_assert(sizeof(GraphStateV6) == 7488, "PCG6 layout changed");

// Only the legacy image is staged through the shared one-shot I/O region
// (7.5 KB). The current state (~9.5 KB with 15 slots) is written and read
// in place instead, so it no longer has to fit there.
static_assert(sizeof(ImageV6) <= platform::kIoScratchBytes,
              "PCG6 image must fit the shared I/O scratch region");

// PCG6 -> current: every field carries over; Y= slots 8-15 start empty.
void migrate_v6(const GraphStateV6& o, GraphState& n) {
    n.mode = o.mode;
    for (int i = 0; i < kFunctionSlotsV6; ++i) {
        std::memcpy(n.y.expr[i], o.y.expr[i], sizeof(n.y.expr[i]));
        n.y.enabled[i] = o.y.enabled[i];
        n.shade_mode[i] = o.shade_mode[i];
    }
    n.param = o.param;
    n.polar = o.polar;
    n.seq = o.seq;
    n.window = o.window;
    n.t_min = o.t_min;
    n.t_max = o.t_max;
    n.t_step = o.t_step;
    n.theta_min = o.theta_min;
    n.theta_max = o.theta_max;
    n.theta_step = o.theta_step;
    n.n_min = o.n_min;
    n.n_max = o.n_max;
    n.plot_start = o.plot_start;
    n.plot_step = o.plot_step;
    n.seq_style = o.seq_style;
    std::memcpy(n.reserved_4d, o.reserved_4d, sizeof(n.reserved_4d));
    n.table = o.table;
    n.angle = o.angle;
    n.display = o.display;
    n.fix_digits = o.fix_digits;
    n.number = o.number;
    n.axis_labels = o.axis_labels;
    for (int i = 0; i < kStatPlotSlots; ++i) {
        n.stat_plots[i] = o.stat_plots[i];
    }
}

bool validate_state(GraphState& s) {
    const auto mode_v = static_cast<int>(s.mode);
    const auto angle_v = static_cast<int>(s.angle);
    const auto disp_v = static_cast<int>(s.display);
    const auto num_v = static_cast<int>(s.number);
    if (mode_v < 0 || mode_v > static_cast<int>(Mode::kSeq) || angle_v < 0 ||
        angle_v > static_cast<int>(math::AngleMode::kDegrees) || disp_v < 0 ||
        disp_v > static_cast<int>(math::DisplayMode::kEng) || num_v < 0 ||
        num_v > static_cast<int>(math::NumberMode::kPolar)) {
        return false;
    }
    const auto& w = s.window;
    if (!std::isfinite(w.x_min) || !std::isfinite(w.x_max) || !(w.x_min < w.x_max) ||
        !std::isfinite(w.y_min) || !std::isfinite(w.y_max) || !(w.y_min < w.y_max) ||
        !std::isfinite(w.x_scl) || !(w.x_scl > 0) || !std::isfinite(w.y_scl) || !(w.y_scl > 0)) {
        return false;
    }
    if (!std::isfinite(s.t_step) || !(s.t_step > 0) || !std::isfinite(s.theta_step) ||
        !(s.theta_step > 0) || !std::isfinite(s.plot_step) || !(s.plot_step > 0)) {
        return false;
    }
    if (s.seq_style > 1) {
        s.seq_style = 0;
    }
    if (s.fix_digits < 0 || s.fix_digits > 9) {
        s.fix_digits = 2;
    }
    for (uint8_t& sm : s.shade_mode) {
        if (sm > 2) {
            sm = 0;
        }
    }
    constexpr int kMaxListRef = math::kNamedRefBase + math::NamedLists::kMax;
    for (StatPlotConfig& sp : s.stat_plots) {
        if (static_cast<int>(sp.type) >= kStatPlotTypeCount) {
            sp.type = StatPlotType::kScatter;
            sp.enabled = false;
        }
        if (sp.mark > 2) {
            sp.mark = 0;
        }
        if (sp.x_list >= kMaxListRef) {
            sp.x_list = 0;
        }
        if (sp.y_list >= kMaxListRef) {
            sp.y_list = 1;
        }
    }
    for (auto& expr : s.y.expr) {
        expr[config::kMaxExprLen - 1] = 0;
    }
    for (int i = 0; i < kParametricSlots; ++i) {
        s.param.x_expr[i][config::kMaxExprLen - 1] = 0;
        s.param.y_expr[i][config::kMaxExprLen - 1] = 0;
    }
    for (auto& expr : s.polar.expr) {
        expr[config::kMaxExprLen - 1] = 0;
    }
    for (auto& expr : s.seq.expr) {
        expr[config::kMaxExprLen - 1] = 0;
    }
    uint8_t& radicals = s.reserved_4d[GraphState::kFactorRadicalsByte];
    if (radicals > 1) {
        radicals = 0;
    }
    return true;
}

}  // namespace

bool GraphState::save(platform::Storage& storage) const {
    if (!storage.mounted()) {
        return false;
    }
    Header h;
    std::memcpy(h.magic, kMagic, sizeof(h.magic));
    h.size = sizeof(GraphState);
    return storage.write_file(kPath, reinterpret_cast<const uint8_t*>(&h), sizeof(h)) &&
           storage.append_file(kPath, reinterpret_cast<const uint8_t*>(this), sizeof(GraphState));
}

bool GraphState::load(platform::Storage& storage) {
    if (!storage.mounted()) {
        return false;
    }
    Header h;
    if (storage.read_file_range(kPath, 0, reinterpret_cast<uint8_t*>(&h), sizeof(h)) !=
        static_cast<int>(sizeof(h))) {
        return false;
    }

    if (std::memcmp(h.magic, kMagic, sizeof(h.magic)) == 0 && h.size == sizeof(GraphState) &&
        storage.file_size(kPath) == static_cast<long>(sizeof(h) + sizeof(GraphState))) {
        const int n = storage.read_file_range(kPath, sizeof(h), reinterpret_cast<uint8_t*>(this),
                                              sizeof(GraphState));
        if (n == static_cast<int>(sizeof(GraphState)) && validate_state(*this)) {
            return true;
        }
        // Read failed part-way, or the contents are nonsense (upstream's
        // validate_state): back to defaults, built in place (a
        // GraphState{} temporary would be ~9.5 KB on a 4 KB stack).
        this->~GraphState();
        new (this) GraphState();
        return false;
    }

    if (!kIsV6Layout && std::memcmp(h.magic, kMagicV6, sizeof(kMagicV6)) == 0 &&
        h.size == sizeof(GraphStateV6)) {
        auto& img = *reinterpret_cast<ImageV6*>(platform::io_scratch());
        const int n = storage.read_file(kPath, reinterpret_cast<uint8_t*>(&img), sizeof(img));
        if (n != static_cast<int>(sizeof(img))) {
            return false;
        }
        migrate_v6(img.state, *this);
        if (!validate_state(*this)) {
            this->~GraphState();
            new (this) GraphState();
            return false;
        }
        save(storage);  // rewrite as PCG7 so this runs once
        return true;
    }
    return false;
}

}  // namespace graph
