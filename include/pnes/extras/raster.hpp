/**
 * @file raster.hpp
 * @brief Mid-frame register commits that must land inside one hblank.
 *
 * NES: everything invisible is done first, then a delay, then the visible
 * stores back to back from preloaded X/Y. Elsewhere the IRQ fires at an exact
 * pixel, so the same call is plain writes and the delay is ignored.
 */
#pragma once

#include <intsh>

#include <pnes/technology.hpp>
#include <pnes/video.hpp>
#include <pnes/mappers/mmc3.hpp>

using namespace br0::intsh;

namespace raster {

/**
 * @brief How a register type takes part in a commit. Specialise per type;
 *        an unsupported type is a compile error.
 *
 *   value_type           what the register holds
 *   Prime(reg)           NES: invisible setup, done before the delay
 *   kCommitAddr          NES: the one store that becomes visible
 *   Settle(reg, v)       NES: bring the shadow in step after the commit
 *   Set(reg, v)          elsewhere: the whole write
 */
template <class Reg>
struct port;

/// Prime and Settle re-write through set(), which is harmless here: a bank
/// register rewritten with the same value changes nothing.
template <u8 Index>
struct port<mmc3::Register<Index>> {
    static_assert(Index <= 5, "raster: only CHR registers (R0-R5) are raster-safe");
    using Reg = mmc3::Register<Index>;
    using value_type = u8;

#ifdef TARGET_NES
    static constexpr u16 kCommitAddr = 0x8001;

    /// Leaves $8000 selecting Index, with selectLatch to match.
    AI static void Prime(Reg &reg)              { reg.set(reg.get()); }
    AI static void Settle(Reg &reg, const u8 v) { reg.set(v); }
#else
    AI static void Set(Reg &reg, const u8 v)    { reg.set(v); }
#endif
};

#ifdef TARGET_NES
namespace detail {
/// The invisible half of the four-write scroll: $2006 high, $2005 Y. The
/// $2005 X write is not here because it sets fine X on the spot.
AI inline void StageScrollHigh(const ppu::scroll_t s) {
    ppu::PPUCTRL = ppu::PPUCTRL & 0xFC | s.data[0] >> 2;
    tech::peek(ppu::raw::PPUSTATUS);   // reset w; the sequence is positional
    tech::poke(ppu::raw::PPUADDR,   s.data[0]);
    tech::poke(ppu::raw::PPUSCROLL, s.data[1]);
}

/// SpinWait's cycle-exact delay, then `sty A` / `stx B` / `sta C`, 4 cycles
/// apart. One block, so nothing can be scheduled between delay and stores.
template <u16 A, u16 B, u16 C>
AI inline void SpinThenStore(u8 delay, const u8 y, const u8 x, const u8 a) {
    __asm__ volatile (
        "sec\n"
        "1:\n"
        "sbc #5\n"
        "bcs 1b\n"
        "adc #3\n"
        "bcc 2f\n"
        "lsr a\n"
        "beq 3f\n"
        "2:\n"
        "lsr a\n"
        "3:\n"
        "bcs 4f\n"
        "4:\n"
        "lda %3\n"
        "sty %4\n"
        "stx %5\n"
        "sta %6\n"
        : "+a"(delay)
        : "y"(y), "x"(x), "r"(a), "i"(A), "i"(B), "i"(C)
        : "p", "memory");
}
}   // namespace detail
#endif

/**
 * @brief Changes the scroll and @p other together, mid-frame.
 *
 * NES: the $2005 X store lands `delay + 22` cycles after the delay starts,
 * then $2006 and @p other 4 cycles apart each. @p delay is 15..270.
 * Always inline, so it lands in the caller's (e.g. fixed) bank.
 */
template <class Reg>
AI inline void MidFrameScroll(const ppu::scroll_t s, const u8 delay, Reg &other,
                    const typename port<Reg>::value_type with) {
#ifdef TARGET_NES
    detail::StageScrollHigh(s);
    port<Reg>::Prime(other);
    detail::SpinThenStore<ppu::raw::PPUSCROLL, ppu::raw::PPUADDR, port<Reg>::kCommitAddr>(
        delay, s.data[2], s.data[3], with);
    port<Reg>::Settle(other, with);
#else
    (void)delay;
    ppu::LatchScroll(s);
    port<Reg>::Set(other, with);
#endif
}

}   // namespace raster
