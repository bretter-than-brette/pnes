// Maxmod driver configuration (DS) -- project-owned, like famistudio_config.s.
// CMakeLists.txt hands this path to src/nds/audio/maxmod.cpp as MAXMOD_CONFIG,
// and reads the stream rate and channels back out to encode the tracks.
#pragma once

// Symbol of the embedded soundbank (effects only): file name with '.' -> '_'.
#define MAXMOD_CFG_SOUNDBANK        demo_soundbank_bin

// Track table the build generates: begin/end of each raw s8 PCM track, and count.
#define MAXMOD_CFG_TRACKS           demo_nds_tracks
#define MAXMOD_CFG_TRACK_ENDS       demo_nds_track_ends
#define MAXMOD_CFG_TRACK_COUNT      demo_nds_track_count

// Music lives in main RAM (4MB): 22050Hz mono 8-bit is ~1.3MB a minute.
#define MAXMOD_CFG_STREAM_RATE      22050
#define MAXMOD_CFG_STREAM_CHANNELS  1

// Stream buffer in samples (multiple of 16): ~186ms at 22050Hz.
#define MAXMOD_CFG_STREAM_BUFFER    4096
