#pragma once

#include <cstddef>

namespace apps {

// Put external QSPI PSRAM to work, if the board has it (platform/xip_psram.hpp):
//
//   * the Python heap moves out to it, so the 96 KB of internal SRAM it
//     held becomes the CAS's fast workspace (4x the 22 KB it shares now);
//   * a CAS operation too big even for that is retried in the rest of
//     the PSRAM (7.75 MB of an 8 MB chip);
//   * answers up to 4 KB long are kept for display.
//
// Without PSRAM it changes nothing. Once, at boot, before core 1 starts
// and before anything runs Python. Returns the PSRAM size (0: none).
std::size_t use_extra_memory();

}  // namespace apps
