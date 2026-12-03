// The play mode: one frame of level logic per present, with the raster split
// that keeps the HUD still while the playfield scrolls under it.
#include "level.hpp"

// First: libogc (via save.hpp on GC) #defines FIXED, mmc3.hpp must override it.
#include "../save.hpp"

#include <pnes/apu.hpp>
#include <pnes/mappers/mmc3.hpp>

#include "../banks.hpp"
#include "../main.hpp"

#include "../../chr/chr.h"
#include "../graphics/colours.hpp"
#include "../graphics/palette.hpp"
#include "../graphics/metatiles.hpp"
#include "../graphics/strings.hpp"
#include "../graphics/windows.hpp"

#include "level/collision_map.hpp"
#include "level/dynamic.hpp"
#include "level/levels.hpp"
#include "pnes/extras/debug/emphasis.hpp"
#include "pnes/logger.hpp"

#include "../../animations/gen/mary_standing.hpp"
#include "../../animations/gen/mary_walking.hpp"
using namespace demo;

namespace level {
    bool paused;

    u8 port1;
    u8 port2;

    u8 lastPort1;
    u8 lastPort2;


    constexpr u8 kHudSplitRow   = 16;
    FIXED static u8 HudSplitMMC3()  { return 16 - (video::Is50Hz() ? 5 : 4); }
    FIXED static u8 HUDSplitDelay() { return video::Is50Hz() ? 255 : 70; }

#ifdef TARGET_NDS
    constexpr u16 kLowerPanelRow = video::panel_rect(1).y;                  // 192
    constexpr u16 kBlankPlaneX   = video::viewport_px();                    // 256: right nametable
    constexpr u16 kBlankPlaneY   = kHudPx + levelHeight * 16;               // 480: first plane row below the level
    constexpr u16 kBlankRows     = 2 * video::viewport_py() - kBlankPlaneY; // 288: blank rows to the plane's bottom

    static atomic u16 nextBlankRow;

    static FIXED void ApplyLowerPanelBlank();
#endif

    static FIXED void ApplyHudSplit();

    // NMI is off in level mode; this IRQ does the vblank work instead.
    // NES: 238 not 239, as a one-row slip past 239 would miss vblank entirely.
    constexpr u8 kVBlankIrqRow = 238;
    static FIXED void VBlankIrqHandler();

    // NES counts the latch from the split row; elsewhere y = viewport_py() means VBlank.
    AI static void ScheduleVBlankIrq() {
        pIRQ = VBlankIrqHandler;
        mmc3::ScheduleScanlineIRQ(kVBlankIrqRow - kHudSplitRow, {.x = 0, .y = video::viewport_py()});
    }

    constexpr u8 kCoinVramRec = 4;                   // address hi, lo, then a tile pair
    constexpr u8 kCoinVramCap = 8 * kCoinVramRec;    // 4 coins, 2 records each
    static u8 CoinVram[kCoinVramCap];
    static u8 CoinVramLen;                  // bytes used

    // A collected coin's attribute byte, rebuilt so its reveal shows in its own palette.
    constexpr u8 kCoinAttrCap = 4;
    static AttrWrite CoinAttr[kCoinAttrCap];
    static u8 CoinAttrLen;

    static void CoinVramReset() { CoinVramLen = 0; CoinAttrLen = 0; }
    static bool suppressNmiScroll;

    ACTORS void CoinVramPush(const u16 address, const u8 v0, const u8 v1) {
        if (CoinVramLen + kCoinVramRec > kCoinVramCap) return;
        CoinVram[CoinVramLen++] = static_cast<u8>(address >> 8);
        CoinVram[CoinVramLen++] = static_cast<u8>(address & 0xFF);
        CoinVram[CoinVramLen++] = v0;
        CoinVram[CoinVramLen++] = v1;
    }

    ACTORS void CoinAttrPush(const AttrWrite& w) {
        if (CoinAttrLen >= kCoinAttrCap) return;
        CoinAttr[CoinAttrLen] = w;
        ++CoinAttrLen;   // after the write: vblank may read it any time
    }



    bool playerDied;
    Player player1;
#ifdef PLAYER2_SUPPORTED
    Player player2;

    SYSMEM bool multiplayer;
#endif

