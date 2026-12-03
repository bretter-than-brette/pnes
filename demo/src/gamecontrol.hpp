#pragma once

enum class eGameModes : u8 {
    Title,  // title screen
    World,  // world map, level select
    Level,  // gameplay, platforming in level
    Pregame,
};

extern atomic eGameModes gameMode;