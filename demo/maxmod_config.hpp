// Maxmod driver configuration (GBA) -- project-owned, like famistudio_config.s.
// CMakeLists.txt hands this path to src/gba/audio/maxmod.cpp as MAXMOD_CONFIG.
#pragma once

// Symbol of the embedded soundbank: the bank file's name with '.' -> '_'.
#define MAXMOD_CFG_SOUNDBANK     demo_soundbank_bin

// Mix rate in kHz: 8, 10, 13, 16, 18, 21, 27 or 31.
#define MAXMOD_CFG_MIX_KHZ       16

// Module channels must cover the widest module; mix channels add the SFX voices.
#define MAXMOD_CFG_MOD_CHANNELS  8
#define MAXMOD_CFG_MIX_CHANNELS  8

// VCount line whose IRQ runs mmFrame, kept clear of the vblank uploads.
#define MAXMOD_CFG_MIX_LINE      0