    u16 cameraX;
    u16 cameraY;

    static atomic u16 rasterCameraX;
    static atomic u16 rasterCameraY;

    static ppu::scroll_t hudScroll;

    constexpr u8 kPlayerSprites = static_cast<u8>(gen::mary_standing::kSize);
    static_assert(gen::mary_walking::kSize == gen::mary_standing::kSize,
                  "mary's animations disagree about how many sprites she is: one of "
                  "them would run off the end of the slots reserved for her");

    static oam::oam_t Clear(u16 _);
    static oam::oam_t Zero(u16 _);
    static oam::oam_t SpriteY(u16 i);
    static oam::oam_t SpriteX(u16 i);
#ifdef PLAYER2_SUPPORTED
    static oam::oam_t SpriteY2(u16 i);
    static oam::oam_t SpriteX2(u16 i);
#endif
    static i16 ClampRow(u16 y);

    static u8 fadeIn;      // darkness still to lift
    static u8 fadeTick;

    // Setup's frame wait: audio keeps ticking so nothing hangs mid-note.
    static COLD void SetupWait() {
        video::WaitForPresent();
        mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] { audio::Update(); });
    }

    static COLD NI void EnterLevelSetup() {
        suppressNmiScroll = true;   // see ::suppressNmiScroll's own comment
        pNMI = nmi_handler;
        pIRQ = irq_handler;

        SetupWait();

        mmc3::SwitchCHRBank<mmc3::BankOf<blob::dynamicLevelTiles::__lma>()>(mmc3::chr2Control); // R2, PPU $0000
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::staticLevelTiles::__lma>()>(mmc3::chr3Control);  // R3, PPU $0400
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);                // R3, PPU $0400
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::normalSprites::__lma>()>(mmc3::chr0Control);     // R0, PPU $1000, 2 KiB

        constexpr u32 padLma = blob::normalSprites::__lma + blob::normalSprites::__size;
        static_assert(padLma + 2 * mmc3::kChrBankSize <= blob::dynamicLevelTiles::__lma,
                      "R5/R1 run past normalSprites into the next entry: give "
                      "PPU $0C00-$0FFF and $1800-$1FFF entries of their own, "
                      "or re-point them");
        mmc3::SwitchCHRBank<mmc3::BankOf<padLma>()>(mmc3::chr5Control);
        mmc3::SwitchCHRBank<mmc3::BankOf<padLma>()>(mmc3::chr1Control);
        mmc3::SetMirroring(false);

        const bool levelLoaded = mmc3::CallInBlock<level_code_tag>([] {
            return LoadLevel(0);
        });

        if (!levelLoaded) {
            irq::reset();    // spin reset on NES, exit on SDL3
        }
        mmc3::CallInBlock<actor_tag>([] { PlacePlayers(); });   // sets cameraX for the draw below

        ppu::Flush((windows::ui + blob::ui::hud_whitespace), 0xff);   // both pages, before they stack
#if ALTERNATIVE_NAMETABLE == 0
        mmc3::SetMirroring(true);   // two-screen: stack the pages so all 58 level rows stay resident
