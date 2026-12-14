#pragma once

#include <cstddef>
#include <cstdint>

// QSPI PSRAM on the RP2350's own memory bus (XIP chip select 1, GPIO47) —
// the 8 MB chip some RP2350B boards carry beside their flash. Not the
// PicoCalc's PSRAM (platform/psram.hpp), which sits on a PIO SPI link and
// is reached a call at a time. This one is memory-mapped and cached, so
// it holds ordinary C++ data.
//
// Optional: everything that uses it checks size() first, and a board
// without it (a Pico 2, whose RP2350A has no GPIO47) runs as before.

namespace platform::xip_psram {

// Detect and enable the chip. Returns its size, 0 when there is none, and
// is a no-op on the RP2350A. Once, at boot, before core 1 starts: it
// briefly takes the QSPI bus away from flash.
std::size_t init();

// The memory-mapped region (cached), and its size; nullptr / 0 when absent.
std::uint8_t* base();
std::size_t size();

}  // namespace platform::xip_psram
