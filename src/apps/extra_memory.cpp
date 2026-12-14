#include "apps/extra_memory.hpp"

#include <cstdint>

#include "apps/home_screen.hpp"
#include "config.hpp"
#include "math/cas/cas_eval.hpp"
#include "platform/xip_psram.hpp"
#include "scripting/micropython_embed.hpp"

namespace apps {

namespace {
// Where things live in the PSRAM.
constexpr std::size_t kPythonAt = 0;
constexpr std::size_t kAnswersAt = 128 * 1024;  // two answer buffers
constexpr std::size_t kAnswerBytes = 4 * 1024;
constexpr std::size_t kCasAt = 256 * 1024;  // the CAS has the rest of the chip
// Smaller chips exist (1 MB); below this the layout does not fit.
constexpr std::size_t kMinPsram = 1024 * 1024;
static_assert(kPythonAt + config::kPythonHeapSize <= kAnswersAt, "Python heap overlaps answers");
static_assert(kAnswersAt + 2 * kAnswerBytes <= kCasAt, "answers overlap the CAS area");
}  // namespace

std::size_t use_extra_memory() {
    const std::size_t size = platform::xip_psram::init();
    std::uint8_t* const psram = platform::xip_psram::base();
    if (psram == nullptr || size < kMinPsram) {
        return 0;
    }

    std::uint8_t* fast = nullptr;
    std::size_t fast_bytes = 0;
    if (!scripting::python().move_heap(psram + kPythonAt, config::kPythonHeapSize, &fast,
                                       &fast_bytes)) {
        fast = nullptr;  // Python already ran: keep its SRAM, CAS keeps scratch
        fast_bytes = 0;
    }

    home_screen().set_long_results(reinterpret_cast<char*>(psram + kAnswersAt),
                                   reinterpret_cast<char*>(psram + kAnswersAt + kAnswerBytes),
                                   kAnswerBytes);

    math::cas::set_memory(fast, fast_bytes, psram + kCasAt, size - kCasAt);
    return size;
}

}  // namespace apps