#endif
        vramOpCount = 0;            // drop any batch a previous session left queued

        oam::PopulateFromProvider(OAMBuffer, 0, oam::y, Clear, 64);

        oam::PopulateFromProvider(OAMBuffer, 0, oam::attributes, Zero, 64);


        SetupWait();
        CallLevelGraphics([] {
            palette::Set(ppu::BG_0,         SIZED_OBJ(BGColours));
            palette::Set(13,                SIZED_OBJ(hudColours));   // BG palette 3 (HUD), same colours as the title screen's
            palette::Set(ppu::SPRITE_0 + 1, SIZED_OBJ(maryColors));
            ppu::WriteFromBufferToNameTable(
        {.x = static_cast<u16>(video::viewport_tx() - tech::nes_str::length(msg_mary)), .y = 0}, SIZED_STR(msg_mary), 0
            );
        });

        palette::Stage(palette::kFadeSteps);   // black; play fades it in
        SetupWait();                            // the NMI writes it
        fadeIn = palette::kFadeSteps;

        constexpr u8 coinUI[] = {windows::ui + blob::ui::hud_coin, windows::ui + (blob::ui::font + 0), windows::ui + (blob::ui::font + 0)};
        ppu::WriteFromBufferToNameTable({.x = static_cast<u16>(video::viewport_tx() - sizeof(coinUI)), .y = 1}, SIZED_OBJ(coinUI), 0);

        // The view and its lookahead, wherever the camera starts; the rest streams in play.
        mmc3::CallInBlock<level_code_tag>([] { ColMapSeedAt(cameraX >> 4); StreamSeed(0); });
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;   // its flush would split ours mid-address
        mmc3::CallInBlock<level_code_tag>([] { while (StreamColumns(), vramOpCount) FlushVramOps(); });
        ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;

        suppressNmiScroll = false;

        ppu::SetScroll({.x = 0, .y = 0});


        if (ShouldPlay()) {
            mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] {
                audio::TrackPlay(0);
            });
        }

        mmc3::CallInBlock<actor_tag>([] {
            player1.Start();
            player1.actor.horizontalFacingDir = levelSpawnFlags[0] & kSpawnFaceLeft;
#ifdef PLAYER2_SUPPORTED
            player2.Start();
            player2.actor.horizontalFacingDir = levelSpawnFlags[1] & kSpawnFaceLeft;
#endif
        });
        mmc3::Call<FeedOAM>();
        oam::RefreshSprites(OAMBuffer);   /* seed the first frame's sprite snapshot */

        SetupWait();
        ppu::EnableRendering(ppu::ctrl::SPRITE_SIZE | ppu::ctrl::SPRITE_ADDR, ppu::mask::BG_L | ppu::mask::SPRITE_L);

        apu::DisableFrameIRQ();
        apu::DisableDMCIRQ();
    }

    LEVEL_CODE void main() {
        for (;;) {
            InColdBank(EnterLevelSetup);
            irq::EnableInterrupts();
            video::WaitForPresent();   // last real NMI: arms the HUD IRQ that starts the chain
            ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;
            while (!quit && !playerDied) {
                profile_begin(Frame);   // pnes.lua's per-frame sample boundary
                input::PollControllers(&port1, &port2);
                if (port1 & input::START && (port1 ^ lastPort1) & input::START) {
                    paused = !paused;
                }

                if (fadeIn && !(++fadeTick & 1)) palette::Stage(--fadeIn);

                mmc3::Call<UpdateActors>();
                { debug::Zone zone{debug::colour::DARK};   profile(ColMapTrack);   ColMapTrack(cameraX >> 4); }
                { debug::Zone zone{debug::colour::CYAN};   profile(StreamColumns); StreamColumns(); }
                { debug::Zone zone{debug::colour::MAGENTA}; profile(Audio);
                  mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] { audio::Update(); }); }
                { debug::Zone zone{debug::colour::BLUE};   profile(FeedOAM);
                  mmc3::Call<FeedOAM>(); }

                profile_end(Frame);
                video::WaitForPresent();   // untinted rows below the last zone = headroom
            }

            // Stop the IRQ chain and blank the screen, as the title does before setup.
            irq::DisableInterrupts();
            mmc3::AcknowledgeScanlineIRQ();
            ppu::PPUMASK  = 0;
            ppu::PPUCTRL  = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;   // setup and other modes run on NMI
            irq::EnableInterrupts();   // safe: no scanline IRQs while rendering is off
            if (!playerDied) return;

            // Died: no progression, rerun setup from the spawn.
            playerDied = false;
            paused     = false;
            cameraX    = 0;
            cameraY    = 0;
            CoinVramReset();
            player1    = Player{};
#ifdef PLAYER2_SUPPORTED
            player2    = Player{};
