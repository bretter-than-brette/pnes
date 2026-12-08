#include "banks.hpp"

#ifdef TARGET_NES
// Level graphics live in the level code bank: map it into window 1 for fn,
// which must be resident or fixed.
[[gnu::noinline]] FIXED void CallInLevelGraphics(void (*fn)(void*), void* ctx) {
    constexpr u8 kBank = static_cast<u8>((mmc3::bank_layout<level_code_tag>::section().rom_address >> 16) - 1);
    const u8 saved = mmc3::window1Control.get();
    mmc3::SwitchBank(mmc3::window1Control, kBank);
    fn(ctx);
    mmc3::window1Control.set(saved);
}
#endif
