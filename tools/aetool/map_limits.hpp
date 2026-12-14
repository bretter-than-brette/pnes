#pragma once

// Level size limits, in metatiles, read off the pnes codebase. Recheck these
// when the engine changes; nothing here is derived automatically.
namespace map_limits {
    // Smallest: one 16:9 PC frame. SDL3 LANDSCAPE: a 1920x1080 display gives
    // scale 1080/240 = 4, so 480px = 60 tiles = 30 metatiles wide, and
    // viewport_ty() is 30 tiles = 15 metatiles tall (include/pnes/video.hpp).
    constexpr int kMinWidth  = 30;
    constexpr int kMinHeight = 15;

    // Largest the formats address: camera X is u16 pixels, so 4096 columns x
    // 16px; Level::height is a u8 (demo/src/modes/level/types.hpp).
    constexpr int kMaxWidth  = 4096;
    constexpr int kMaxHeight = 255;

    // The static plane is a column dictionary: distinct columns x height bytes,
    // plus 2 bytes each and 1 byte per level column, in the 8 KiB
    // prg_rom_level_data bank (demo/link.ld), shared with the dynamic plane's
    // run lengths and the spawns. At most 256 distinct columns (u8 index).
    constexpr int kLevelBankBytes = 0x2000;

    // NES collision window: (32 tiles / 2) + 8 columns of the level's full
    // height, in PRG-RAM (demo/src/modes/level/collision_map.hpp).
    constexpr int kNesColMapColumns = 24;
}