#endif
        }
    }

    NI ACTORS void FeedOAM() {
#ifdef PLAYER2_SUPPORTED
        const u8 shuffleBegin = multiplayer ? 4 : 2;
#else
        const u8 shuffleBegin = 2;
#endif

        static_assert(gen::mary_standing::kWidth == 2 && gen::mary_standing::kHeight == 1
                   && gen::mary_walking::kWidth  == 2 && gen::mary_walking::kHeight  == 1,
            "FeedOAM mirrors the player by swapping a pair of slots, which assumes a "
            "2x1 metasprite -- a wider or taller one needs row*kWidth + (kWidth-1-col)");

        constexpr u8 kFlipH = 0x40;

        oam::PopulateFromProvider(OAMBuffer, 1, oam::y, SpriteY, kPlayerSprites);
        oam::PopulateFromProvider(OAMBuffer, 1, oam::x, SpriteX, kPlayerSprites);

        {
            oam::sprite_t* const pair  = &OAMBuffer[1];
            const u8*      const frame = player1.actor.animationFrame;
            if (player1.actor.horizontalFacingDir) {
                pair[0].tile = frame[1];
                pair[1].tile = frame[0];
                pair[0].attributes = kFlipH;
                pair[1].attributes = kFlipH;
            } else {
                pair[0].tile = frame[0];
                pair[1].tile = frame[1];
                pair[0].attributes = 0;
                pair[1].attributes = 0;
            }
        }

#ifdef PLAYER2_SUPPORTED
        if (multiplayer) {
            oam::PopulateFromProvider(OAMBuffer, 1 + kPlayerSprites, oam::y, SpriteY2, kPlayerSprites);
            oam::PopulateFromProvider(OAMBuffer, 1 + kPlayerSprites, oam::x, SpriteX2, kPlayerSprites);
            oam::sprite_t* const pair  = &OAMBuffer[1 + kPlayerSprites];
            const u8*      const frame = player2.actor.animationFrame;
            if (player2.actor.horizontalFacingDir) {
                pair[0].tile = frame[1];
                pair[1].tile = frame[0];
                pair[0].attributes = kFlipH;
                pair[1].attributes = kFlipH;
            } else {
                pair[0].tile = frame[0];
                pair[1].tile = frame[1];
                pair[0].attributes = 0;
                pair[1].attributes = 0;
            }
        }
#endif
    }

    // Drains StreamColumns' batch: the NMI's job in play, setup's while it draws.
    FIXED void FlushVramOps() {
        if (const u8 n = vramOpCount) SHADOW(ppu::PPUMASK) {
            ppu::PPUMASK = 0;
            u8 d = 0;   // runs take their tiles from VramData in order
#ifdef TARGET_NES
            ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::POLARITY;   // runs go down a column
            for (u8 i = 0; i < n; ++i) {
                (void)tech::peek(ppu::raw::PPUSTATUS);
                tech::poke(ppu::raw::PPUADDR, VramOpHi[i]);
                tech::poke(ppu::raw::PPUADDR, VramOpLo[i]);
                const u8 len = VramOpLen[i];
                if (!len) { tech::poke(ppu::raw::PPUDATA, VramOpVal[i]); continue; }
                const u8 end = static_cast<u8>(d + len);
                do { tech::poke(ppu::raw::PPUDATA, VramData[d]); } while (++d != end);
            }
            ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;   // back to +1; pattern-table bits untouched
#else
            for (u8 i = 0; i < n; ++i) {
                const vec2<u16> p{VramOpX[i], VramOpY[i]};
                if (VramOpLen[i]) { ppu::WriteFromBufferToNameTable(p, VramData + d, VramOpLen[i], 1); d = static_cast<u8>(d + VramOpLen[i]); }
                else              ppu::WriteSingleToAttributeTable(p, VramOpVal[i]);
            }
#endif
            vramOpCount = 0;
        }
    }

    FIXED void nmi_handler() {
        lastPort1 = port1; lastPort2 = port2;
        oam::RefreshSprites(OAMBuffer);

        rasterCameraX = cameraX;
        rasterCameraY = cameraY;
        hudScroll = ppu::CartesianToScroll(
            {.x = rasterCameraX, .y = static_cast<u16>(kHudSplitRow + rasterCameraY)});

        FlushVramOps();

        if (CoinVramLen) SHADOW(ppu::PPUMASK) {
            ppu::PPUMASK = 0;
            for (u8 i = 0; i < CoinVramLen; i += kCoinVramRec)
                ppu::WriteFromBufferToNameTable(static_cast<u16>((CoinVram[i] << 8) | CoinVram[i + 1]),
                                                &CoinVram[i + 2], 2, 0);
            for (u8 i = 0; i < CoinAttrLen; ++i)
#ifdef TARGET_NES
                ppu::WriteSingleToAttributeTable(CoinAttr[i].addr, CoinAttr[i].value);
#else
                ppu::WriteSingleToAttributeTable(CoinAttr[i].pos, CoinAttr[i].value);
#endif
        }
        CoinVramReset();

        if (palette::pending) SHADOW(ppu::PPUMASK) {   // IRQ vblank starts a row early
            ppu::PPUMASK = 0;
            palette::Flush();
        }

        if (!suppressNmiScroll) ppu::SetScroll({.x = 0, .y = 0});
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400

#ifdef TARGET_NDS
        nextBlankRow = 0;
#endif
        pIRQ = irq_handler;   // next IRQ is the HUD split, whichever path got us here
        mmc3::ScheduleScanlineIRQ(HudSplitMMC3(), {.x = 0, .y = kHudSplitRow});
    }

    static FIXED void VBlankIrqHandler() {
        mmc3::AcknowledgeScanlineIRQ();
        frameCounter = static_cast<u16>(frameCounter + 1);   // NMI wrapper's jobs, now ours
        nmi_handler();
#ifdef TARGET_NES
        irq::nmi_done = true;
#endif
    }

    FIXED void irq_handler() {
        mmc3::AcknowledgeScanlineIRQ();
#ifdef TARGET_NDS
        if (nextBlankRow) {
            tech::SpinWait(HUDSplitDelay());
            ApplyLowerPanelBlank();
            return;
        }
#endif
        ApplyHudSplit();
    }

    static oam::oam_t Clear(const u16) {
        return ParkedSpriteY();
    }

    static oam::oam_t Zero(const u16) {
        return 0;
    }

    static oam::oam_t SpriteY(const u16 i)  { return AdjustSpriteY(&player1.actor, i); }
    static oam::oam_t SpriteX(const u16 i)  { return AdjustSpriteX(&player1.actor, i); }
