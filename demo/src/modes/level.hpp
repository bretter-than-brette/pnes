#pragma once
#include <pnes/pnes.hpp>

#include "level/player.hpp"
#include "level/levels.hpp"   // AttrWrite
#include "../main.hpp"

namespace level {
    extern bool paused;
    extern bool playerDied;   // set by a crush; main restarts the level
    extern bool multiplayer;


    extern u8 port1;
    extern u8 port2;

    extern u8 lastPort1;
    extern u8 lastPort2;

    extern u16 cameraX;
    extern u16 cameraY;   // level px of the playfield's top row

    extern Player player1;
#ifdef PLAYER2_SUPPORTED
    extern Player player2;

// The play mode entry points the main loop dispatches to.
    extern bool multiplayer;
#endif

    /// Queues two horizontally adjacent tiles at @p address for the next vblank.
    void CoinVramPush(u16 address, u8 v0, u8 v1);
    void CoinAttrPush(const AttrWrite& w);

    void UpdateActors();
    void PlacePlayers();   // spawns and the starting camera; after LoadLevel, before drawing

    void main();

    void FeedOAM();

    void nmi_handler();
    void FlushVramOps();   // drains the streamed VRAM batch; NMI, or setup with NMI off
    void irq_handler();
}
