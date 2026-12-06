// Graph state persistence (graph_persist.cpp) against the host's POSIX
// storage: the PCG6 (7-slot) -> PCG7 (15-slot) migration must carry every
// field over, PCG7 must round-trip exactly, and a damaged file must be
// refused without disturbing the live state.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "graph/graph_state.hpp"
#include "platform/storage.hpp"

using graph::GraphState;
using graph::GraphStateLayout;
using graph::kFunctionSlots;
using graph::kFunctionSlotsV6;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what);
    }
}

constexpr const char* kPath = "/picocalc/graphstate.dat";

// Big (~9.5 KB each): static, not on the stack.
struct V6Image {
    char magic[4];
    uint32_t size;
    GraphStateLayout<kFunctionSlotsV6> st;
};
V6Image g_v6;
GraphState g_a;
GraphState g_b;
GraphState g_fresh;

void test_migrate_v6(platform::Storage& fs) {
    std::memcpy(g_v6.magic, "PCG6", 4);
    g_v6.size = sizeof(g_v6.st);
    auto& o = g_v6.st;
    o.mode = graph::Mode::kPolar;
    for (int i = 0; i < kFunctionSlotsV6; ++i) {
        std::snprintf(o.y.expr[i], sizeof(o.y.expr[i]), "x^%d+%d", i, i);
        o.y.enabled[i] = (i % 2) == 0;
        o.shade_mode[i] = static_cast<uint8_t>(i % 3);
    }
    std::snprintf(o.param.x_expr[2], sizeof(o.param.x_expr[2]), "cos(t)");
    o.param.enabled[2] = true;
    std::snprintf(o.polar.expr[1], sizeof(o.polar.expr[1]), "2*sin(theta)");
    std::snprintf(o.seq.expr[0], sizeof(o.seq.expr[0]), "u(n-1)*2");
    o.seq.seed1[0] = 3.5;
    o.window.x_min = -3.25;
    o.window.y_max = 7.5;
    o.t_step = 0.125;
    o.theta_max = 9.0;
    o.n_max = 42;
    o.seq_style = 1;
    o.reserved_4d[3] = 77;
    o.angle = math::AngleMode::kDegrees;
    o.fix_digits = 5;
    o.number = math::NumberMode::kRectangular;
    o.axis_labels = false;
    o.stat_plots[2].enabled = true;
    o.stat_plots[2].bin_width = 1.5;
    check(fs.write_file(kPath, reinterpret_cast<const uint8_t*>(&g_v6), sizeof(g_v6)),
          "write a PCG6 image");

    check(g_a.load(fs), "a PCG6 image loads (migrated)");
    check(g_a.mode == graph::Mode::kPolar, "mode carried");
    bool ys = true;
    for (int i = 0; i < kFunctionSlotsV6; ++i) {
        char want[32];
        std::snprintf(want, sizeof(want), "x^%d+%d", i, i);
        ys = ys && std::strcmp(g_a.y.expr[i], want) == 0 && g_a.y.enabled[i] == ((i % 2) == 0) &&
             g_a.shade_mode[i] == i % 3;
    }
    check(ys, "Y1-Y7, their enables and shading carried");
    bool empty = true;
    for (int i = kFunctionSlotsV6; i < kFunctionSlots; ++i) {
        empty = empty && g_a.y.expr[i][0] == 0 && !g_a.y.enabled[i] && g_a.shade_mode[i] == 0;
    }
    check(empty, "Y8-Y15 start empty");
    check(std::strcmp(g_a.param.x_expr[2], "cos(t)") == 0 && g_a.param.enabled[2],
          "parametric carried");
    check(std::strcmp(g_a.polar.expr[1], "2*sin(theta)") == 0, "polar carried");
    check(std::strcmp(g_a.seq.expr[0], "u(n-1)*2") == 0 && g_a.seq.seed1[0] == 3.5,
          "sequence carried");
    check(g_a.window.x_min == -3.25 && g_a.window.y_max == 7.5, "window carried");
    check(g_a.t_step == 0.125 && g_a.theta_max == 9.0 && g_a.n_max == 42 && g_a.seq_style == 1,
          "ranges carried");
    check(g_a.reserved_4d[3] == 77, "reserved bytes carried");
    check(g_a.angle == math::AngleMode::kDegrees && g_a.fix_digits == 5 &&
              g_a.number == math::NumberMode::kRectangular && !g_a.axis_labels,
          "mode row carried");
    check(g_a.stat_plots[2].enabled && g_a.stat_plots[2].bin_width == 1.5, "stat plots carried");

    char magic[4] = {};
    fs.read_file_range(kPath, 0, reinterpret_cast<uint8_t*>(magic), sizeof(magic));
    check(std::memcmp(magic, "PCG7", 4) == 0, "the file is rewritten as PCG7");
    check(fs.file_size(kPath) == static_cast<long>(8 + sizeof(GraphState)), "at the PCG7 size");
}

void test_round_trip(platform::Storage& fs) {
    std::snprintf(g_a.y.expr[14], sizeof(g_a.y.expr[14]), "sin(x)/15");
    g_a.y.enabled[14] = true;
    check(g_a.save(fs), "PCG7 saves");
    check(g_b.load(fs), "PCG7 loads");
    check(std::memcmp(&g_a, &g_b, sizeof(GraphState)) == 0, "PCG7 round-trips exactly, Y15 too");
}

void test_truncated_refused(platform::Storage& fs) {
    const uint32_t size = sizeof(GraphState);
    fs.write_file(kPath, reinterpret_cast<const uint8_t*>("PCG7"), 4);
    fs.append_file(kPath, reinterpret_cast<const uint8_t*>(&size), sizeof(size));
    fs.append_file(kPath, reinterpret_cast<const uint8_t*>(&g_a), 100);
    check(!g_fresh.load(fs), "a truncated PCG7 file is refused");
    static GraphState defaults;
    check(std::memcmp(&g_fresh, &defaults, sizeof(GraphState)) == 0, "and leaves defaults");
}

}  // namespace

int main() {
    // A throwaway card root, so the test never touches ~/.picocalc.
    char root[] = "/tmp/graphite_persist_XXXXXX";
    if (mkdtemp(root) == nullptr || setenv("PICOCALC_HOME", root, 1) != 0) {
        std::printf("FAIL: temp dir\n");
        return 1;
    }
    auto& fs = platform::storage();
    check(fs.init(), "storage init");
    fs.ensure_dir("/picocalc");

    test_migrate_v6(fs);
    test_round_trip(fs);
    test_truncated_refused(fs);

    std::remove((std::string(root) + kPath).c_str());
    std::remove((std::string(root) + "/picocalc").c_str());
    std::remove(root);
    std::printf("test_graph_persist: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
