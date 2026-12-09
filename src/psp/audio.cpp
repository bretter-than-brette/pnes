/**
 * @file audio.cpp
 * @brief Music and SFX for the PSP backend (pspaudio).
 *
 * 32-64MB of RAM cannot hold the source decoded, so the wav is transcoded to a
 * small Vorbis OGG at build time, embedded in the EBOOT, and decoded here with
 * stb_vorbis. Unlike the GameCube this console has real threads and a blocking
 * output call, so a dedicated thread decodes one chunk and hands it to
 * sceAudioOutputBlocking() -- which blocks until the hardware has consumed the
 * PREVIOUS chunk, so the loop paces itself. Update() is a no-op.
 *
 * Effects are embedded as raw mono s16le (CMake writes sfx_embed.inc), matched
 * to ::sfxs by name, and mixed into each chunk by the same thread.
 */
#include "internal.hpp"
#include <pnes/audio.hpp>

#include <pspkernel.h>
#include <pspaudio.h>
#include <cstring>

#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_STDIO
#include <stb_vorbis.c>

static const unsigned char ogg_data[] = {
#embed <pc_audio.ogg>   // resolved via --embed-dir (set in the psp CMake branch)
};
static constexpr int ogg_len = static_cast<int>(sizeof(ogg_data));

static constexpr int SAMPLE_RATE = 44100;
static constexpr int CHANNELS    = 2;

static constexpr int CHANNEL = 0;
static constexpr int CHUNK_FRAMES = 2048;

float *audio::pcm_buffer = nullptr;
u32 audio::pcm_buffer_size = 0;

namespace {

struct sfx_embed_t { const char *name; const unsigned char *data; u32 len; };

#include <sfx_embed.inc>

struct sfx_runtime_t { const i16 *data; u32 frames; };
sfx_runtime_t sfx_info[256] = {};

// The audio thread outranks the main one (0x12 vs 0x20), so it never sees a
// half-written voice: SfxPlay clears `active` first and sets it last.
struct voice_t {
    const i16 *data;
    u32  frames;
    u32  pos;
    u8   vol;
    bool paused;
    bool active;
};
volatile voice_t voices[audio::sfxChannels];

i16 chunk[2][CHUNK_FRAMES * CHANNELS];

stb_vorbis *vorbis     = nullptr;
u32         loop_frame = 0;      // stb_vorbis_seek() target on EOF
bool        playing    = false;
bool        paused     = false;

SceUID      athread;
bool        running = false;

// TrackPlay runs on the main thread while the decode thread is inside
// stb_vorbis, which is not safe to call into twice, so it only posts the index
// here. One writer, one reader, and an aligned int is indivisible here.
volatile int pending_track = -1;

volatile u8 volume = 100;

bool names_match(const char *const fp, const char *const name) {
    const char *slash = strrchr(fp, '/');
    const char *const base = slash ? slash + 1 : fp;
    const char *const dot = strrchr(base, '.');
    const size_t len = dot ? static_cast<size_t>(dot - base) : strlen(base);
    return strlen(name) == len && strncmp(base, name, len) == 0;
}

void load_sfx() {
    for (u8 i = 0; i < nSfx; i++) {
        for (const sfx_embed_t &e : sfx_embeds) {
            if (!e.data || !names_match(sfxs[i].fp, e.name)) continue;
            sfx_info[i] = { reinterpret_cast<const i16 *>(e.data), e.len / 2 };
            break;
        }
    }
}

void fill(const int which) {
    i16 *dst = chunk[which];
    int got = 0, stalls = 0;
    while (got < CHUNK_FRAMES && stalls < 4) {
        const int n = stb_vorbis_get_samples_short_interleaved(
            vorbis, CHANNELS, dst + got * CHANNELS, (CHUNK_FRAMES - got) * CHANNELS);
        if (n == 0) {
            stb_vorbis_seek(vorbis, loop_frame);
            stalls++;
            continue;
        }
        got += n;
        stalls = 0;
    }
    if (got < CHUNK_FRAMES) {
        memset(dst + got * CHANNELS, 0,
               static_cast<size_t>(CHUNK_FRAMES - got) * CHANNELS * sizeof(i16));
    }

    // Music volume in software: the channel's own level would scale the effects too.
    if (const i32 v = volume; v < 100) {
        for (i16 &s : chunk[which]) s = static_cast<i16>(s * v / 100);
    }
}

void mix_sfx(i16 *const dst) {
    for (volatile voice_t &v : voices) {
        if (!v.active || v.paused) continue;
        const i16 *const data = v.data;
        const u32 frames = v.frames;
        const i32 gain = v.vol;
        u32 pos = v.pos;
        for (int f = 0; f < CHUNK_FRAMES && pos < frames; f++, pos++) {
            const i32 s = data[pos] * gain / 255;
            for (int c = 0; c < CHANNELS; c++) {
                i32 m = dst[f * CHANNELS + c] + s;
                m = m > 32767 ? 32767 : m < -32768 ? -32768 : m;
                dst[f * CHANNELS + c] = static_cast<i16>(m);
            }
        }
        v.pos = pos;
        if (pos >= frames) v.active = false;
    }
}

int audio_thread(SceSize, void *) {
    int next = 0;
    while (running) {
        const int req = pending_track;
        if (req >= 0) {
            pending_track = -1;
        }
        if (req >= 0 && vorbis) {
            stb_vorbis_seek_start(vorbis);
            loop_frame = tracks[req].loop_start > 0.0f
                ? static_cast<u32>(tracks[req].loop_start * static_cast<float>(SAMPLE_RATE))
                : 0;
            playing = true;
            paused  = false;
        }

        if (!vorbis || !playing || paused) {
            memset(chunk[next], 0, sizeof(chunk[next]));
        } else {
            fill(next);
        }
        mix_sfx(chunk[next]);
        sceAudioOutputBlocking(CHANNEL, PSP_AUDIO_VOLUME_MAX, chunk[next]);
        next ^= 1;
    }
    return 0;
}

} // namespace

