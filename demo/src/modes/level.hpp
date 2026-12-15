#pragma once

#include "level/player.hpp"
#include "level/levels.hpp"   // AttrWrite

namespace demo::level {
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
    void CoinVRAMPush(u16 address, u8 v0, u8 v1);
    void CoinAttrPush(const AttrWrite& w);
    /// Queues the HUD's two coin digits, written with the next coin writes.
    void HudCoinsPush(u8 tens, u8 ones);

    void UpdateActors();
    void PlacePlayers();   // spawns and the starting camera; after LoadLevel, before drawing
    void SetCamera(u16 x, u16 y);   // the players' screen places follow
    void PreviewPlacePlayers();     // the title's: PlacePlayers, the camera aligned
    void EaseCamera();              // a step onto player 1; clears introEase on arrival
    extern bool introEase;

    // Warm entry: the title's preview is already the level's first frame (ring
    // drawn, camera set). PrepareWarmEntry readies play while the title still
    // runs; warmReady hands the next vblank IRQ to WarmVBlankIrq.
    void PrepareWarmEntry();
    void WarmVBlankIrq();
    extern atomic bool warmReady;
    // The title's slide writes BL a step a vblank: the row under the view, then the HUD.
    constexpr u8 kEntrySteps = 4;
    extern u8 entryStep;
    void WriteEntryStep();

    void main();

    void FeedOAM();

    void nmi_handler();
    void irq_handler();
}