#ifdef PLAYER2_SUPPORTED
    static oam::oam_t SpriteY2(const u16 i) { return AdjustSpriteY(&player2.actor, i); }
    static oam::oam_t SpriteX2(const u16 i) { return AdjustSpriteX(&player2.actor, i); }
#endif

    static i16 ClampRow(const u16 y) {
        if (y & 0x8000) return 0;
        const i16 r = static_cast<i16>(y >> 4) - kHudRows;
        if (r < 0) return 0;
        return r < levelHeight ? r : levelHeight - 1;
    }

    static FIXED void ApplyHudSplit() {
#ifdef TARGET_NES
        // Writes 1-2 only stage t; 3 (fine X) and 4 (t->v) show at once, so both wait for hblank.
        const u8 x = hudScroll.data[2], lo = hudScroll.data[3];
        ppu::PPUCTRL = ppu::PPUCTRL & 0xFC | hudScroll.data[0] >> 2;
        (void)tech::peek(ppu::raw::PPUSTATUS);
        tech::poke(ppu::raw::PPUADDR,   hudScroll.data[0]);
        tech::poke(ppu::raw::PPUSCROLL, hudScroll.data[1]);
        tech::SpinWait(HUDSplitDelay());
        tech::poke(ppu::raw::PPUSCROLL, x);
        tech::poke(ppu::raw::PPUADDR,   lo);
#else
        ppu::StageScroll(hudScroll);
        ppu::LatchScroll(hudScroll);
#endif

        mmc3::SwitchCHRBank<mmc3::BankOf<blob::staticLevelTiles::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400

#ifdef TARGET_NDS
        nextBlankRow = kLowerPanelRow;
        mmc3::ScheduleScanlineIRQ(0, {0, kLowerPanelRow});
#else
        ScheduleVBlankIrq();
#endif
    }

#ifdef TARGET_NDS
    static FIXED void ApplyLowerPanelBlank() {
        ppu::SetScroll({kBlankPlaneX, kBlankPlaneY});

        const u16 next = static_cast<u16>(nextBlankRow + kBlankRows);
        if (next < video::viewport_py()) {
            nextBlankRow = next;
            mmc3::ScheduleScanlineIRQ(0, {0, next});
        } else {
            nextBlankRow = 0;
            ScheduleVBlankIrq();
        }
    }
#endif
}
