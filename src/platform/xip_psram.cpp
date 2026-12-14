#include "platform/xip_psram.hpp"

#include "hardware/clocks.h"
#include "hardware/structs/io_bank0.h"
#include "hardware/structs/pads_bank0.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/sysinfo.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

// Bring-up follows MicroPython's ports/rp2/rp2_psram.c (MIT, Phil Howard,
// Mike Bell, Kirk D. Benell), itself the APS6404 sequence most RP2350 PSRAM
// boards use. Differences: the timing is worked out before the bus is
// touched, so nothing in flash runs while direct mode holds it; the pin is
// set by register, as this firmware is built for the RP2350A, where the SDK
// does not count GPIO47; and the chip is tested before anything trusts it.

namespace platform::xip_psram {

namespace {

constexpr unsigned kCsPin = 47;
constexpr std::uint32_t kWindow = 0x11000000;          // cached, chip select 1
constexpr std::uint32_t kWindowUncached = 0x15000000;  // the same bytes, no cache

std::size_t g_size = 0;

struct Timing {
    std::uint32_t m1_timing;
};

void wait_idle() {
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) {
    }
}

// Reads the chip's ID over direct mode. Returns its size, or 0 when no
// APS6404-family chip answered. RAM-resident: flash is unreachable while
// direct mode is on.
std::size_t __no_inline_not_in_flash_func(detect)() {
    qmi_hw->direct_csr = 30 << QMI_DIRECT_CSR_CLKDIV_LSB | QMI_DIRECT_CSR_EN_BITS;
    wait_idle();

    // Leave QPI mode, in case something (a bootloader) already entered it.
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    qmi_hw->direct_tx = QMI_DIRECT_TX_OE_BITS |
                        QMI_DIRECT_TX_IWIDTH_VALUE_Q << QMI_DIRECT_TX_IWIDTH_LSB | 0xf5;
    wait_idle();
    (void)qmi_hw->direct_rx;
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;

    // Read ID (0x9F): byte 5 is known-good-die, byte 6 the density.
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    std::uint8_t kgd = 0;
    std::uint8_t eid = 0;
    for (int i = 0; i < 7; ++i) {
        qmi_hw->direct_tx = i == 0 ? 0x9f : 0xff;
        while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_TXEMPTY_BITS) == 0) {
        }
        wait_idle();
        const auto rx = static_cast<std::uint8_t>(qmi_hw->direct_rx);
        if (i == 5) {
            kgd = rx;
        } else if (i == 6) {
            eid = rx;
        }
    }
    qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS | QMI_DIRECT_CSR_EN_BITS);

    if (kgd != 0x5D) {
        return 0;
    }
    const unsigned density = eid >> 5;
    if (eid == 0x26 || density == 2) {
        return 8u << 20;
    }
    if (density == 1) {
        return 4u << 20;
    }
    if (density == 0) {
        return 2u << 20;
    }
    return 1u << 20;
}

// Puts the chip in QPI mode and maps it at kWindow. RAM-resident.
void __no_inline_not_in_flash_func(enable)(const Timing& t) {
    qmi_hw->direct_csr =
        10 << QMI_DIRECT_CSR_CLKDIV_LSB | QMI_DIRECT_CSR_EN_BITS | QMI_DIRECT_CSR_AUTO_CS1N_BITS;
    wait_idle();
    qmi_hw->direct_tx = QMI_DIRECT_TX_NOPUSH_BITS | 0x35;  // enter QPI
    wait_idle();

    qmi_hw->m[1].timing = t.m1_timing;
    qmi_hw->m[1].rfmt = QMI_M0_RFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_PREFIX_WIDTH_LSB |
                        QMI_M0_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_RFMT_ADDR_WIDTH_LSB |
                        QMI_M0_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_SUFFIX_WIDTH_LSB |
                        QMI_M0_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_RFMT_DUMMY_WIDTH_LSB |
                        QMI_M0_RFMT_DATA_WIDTH_VALUE_Q << QMI_M0_RFMT_DATA_WIDTH_LSB |
                        QMI_M0_RFMT_PREFIX_LEN_VALUE_8 << QMI_M0_RFMT_PREFIX_LEN_LSB |
                        6 << QMI_M0_RFMT_DUMMY_LEN_LSB;
    qmi_hw->m[1].rcmd = 0xEB;  // quad fast read
    qmi_hw->m[1].wfmt = QMI_M0_WFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_PREFIX_WIDTH_LSB |
                        QMI_M0_WFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_WFMT_ADDR_WIDTH_LSB |
                        QMI_M0_WFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_SUFFIX_WIDTH_LSB |
                        QMI_M0_WFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_WFMT_DUMMY_WIDTH_LSB |
                        QMI_M0_WFMT_DATA_WIDTH_VALUE_Q << QMI_M0_WFMT_DATA_WIDTH_LSB |
                        QMI_M0_WFMT_PREFIX_LEN_VALUE_8 << QMI_M0_WFMT_PREFIX_LEN_LSB;
    qmi_hw->m[1].wcmd = 0x38;  // quad write

    qmi_hw->direct_csr = 0;
    hw_set_bits(&xip_ctrl_hw->ctrl, XIP_CTRL_WRITABLE_M1_BITS);
}

