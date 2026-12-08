/**
 * @file maxmod.cpp
 * @brief DS audio driver over Maxmod: music as a PCM stream, effects as
 *        soundbank samples.
 *
 * Selected with PNES_NDS_AUDIO_DRIVER=maxmod. The project owns the config
 * (MAXMOD_CONFIG), the soundbank and the track table, as on GBA. Effect N plays
 * sample N, so the bank lists its effects first, in ::sfxs order.
 *
 * Tracks are raw signed 8-bit PCM embedded in the ARM9 binary, so the stream
 * callback only copies from RAM: no file I/O and no decoder on the 67MHz ARM9.
 * Maxmod runs the callback on its own calico thread; the main thread talks to
 * it through volatile words only, which is enough on a single core.
 */
#ifndef MAXMOD_CONFIG
#error "MAXMOD_CONFIG is not set. It names the project's Maxmod DS config \
header (demo/maxmod_nds_config.hpp is a worked example). Set it from CMake."
#endif
#include MAXMOD_CONFIG

#if !defined(MAXMOD_CFG_SOUNDBANK) || !defined(MAXMOD_CFG_TRACKS) || \
    !defined(MAXMOD_CFG_TRACK_ENDS) || !defined(MAXMOD_CFG_TRACK_COUNT) || \
    !defined(MAXMOD_CFG_STREAM_RATE) || !defined(MAXMOD_CFG_STREAM_CHANNELS) || \
    !defined(MAXMOD_CFG_STREAM_BUFFER)
#error "Maxmod DS config is incomplete: it must define MAXMOD_CFG_SOUNDBANK, \
MAXMOD_CFG_TRACKS, MAXMOD_CFG_TRACK_ENDS, MAXMOD_CFG_TRACK_COUNT, \
MAXMOD_CFG_STREAM_RATE, MAXMOD_CFG_STREAM_CHANNELS and MAXMOD_CFG_STREAM_BUFFER \
(see demo/maxmod_nds_config.hpp)."
#endif

#include <nds.h>
#include <maxmod9.h>
#include <cstring>
#include <pnes/audio.hpp>

extern "C" {
extern const u8 MAXMOD_CFG_SOUNDBANK[];
extern const u8* const MAXMOD_CFG_TRACKS[];
extern const u8* const MAXMOD_CFG_TRACK_ENDS[];
extern const u8 MAXMOD_CFG_TRACK_COUNT;
}

float *audio::pcm_buffer = nullptr;
u32 audio::pcm_buffer_size = 0;

namespace {

constexpr u32 kChannels = MAXMOD_CFG_STREAM_CHANNELS;
static_assert(kChannels == 1 || kChannels == 2, "MAXMOD_CFG_STREAM_CHANNELS must be 1 or 2");
static_assert(MAXMOD_CFG_STREAM_RATE >= 1024 && MAXMOD_CFG_STREAM_RATE <= 32768,
              "MAXMOD_CFG_STREAM_RATE is outside Maxmod's 1024-32768Hz stream range");
static_assert(MAXMOD_CFG_STREAM_BUFFER % 16 == 0, "MAXMOD_CFG_STREAM_BUFFER must be a multiple of 16");
constexpr mm_stream_formats kFormat = kChannels == 2 ? MM_STREAM_8BIT_STEREO : MM_STREAM_8BIT_MONO;

constexpr u8  kStopped = 0xFF;
constexpr mm_sfxhand kNoSfx = 0;

bool g_ready = false;
u16  g_samples = 0;
mm_sfxhand g_voice[audio::sfxChannels] = {};
u8   g_voice_vol[audio::sfxChannels] = {};

// Main thread writes index then bumps gen; the stream thread reads gen then index.
volatile u8  g_play_index = kStopped;
volatile u32 g_play_gen = 0;
volatile bool g_paused = false;
volatile u32 g_volume = 256;   // 0-256

// Owned by the stream thread.
u32 g_seen_gen = 0;
u8  g_cur = kStopped;
u32 g_pos = 0;
u32 g_loop = 0;   // byte offset the track wraps back to

mm_word fill(const mm_word length, const mm_addr dest, mm_stream_formats) {
    s8* out = static_cast<s8*>(dest);
    const u32 n = length * kChannels;

    const u32 gen = g_play_gen;
    if (gen != g_seen_gen) {
        g_seen_gen = gen;
        g_cur = g_play_index;
        g_pos = 0;
        // loop_start is seconds, as on every other backend.
        g_loop = g_cur < nTracks && tracks[g_cur].loop_start > 0.0f
            ? static_cast<u32>(tracks[g_cur].loop_start * MAXMOD_CFG_STREAM_RATE) * kChannels
            : 0;
    }

    if (g_cur >= MAXMOD_CFG_TRACK_COUNT || g_paused) {
        std::memset(out, 0, n);
        return length;
    }

    const u8* const pcm = MAXMOD_CFG_TRACKS[g_cur];
    u32 size = static_cast<u32>(MAXMOD_CFG_TRACK_ENDS[g_cur] - pcm);
    size -= size % kChannels;
    const u32 loop = g_loop < size ? g_loop : 0;
    if (size == 0) {
        std::memset(out, 0, n);
        return length;
    }

    const s32 vol = static_cast<s32>(g_volume);
    for (u32 i = 0; i < n; ++i) {
        if (g_pos >= size) g_pos = loop;
        out[i] = static_cast<s8>(static_cast<s8>(pcm[g_pos++]) * vol >> 8);
    }
    return length;
}

void request(const u8 index) {
    g_play_index = index;
    g_play_gen = g_play_gen + 1;
}

} // namespace