void audio::Init(u8) {
    if (nSfx > 0 && sfxs) load_sfx();

    // No music is no reason to lose the effects: the thread runs either way.
    int err = 0;
    vorbis = stb_vorbis_open_memory(ogg_data, ogg_len, &err, nullptr);

    if (vorbis && nTracks > 0) {
        loop_frame = tracks[0].loop_start > 0.0f
            ? static_cast<u32>(tracks[0].loop_start * static_cast<float>(SAMPLE_RATE))
            : 0;
    }

    if (sceAudioChReserve(CHANNEL, CHUNK_FRAMES, PSP_AUDIO_FORMAT_STEREO) < 0) return;

    running = true;
    athread = sceKernelCreateThread("audio_thread", audio_thread, 0x12, 0x10000, 0, nullptr);
    if (athread >= 0) sceKernelStartThread(athread, 0, nullptr);
}

void audio::Update() {
}

void audio::TrackPlay(const u8 index) {
    if (!vorbis || index >= nTracks) return;
    pending_track = index;
}

void audio::TrackStop() {
    playing = false;
}

void audio::TrackVolume(const u8 percent) {
    volume = percent > 100 ? 100 : percent;
}

void audio::TrackPause(const u8 pause) {
    (void)pause;  // match the SDL/Switch/Wii U backends: toggle regardless of argument
    paused = !paused;
}

void audio::SfxPlay(const u8 index, const u8 channel, const u8 atVolume) {
    if (index >= nSfx || channel >= sfxChannels) return;
    const sfx_runtime_t &s = sfx_info[index];
    if (!s.data || s.frames == 0) return;   // no embedded effect by that name
    volatile voice_t &v = voices[channel];
    v.active = false;
    v.data   = s.data;
    v.frames = s.frames;
    v.pos    = 0;
    v.vol    = atVolume;
    v.paused = false;
    v.active = true;
}

void audio::SfxSamplePlay(const u8 index) { audio::SfxPlay(index, 1, 0xFF); }

void audio::SfxStop(const u8 channel) {
    if (channel >= sfxChannels) return;
    voices[channel].active = false;
}

void audio::SfxPause(const u8 channel, const u8 pause) {
    if (channel >= sfxChannels) return;
    voices[channel].paused = pause != 0;
}