// The APS6404's limits, for the current system clock (as MicroPython).
Timing timing_for(std::uint32_t clock_hz) {
    constexpr int kMaxPsramHz = 133000000;
    int divisor = static_cast<int>((clock_hz + kMaxPsramHz - 1) / kMaxPsramHz);
    if (divisor == 1 && clock_hz > 100000000) {
        divisor = 2;
    }
    int rxdelay = divisor;
    if (clock_hz / static_cast<std::uint32_t>(divisor) > 100000000) {
        rxdelay += 1;
    }
    const auto period_fs = static_cast<int>(1000000000000000LL / clock_hz);
    const int max_select = (125 * 1000000) / period_fs;  // <= 8 us, in 64-clock units
    const int min_deselect = (18 * 1000000 + (period_fs - 1)) / period_fs - (divisor + 1) / 2;
    Timing t{};
    t.m1_timing = 1u << QMI_M1_TIMING_COOLDOWN_LSB |
                  QMI_M1_TIMING_PAGEBREAK_VALUE_1024 << QMI_M1_TIMING_PAGEBREAK_LSB |
                  static_cast<std::uint32_t>(max_select) << QMI_M1_TIMING_MAX_SELECT_LSB |
                  static_cast<std::uint32_t>(min_deselect) << QMI_M1_TIMING_MIN_DESELECT_LSB |
                  static_cast<std::uint32_t>(rxdelay) << QMI_M1_TIMING_RXDELAY_LSB |
                  static_cast<std::uint32_t>(divisor) << QMI_M1_TIMING_CLKDIV_LSB;
    return t;
}

// Write a pattern through the uncached window and read it back, so the
// test reaches the chip rather than the cache: one word every 64 KB, plus
// the last word, each distinct, so a short or aliased chip fails too.
bool chip_works(std::size_t bytes) {
    auto* const mem = reinterpret_cast<volatile std::uint32_t*>(kWindowUncached);
    const std::size_t words = bytes / 4;
    const std::size_t step = (64 * 1024) / 4;
    auto pattern = [](std::size_t i) { return 0x9E3779B9u * static_cast<std::uint32_t>(i + 1); };
    for (std::size_t i = 0; i < words; i += step) {
        mem[i] = pattern(i);
    }
    mem[words - 1] = pattern(words - 1);
    for (std::size_t i = 0; i < words; i += step) {
        if (mem[i] != pattern(i)) {
            return false;
        }
    }
    return mem[words - 1] == pattern(words - 1);
}

}  // namespace

std::size_t init() {
    g_size = 0;
    // The RP2350A (QFN-60, a Pico 2) has no GPIO47: leave the bus alone.
    if ((sysinfo_hw->package_sel & SYSINFO_PACKAGE_SEL_BITS) != 0) {
        return 0;
    }
    const Timing t = timing_for(clock_get_hz(clk_sys));

    // GPIO47 -> XIP_CS1n, by register (see the top of the file).
    hw_write_masked(&pads_bank0_hw->io[kCsPin], PADS_BANK0_GPIO0_IE_BITS,
                    PADS_BANK0_GPIO0_IE_BITS | PADS_BANK0_GPIO0_OD_BITS);
    io_bank0_hw->io[kCsPin].ctrl = GPIO_FUNC_XIP_CS1 << IO_BANK0_GPIO0_CTRL_FUNCSEL_LSB;
    hw_clear_bits(&pads_bank0_hw->io[kCsPin], PADS_BANK0_GPIO0_ISO_BITS);

    const std::uint32_t irq = save_and_disable_interrupts();
    const std::size_t found = detect();
    if (found != 0) {
        enable(t);
    }
    restore_interrupts(irq);

    if (found != 0 && chip_works(found)) {
        g_size = found;
    } else {
        // Nothing there (or nothing that works): give the pin back, in
        // case the board uses it for something else.
        io_bank0_hw->io[kCsPin].ctrl = GPIO_FUNC_NULL << IO_BANK0_GPIO0_CTRL_FUNCSEL_LSB;
        hw_set_bits(&pads_bank0_hw->io[kCsPin], PADS_BANK0_GPIO0_ISO_BITS);
    }
    return g_size;
}

std::uint8_t* base() {
    return g_size != 0 ? reinterpret_cast<std::uint8_t*>(kWindow) : nullptr;
}

std::size_t size() {
    return g_size;
}

}  // namespace platform::xip_psram