void audio::Init(u8) {
    mmInitDefaultMem(MAXMOD_CFG_SOUNDBANK);
    // MSL header: u16 sample count first.
    std::memcpy(&g_samples, MAXMOD_CFG_SOUNDBANK, 2);
    for (u16 i = 0; i < g_samples; ++i) mmLoadEffect(i);

    mm_stream stream = {};
    stream.sampling_rate = MAXMOD_CFG_STREAM_RATE;
    stream.buffer_length = MAXMOD_CFG_STREAM_BUFFER;
    stream.callback      = fill;
    stream.format        = kFormat;
    mmStreamOpen(&stream);   // zero manual: Maxmod's own thread refills it
    g_ready = true;
}

/// The stream refills on its own thread, so the frame loop owes nothing.
void audio::Update() {}

void audio::TrackPlay(const u8 index) {
    if (!g_ready || index >= MAXMOD_CFG_TRACK_COUNT) return;
    g_paused = false;
    request(index);
}

void audio::TrackPause(const u8 pause) {
    g_paused = pause != 0;
}

void audio::TrackStop() {
    request(kStopped);
}

void audio::TrackVolume(const u8 percent) {
    const u32 p = percent > 100 ? 100 : percent;
    g_volume = p * 256 / 100;
}

void audio::SfxPlay(const u8 index, const u8 channel, const u8 atVolume) {
    if (!g_ready || index >= nSfx || index >= g_samples || channel >= sfxChannels) return;
    mm_sound_effect fx = {};
    fx.id      = index;
    fx.rate    = 1024;
    fx.volume  = atVolume;
    fx.panning = 128;
    if (g_voice[channel] != kNoSfx) mmEffectCancel(g_voice[channel]);
    g_voice[channel] = mmEffectEx(&fx);
    g_voice_vol[channel] = atVolume;
}

void audio::SfxSamplePlay(const u8 index) {
    SfxPlay(index, 1, 0xFF);
}

void audio::SfxStop(const u8 channel) {
    if (!g_ready || channel >= sfxChannels || g_voice[channel] == kNoSfx) return;
    mmEffectCancel(g_voice[channel]);
    g_voice[channel] = kNoSfx;
}

/// Mutes rather than holds: a zero rate is not safe on the DS mixer, so the
/// effect keeps running silently and resumes wherever it has got to.
void audio::SfxPause(const u8 channel, const u8 pause) {
    if (!g_ready || channel >= sfxChannels || g_voice[channel] == kNoSfx) return;
    mmEffectVolume(g_voice[channel], pause ? 0 : g_voice_vol[channel]);
}
