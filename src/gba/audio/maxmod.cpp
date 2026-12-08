/**
 * @file maxmod.cpp
 * @brief GBA audio driver over Maxmod: tracker modules for music, effects as
 *        soundbank samples.
 *
 * Selected with PNES_GBA_AUDIO_DRIVER=maxmod. The project owns the engine
 * config (MAXMOD_CONFIG) and the soundbank, as it does FamiStudio's on NES.
 * Track N plays the bank's Nth module; effect N plays sample N, so the bank
 * must list its effects first, in ::sfxs order.
 *
 * mmVBlank runs in the VBlank IRQ, mmFrame in a VCount IRQ so mixing keeps pace
 * at 30fps and never eats the vblank uploads.
 */
#ifndef MAXMOD_CONFIG
#error "MAXMOD_CONFIG is not set. It names the project's Maxmod config \
header (demo/maxmod_config.hpp is a worked example). Set it from CMake."
#endif
#include MAXMOD_CONFIG

#if !defined(MAXMOD_CFG_SOUNDBANK) || !defined(MAXMOD_CFG_MIX_KHZ) || \
    !defined(MAXMOD_CFG_MOD_CHANNELS) || !defined(MAXMOD_CFG_MIX_CHANNELS) || \
    !defined(MAXMOD_CFG_MIX_LINE)
#error "Maxmod config is incomplete: it must define MAXMOD_CFG_SOUNDBANK, \
MAXMOD_CFG_MIX_KHZ, MAXMOD_CFG_MOD_CHANNELS, MAXMOD_CFG_MIX_CHANNELS and \
MAXMOD_CFG_MIX_LINE (see demo/maxmod_config.hpp)."
#endif

#include <gba_types.h>
#include <gba_base.h>
#include <gba_interrupt.h>
#include <gba_video.h>
#include <maxmod.h>
#include <cstring>
#include <pnes/audio.hpp>

#define PNES_MM_CAT2(a, b, c) a##b##c
#define PNES_MM_CAT(a, b, c)  PNES_MM_CAT2(a, b, c)

extern "C" const u8 MAXMOD_CFG_SOUNDBANK[];

float *audio::pcm_buffer = nullptr;
u32 audio::pcm_buffer_size = 0;

namespace {

constexpr mm_mixmode kMixMode = PNES_MM_CAT(MM_MIX_, MAXMOD_CFG_MIX_KHZ, KHZ);
constexpr u32 kMixLen  = PNES_MM_CAT(MM_MIXLEN_, MAXMOD_CFG_MIX_KHZ, KHZ);
constexpr u32 kModChannels = MAXMOD_CFG_MOD_CHANNELS;
constexpr u32 kMixChannels = MAXMOD_CFG_MIX_CHANNELS;
constexpr u32 kMixLine = MAXMOD_CFG_MIX_LINE;
static_assert(kMixLine < 228, "MAXMOD_CFG_MIX_LINE is past the GBA's last scanline (227)");
static_assert(kMixChannels >= kModChannels, "mix channels must cover the module channels");
constexpr mm_sfxhand kNoSfx = 0;

u8 g_mixing_memory[kMixLen] __attribute__((aligned(4)));   // IWRAM
EWRAM_BSS u8 g_wave_memory[kMixLen] __attribute__((aligned(4)));
EWRAM_BSS u8 g_mod_channels[kModChannels * MM_SIZEOF_MODCH] __attribute__((aligned(4)));
EWRAM_BSS u8 g_act_channels[kModChannels * MM_SIZEOF_ACTCH] __attribute__((aligned(4)));
EWRAM_BSS u8 g_mix_channels[kMixChannels * MM_SIZEOF_MIXCH] __attribute__((aligned(4)));

bool g_ready = false;
u16  g_modules = 0;
u16  g_samples = 0;
mm_sfxhand g_voice[audio::sfxChannels] = {};

/// Maxmod is not reentrant: masks the mixing IRQ around main-thread calls.
struct MixLock {
    MixLock()  { REG_IE &= ~IRQ_VCOUNT; }
    ~MixLock() { REG_IE |= IRQ_VCOUNT; }
};

/// Nested so the HBlank scroll splits still land while the mixer runs.
void mix_irq() {
    REG_IE &= ~IRQ_VCOUNT;
    REG_IME = 1;
    mmFrame();
    REG_IME = 0;
    REG_IE |= IRQ_VCOUNT;
}

} // namespace

void audio::Init(u8) {
    // MSL header: u16 sample count, u16 module count.
    std::memcpy(&g_samples, MAXMOD_CFG_SOUNDBANK, 2);
    std::memcpy(&g_modules, MAXMOD_CFG_SOUNDBANK + 2, 2);

    mm_gba_system sys = {
        .mixing_mode       = kMixMode,
        .mod_channel_count = kModChannels,
        .mix_channel_count = kMixChannels,
        .module_channels   = g_mod_channels,
        .active_channels   = g_act_channels,
        .mixing_channels   = g_mix_channels,
        .mixing_memory     = g_mixing_memory,
        .wave_memory       = g_wave_memory,
        .soundbank         = const_cast<u8*>(MAXMOD_CFG_SOUNDBANK),
    };
    mmInit(&sys);

    irqSet(IRQ_VBLANK, mmVBlank);
    irqSet(IRQ_VCOUNT, mix_irq);
    REG_DISPSTAT = static_cast<u16>((REG_DISPSTAT & 0x00FF) | (kMixLine << 8) | LCDC_VCNT);
    irqEnable(IRQ_VCOUNT);
    g_ready = true;
}

/// Mixing is IRQ-driven, so the frame loop owes nothing.
void audio::Update() {}

void audio::TrackPlay(const u8 index) {
    if (!g_ready || index >= g_modules) return;
    MixLock lock;
    mmStart(index, MM_PLAY_LOOP);
}

void audio::TrackPause(const u8 pause) {
    if (!g_ready) return;
    MixLock lock;
    if (pause) mmPause(); else mmResume();
}

void audio::TrackStop() {
    if (!g_ready) return;
    MixLock lock;
    mmStop();
}

void audio::TrackVolume(const u8 percent) {
    if (!g_ready) return;
    const u32 p = percent > 100 ? 100 : percent;
    MixLock lock;
    mmSetModuleVolume(p * 1024 / 100);
}

void audio::SfxPlay(const u8 index, const u8 channel, const u8 atVolume) {
    if (!g_ready || index >= nSfx || index >= g_samples || channel >= sfxChannels) return;
    mm_sound_effect fx = {};
    fx.id      = index;
    fx.rate    = 1024;
    fx.volume  = atVolume;
    fx.panning = 128;
    MixLock lock;
    if (g_voice[channel] != kNoSfx) mmEffectCancel(g_voice[channel]);
    g_voice[channel] = mmEffectEx(&fx);
}

void audio::SfxSamplePlay(const u8 index) {
    SfxPlay(index, 1, 0xFF);
}

void audio::SfxStop(const u8 channel) {
    if (!g_ready || channel >= sfxChannels || g_voice[channel] == kNoSfx) return;
    MixLock lock;
    mmEffectCancel(g_voice[channel]);
    g_voice[channel] = kNoSfx;
}

/// Maxmod has no effect pause; a zero rate holds the voice in place.
void audio::SfxPause(const u8 channel, const u8 pause) {
    if (!g_ready || channel >= sfxChannels || g_voice[channel] == kNoSfx) return;
    MixLock lock;
    mmEffectRate(g_voice[channel], pause ? 0 : 1024);
}
