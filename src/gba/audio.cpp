/**
 * @file audio.cpp
 * @brief GBA audio over Maxmod: tracker modules for music, the shared SFX as
 *        soundbank samples.
 *
 * The project links a soundbank as `pnes_soundbank_bin` plus the SFX name table
 * the build generates; without them every call is a silent no-op. Track N plays
 * the bank's Nth module, and an effect resolves by its file stem.
 *
 * mmVBlank runs in the VBlank IRQ, mmFrame in a VCount IRQ at line 0 so mixing
 * keeps pace when the game drops to 30fps and never eats the vblank uploads.
 */
#include <gba_types.h>
#include <gba_base.h>
#include <gba_interrupt.h>
#include <gba_video.h>
#include <maxmod.h>
#include <cstring>
#include <pnes/audio.hpp>

extern "C" {
extern const u8 pnes_soundbank_bin[] __attribute__((weak));
extern const char* const pnes_mm_sfx_names[] __attribute__((weak));
extern const unsigned char pnes_mm_sfx_count __attribute__((weak));
}

float *audio::pcm_buffer = nullptr;
u32 audio::pcm_buffer_size = 0;

namespace {

constexpr u32 kChannels = 8;
constexpr u8  kMixLine  = 0;
constexpr mm_sfxhand kNoSfx = 0;

u8 g_mixing_memory[MM_MIXLEN_16KHZ] __attribute__((aligned(4)));   // IWRAM
EWRAM_BSS u8 g_wave_memory[MM_MIXLEN_16KHZ] __attribute__((aligned(4)));
EWRAM_BSS u8 g_mod_channels[kChannels * MM_SIZEOF_MODCH] __attribute__((aligned(4)));
EWRAM_BSS u8 g_act_channels[kChannels * MM_SIZEOF_ACTCH] __attribute__((aligned(4)));
EWRAM_BSS u8 g_mix_channels[kChannels * MM_SIZEOF_MIXCH] __attribute__((aligned(4)));

bool g_ready = false;
u16  g_modules = 0;
u16  g_samples = 0;
mm_sfxhand g_voice[audio::sfxChannels] = {};
constexpr u8 kNoId = 0xFF;
EWRAM_BSS u8 g_sfx_id[256];   // registered sfx index -> Maxmod sample id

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

const char* stem(const char* path, u32* len) {
    const char* base = path;
    for (const char* p = path; *p; ++p) if (*p == '/') base = p + 1;
    const char* dot = std::strrchr(base, '.');
    *len = dot ? static_cast<u32>(dot - base) : static_cast<u32>(std::strlen(base));
    return base;
}

void resolve_sfx() {
    std::memset(g_sfx_id, kNoId, sizeof g_sfx_id);
    if (!&pnes_mm_sfx_count) return;
    for (u32 i = 0; i < nSfx; ++i) {
        u32 len;
        const char* name = stem(sfxs[i].fp, &len);
        for (u32 id = 0; id < pnes_mm_sfx_count && id < g_samples && id < kNoId; ++id) {
            const char* bank = pnes_mm_sfx_names[id];
            if (std::strlen(bank) == len && std::memcmp(bank, name, len) == 0) {
                g_sfx_id[i] = static_cast<u8>(id);
                break;
            }
        }
    }
}

} // namespace

void audio::Init(u8) {
    if (!pnes_soundbank_bin) return;

    // MSL header: u16 sample count, u16 module count.
    std::memcpy(&g_samples, pnes_soundbank_bin, 2);
    std::memcpy(&g_modules, pnes_soundbank_bin + 2, 2);

    mm_gba_system sys = {
        .mixing_mode       = MM_MIX_16KHZ,
        .mod_channel_count = kChannels,
        .mix_channel_count = kChannels,
        .module_channels   = g_mod_channels,
        .active_channels   = g_act_channels,
        .mixing_channels   = g_mix_channels,
        .mixing_memory     = g_mixing_memory,
        .wave_memory       = g_wave_memory,
        .soundbank         = const_cast<u8*>(pnes_soundbank_bin),
    };
    mmInit(&sys);
    resolve_sfx();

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
    if (!g_ready || index >= nSfx || channel >= sfxChannels || g_sfx_id[index] == kNoId) return;
    mm_sound_effect fx = {};
    fx.id      = g_sfx_id[index];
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
