#include <pnes/interrupts.hpp>
#include <pnes/video.hpp>
#include "emu.hpp"
#include <cstdlib>

namespace irq {

irq_handler_fn irqHandler;
vec2<u16>      irqPosition;
bool           irqPendingValid;

} // namespace irq

/**
 * @brief Weak default definition of the application's ::IRQ entry point.
 *
 * Library code that schedules a real interrupt (::mmc3::ScheduleScanlineIRQ)
 * references ::irq_vector unconditionally, so any non-NES app that links
 * that code needs the symbol to resolve even if it never defines its own
 * `IRQ() { ... }` handler (e.g. a game that doesn't use MMC3's scanline
 * IRQ). This no-op stub is silently overridden by the application's own
 * strong definition whenever one exists.
 */
__attribute__((weak)) void irq_vector() {}

/// Weak too: an app with no NMI() just gets no VBlank callback.
__attribute__((weak)) void nmi_vector() {}

namespace emu {

// VBlank, as the NES PPU sees it: an IRQ scheduled at or past the last row
// fires here (rendering on only, like MMC3), then NMI if PPUCTRL enables it.
void EndOfFrame() {
    const bool rendering = ppu::PPUMASK & (ppu::mask::BG | ppu::mask::SPRITE);
    const bool vblankIrq = irq::irqPendingValid && rendering
                        && irq::irqPosition.y >= video::viewport_py();
    irq::irqPendingValid = false;
    if (vblankIrq && irq::irqHandler) irq::irqHandler();
    if (ppu::PPUCTRL & ppu::ctrl::GEN_NMI) nmi_vector();
}

}   // namespace emu

namespace irq {

void reset() {
    post();
    exit(0);
}

} // namespace irq
