// The play mode: one frame of level logic per present, with the raster split
// that keeps the HUD still while the playfield scrolls under it.
#include "level.hpp"

// First: libogc (via save.hpp on GC) #defines FIXED, mmc3.hpp must override it.
#include "../save.hpp"

#include <pnes/apu.hpp>
#include <pnes/mappers/mmc3.hpp>
#include <pnes/extras/raster.hpp>
#include <pnes/audio.hpp>
#include <pnes/input.hpp>
#include <pnes/interrupts.hpp>

#include "../banks.hpp"
#include "../main.hpp"
#include "../types.hpp"

#include "../../chr/chr.h"
#include "../graphics/colours.hpp"
#include "../graphics/palette.hpp"
#include "../graphics/metatiles.hpp"
#include "../graphics/strings.hpp"
#include "../graphics/windows.hpp"

#include "level/collision_map.hpp"
#include "level/levels.hpp"
#include "pnes/logger.hpp"

#include "../../animations/gen/mary_standing.hpp"
#include "../../animations/gen/mary_walking.hpp"
using namespace demo;

namespace demo::level {
    bool paused;

    u8 port1;
    u8 port2;

    u8 lastPort1;
    u8 lastPort2;


    constexpr u8 kHudSplitRow   = kHudPx;
    FIXED static u8 HudSplitMMC3()  { return kHudSplitRow - (video::Is50Hz() ? 6 : 4); }
    FIXED static u8 HUDSplitDelay() { return video::Is50Hz() ? 199 : 15; }

    // The ring's wrap, when it falls inside the playfield: the screen row it
    // lands on (0: none) and the scroll that row resumes at.
    static u16 wrapRow;
    // Latches worked out ahead: a split handler must re-arm before the next
    // row's A12 clock, so no arithmetic after its stores.
    static u8 wrapLatch, wrapVBlankLatch;
    static ppu::scroll_t wrapScroll;

    // Next frame's splits, built by the main loop; the vblank IRQ takes them
    // only once all are written (splitsReady), and keeps the last frame's otherwise.
    static ppu::scroll_t nextHudScroll, nextWrapScroll;
    static u16 nextWrapRow;
    static u8 nextWrapLatch, nextWrapVBlankLatch;
    static atomic bool splitsReady;
    static FIXED void PrepareSplits();

    // One batch: the view's rows, columns, then off-screen rows, each in its bank.
    static void StreamBatch() {
        mmc3::CallInBlock<stream_tag>([] { StreamRows(); });
        mmc3::CallInBlock<cols_tag>([] { StreamCols(); });
        mmc3::CallInBlock<stream_tag>([] { StreamTails(); });
    }

    // Wrap IRQ latch, counted from the HUD split: fires as far ahead of wrapRow
    // as the HUD's IRQ fires ahead of kHudSplitRow, so the same delay lands it.
    FIXED static u8 WrapLatch(const u16 row) {
        return static_cast<u8>(row - kHudSplitRow - (kHudSplitRow - HudSplitMMC3()) - 1 - video::Is50Hz());
    }

#ifdef LEVEL_BLANK_LOWER_PANEL
    // Lower panel scrolls to the bottom-right page, which nothing writes.
    constexpr u16 kLowerPanelRow = video::panel_rect(1).y;                  // DS 192, 3DS 240
    constexpr u16 kBlankPlaneX   = video::viewport_px();                    // DS 256, 3DS 400: right nametables
    constexpr u16 kBlankPlaneY   = PagePx();                                // DS 384, 3DS 480: the bottom pages
#ifdef TARGET_NDS
    constexpr u16 kPlaneBottom   = 512;   // DS BG holds 512px; rows past it alias the top
#else
    constexpr u16 kPlaneBottom   = 2 * video::viewport_py();
#endif
    constexpr u16 kBlankRows     = kPlaneBottom - kBlankPlaneY;             // DS 128, 3DS 480: re-latched until the panel ends

    static atomic u16 nextBlankRow;

    static FIXED void ApplyLowerPanelBlank();
#endif

    static FIXED void ApplyHudSplit();
    static FIXED void WrapIrqHandler();

    // NMI is off in level mode; this IRQ does the vblank work instead.
    // NTSC fires at 236: the interrupt entry and the splits copy run over the
    // last visible rows, so the OAM DMA starts on line 240 (lag frame) or 241.
    // 235 would put a lag frame's DMA inside line 239.
    // PAL's vblank is long enough at 238; not 239, as a one-row slip past 239
    // would miss vblank.
    FIXED static u8 VBlankIrqRow() { return video::Is50Hz() ? 238 : 236; }
    static FIXED void VBlankIrqHandler();

#ifdef TARGET_NES
    // The frame wait in play. If the IRQ chain ever stops (an IRQ armed and
    // never clocked), vblank never comes; after ~3 frames, do its work here:
    // it waits for the vblank flag itself and re-arms the HUD, restarting the chain.
    constexpr u16 kChainWatchdog = 6000;   // spins of ~15 cycles
    static FIXED void WaitForVBlankWork() {
#pragma clang loop unroll(disable)
        for (u16 n = kChainWatchdog; !irq::nmi_done; ) {
            if (!--n) {
                irq::DisableInterrupts();
                VBlankIrqHandler();
                irq::EnableInterrupts();
            }
        }
        irq::nmi_done = false;
    }
#else
    static void WaitForVBlankWork() { video::WaitForPresent(); }
#endif

    // NES counts the latch from the split row; elsewhere y = viewport_py() means VBlank.
    // PAL's split lands a row later, so it counts one less or it misses vblank.
    AI static void ScheduleVBlankIrq(const u16 fromRow) {
        pIRQ = VBlankIrqHandler;
        mmc3::ScheduleScanlineIRQ(static_cast<u8>(VBlankIrqRow() - fromRow - video::Is50Hz()), {.x = 0, .y = video::viewport_py()});
    }

    constexpr u8 kCoinVRAMRec = 4;                   // address hi, lo, then a tile pair
    constexpr u8 kCoinVRAMCap = 8 * kCoinVRAMRec;    // 4 coins, 2 records each
    static u8 CoinVRAM[kCoinVRAMCap];
    static u8 CoinVRAMLen;                  // bytes used

    // A collected coin's attribute byte, rebuilt so its reveal shows in its own palette.
    constexpr u8 kCoinAttrCap = 4;
    static AttrWrite CoinAttr[kCoinAttrCap];
    static u8 CoinAttrLen;

    static void CoinVRAMReset() { CoinVRAMLen = 0; CoinAttrLen = 0; }
    // Coin writes repeat each vblank until every batch queued before them is
    // drained: one still part-drained may hold the coin's old tiles.
    static u8 coinHold;

    // Flush units vblank owes besides the batch, from the disassembly: the
    // palette ~330 cycles; coins ~60, then ~110 a record and ~60 an attribute.
    AI static u8 VBlankExtras() {
        u8 u = palette::pending ? 21 : 0;
        if (CoinVRAMLen) u = static_cast<u8>(u + 4 + (CoinVRAMLen >> 2) * 7 + CoinAttrLen * 4);
        return u;
    }
    static bool suppressNmiScroll;

    ACTORS void CoinVRAMPush(const u16 address, const u8 v0, const u8 v1) {
        if (CoinVRAMLen + kCoinVRAMRec > kCoinVRAMCap) return;
        coinHold = vramBatchesQueued;
        CoinVRAM[CoinVRAMLen++] = static_cast<u8>(address >> 8);
        CoinVRAM[CoinVRAMLen++] = static_cast<u8>(address & 0xFF);
        CoinVRAM[CoinVRAMLen++] = v0;
        CoinVRAM[CoinVRAMLen++] = v1;
    }

    ACTORS void CoinAttrPush(const AttrWrite& w) {
        if (CoinAttrLen >= kCoinAttrCap) return;
        coinHold = vramBatchesQueued;
        CoinAttr[CoinAttrLen] = w;
        ++CoinAttrLen;   // after write: vblank may read it any time
    }



    bool playerDied;
    Player player1;
#ifdef PLAYER2_SUPPORTED
    Player player2;

    SYSMEM bool multiplayer;
#endif

    u16 cameraX;
    u16 cameraY;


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

    static u8 fadeIn;      // darkness still to lift
    static u8 fadeTick;

    // Setup's frame wait: audio keeps ticking so nothing hangs mid-note.
    static COLD void SetupWait() {
        video::WaitForPresent();
        mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] { audio::Update(); });
    }

    static COLD NI void EnterLevelSetup() {
        irq::DisableInterrupts();   // VRAM writes clock A12, so an armed split would fire mid-setup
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

        ppu::Flush((windows::ui + blob::ui::hud_whitespace), 0xff);   // every page: HUD and blank plane
        vramOpCount[0] = vramOpCount[1] = 0;   // drop any batch a previous session left queued
        vramFlushBuf = vramDrainOp = vramDrainData = 0;
        vramBatchesDone = vramBatchesQueued;

        oam::PopulateFromProvider(OAMBuffer, 0, oam::y, Clear, 64);

        oam::PopulateFromProvider(OAMBuffer, 0, oam::attributes, Zero, 64);


        SetupWait();
        CallLevelGraphics([] {
            palette::Set(ppu::BG_0,         SIZED_OBJ(BGColours));
            palette::Set(13,                SIZED_OBJ(hudColours));   // BG palette 3 (HUD), same colours as the title screen's
            palette::Set(ppu::SPRITE_0 + 1, SIZED_OBJ(maryColors));
            ppu::WriteFromBufferToNameTable(
        {.x = static_cast<u16>(video::viewport_tx() - tech::nes_str::length(msg_mary)), .y = HudTileRow()}, SIZED_STR(msg_mary), 0
            );
        });

        palette::Stage(palette::kFadeSteps);   // black; play fades it in
        SetupWait();                            // the NMI writes it
        fadeIn = palette::kFadeSteps;

        constexpr u8 coinUI[] = {windows::ui + blob::ui::hud_coin, windows::ui + (blob::ui::font + 0), windows::ui + (blob::ui::font + 0)};
        ppu::WriteFromBufferToNameTable({.x = static_cast<u16>(video::viewport_tx() - sizeof(coinUI)), .y = static_cast<u16>(HudTileRow() + 1)}, SIZED_OBJ(coinUI), 0);

        // The view and its lookahead, wherever the camera starts; the rest streams in play.
        mmc3::CallInBlock<level_code_tag>([] { ColMapSeedAt(cameraX >> 4); StreamSeed(0); });
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;   // its flush would split ours mid-address
        for (;;) {   // setup draws with rendering off: flush each batch as it's built
            StreamBatch();
            if (!vramOpCount[vramFlushBuf]) break;
            FlushVRAMOps(0xFF);
        }
        ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;

        suppressNmiScroll = false;

        ppu::SetScroll({.x = 0, .y = HudScrollY()});
        PrepareSplits();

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
            mmc3::AcknowledgeScanlineIRQ();   // drop whatever setup's NMIs armed; the next NMI re-arms it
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
                { profile(ColMapTrack);   ColMapTrack(cameraX >> 4); }
                { profile(Audio);
                  mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] { audio::Update(); }); }
                { profile(FeedOAM);
                  mmc3::Call<FeedOAM>(); }
                PrepareSplits();
                profile_end(Frame);   // the frame's own work is done: streaming fills what's left

                // Last, so a long batch can't hold the frame back: it stops at
                // vblank and goes up at the next one.
                vblankReserve = VBlankExtras();
                { profile(StreamPrepare); mmc3::CallInBlock<ring_tag>([] { StreamPrepare(); }); }
                { profile(StreamColumns); StreamBatch(); }
                WaitForVBlankWork();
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
            CoinVRAMReset();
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
        constexpr u8 shuffleBegin = 2;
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

    // Drains the oldest batch while its ops fit in units; the rest resumes next
    // time. The NMI's job in play, setup's while it draws.
    FIXED void FlushVRAMOps(u8 units) {
        const u8 fb = vramFlushBuf;   // batches drain in the order they were queued
        if (const u8 n = vramOpCount[fb]) SHADOW(ppu::PPUMASK) {
            ppu::PPUMASK = 0;
            u8 i = vramDrainOp;
            u8 d = vramDrainData;   // runs take their tiles from VRAMData in order
            const u8* const opLen = VRAMOpLen[fb];
            const u8* const opVal = VRAMOpVal[fb];
            const u8* const data  = VRAMData[fb];
#ifdef TARGET_NES
            const u8 across = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;
            const u8 down   = across | ppu::ctrl::POLARITY;
            u8 ctrl = down;
            ppu::PPUCTRL = ctrl;
            (void)tech::peek(ppu::raw::PPUSTATUS);   // address writes stay paired from here
            for (; i < n; ++i) {
                const u8 len = opLen[i];
                const u8 cost = len ? static_cast<u8>((len & ~kVRAMHoriz) + kRunCost) : kAttrCost;
                if (cost > units) break;
                units = static_cast<u8>(units - cost);
                if (len) {   // +32 down a column, +1 across a row
                    const u8 want = len & kVRAMHoriz ? across : down;
                    if (want != ctrl) ppu::PPUCTRL = ctrl = want;
                }
                tech::poke(ppu::raw::PPUADDR, VRAMOpHi[fb][i]);
                tech::poke(ppu::raw::PPUADDR, VRAMOpLo[fb][i]);
                if (!len) { tech::poke(ppu::raw::PPUDATA, opVal[i]); continue; }
                const u8 end = static_cast<u8>(d + (len & ~kVRAMHoriz));
                do { tech::poke(ppu::raw::PPUDATA, data[d]); } while (++d != end);
            }
            ppu::PPUCTRL = across;   // back to +1; pattern-table bits untouched
#else
            for (; i < n; ++i) {
                const vec2<u16> p{VRAMOpX[fb][i], VRAMOpY[fb][i]};
                const u8 len = opLen[i];
                const u8 cost = len ? static_cast<u8>((len & ~kVRAMHoriz) + kRunCost) : kAttrCost;
                if (cost > units) break;
                units = static_cast<u8>(units - cost);
                if (len) {
                    const u8 k = static_cast<u8>(len & ~kVRAMHoriz);
                    if (opVal[i]) {   // attribute bytes across
                        for (u8 j = 0; j < k; ++j)
                            ppu::WriteSingleToAttributeTable({static_cast<u16>(p.x + j * 4), p.y}, data[d + j]);
                    } else {
                        ppu::WriteFromBufferToNameTable(p, data + d, k, len & kVRAMHoriz ? 0 : 1);
                    }
                    d = static_cast<u8>(d + k);
                }
                else ppu::WriteSingleToAttributeTable(p, opVal[i]);
            }
#endif
            if (i == n) {   // done: the other batch is next
                i = d = 0;
                vramOpCount[fb] = 0;
                vramFlushBuf = static_cast<u8>(fb ^ 1);
                ++vramBatchesDone;
            }
            vramDrainOp   = i;
            vramDrainData = d;
        }
    }

    FIXED void nmi_handler() {
        // PPU-free work first: NTSC arrives while line 239 still draws (VBlankIrqRow).
        lastPort1 = port1; lastPort2 = port2;
#ifdef LEVEL_BLANK_LOWER_PANEL
        nextBlankRow = 0;
#endif
        if (splitsReady) {   // a copy only: vblank time belongs to the VRAM writes
            hudScroll  = nextHudScroll;
            wrapScroll = nextWrapScroll;
            wrapRow    = nextWrapRow;
            wrapLatch       = nextWrapLatch;
            wrapVBlankLatch = nextWrapVBlankLatch;
            splitsReady = false;
        }
        oam::RefreshSprites(OAMBuffer);
#ifdef TARGET_NES
        // Sprite fetches can clock the IRQ early: no writes or HUD arm before vblank.
        // On time this passes at once; a read that eats the flag costs a frame, no more.
#pragma clang loop unroll(disable)
        while (!(tech::peek(ppu::raw::PPUSTATUS) & 0x80)) {}
#endif

        const u8 owed = VBlankExtras();   // before the palette's flush clears pending
        if (palette::pending) SHADOW(ppu::PPUMASK) {   // IRQ vblank starts a row early
            ppu::PPUMASK = 0;
            palette::Flush();
        }

        {   // what's left of vblank once the palette and coins are paid for
#ifdef TARGET_NES
            const u8 cap = video::Is50Hz() ? kVBlankUnitsPAL : kVBlankUnits;
            FlushVRAMOps(cap > owed ? static_cast<u8>(cap - owed) : 0);
#else
            (void)owed;
            FlushVRAMOps(0xFF);
#endif
        }

        if (CoinVRAMLen) SHADOW(ppu::PPUMASK) {
            ppu::PPUMASK = 0;
            for (u8 i = 0; i < CoinVRAMLen; i += kCoinVRAMRec)
                ppu::WriteFromBufferToNameTable(static_cast<u16>((CoinVRAM[i] << 8) | CoinVRAM[i + 1]),
                                                &CoinVRAM[i + 2], 2, 0);
            for (u8 i = 0; i < CoinAttrLen; ++i)
#ifdef TARGET_NES
                ppu::WriteSingleToAttributeTable(CoinAttr[i].addr, CoinAttr[i].value);
#else
                ppu::WriteSingleToAttributeTable(CoinAttr[i].pos, CoinAttr[i].value);
#endif
        }
        if (static_cast<i8>(vramBatchesDone - coinHold) >= 0) CoinVRAMReset();

        // Armed after the writes: one stepping VRAM past $2FFF (the bottom-right
        // page's last attribute row) raises A12 and would clock the counter early.
        pIRQ = irq_handler;   // next IRQ is the HUD split, whichever path got us here
        mmc3::ScheduleScanlineIRQ(HudSplitMMC3(), {.x = 0, .y = kHudSplitRow});

        if (!suppressNmiScroll) ppu::SetScroll({.x = 0, .y = HudScrollY()});
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400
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
#ifdef LEVEL_BLANK_LOWER_PANEL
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

    // The playfield starts at ringY in the top pages; past the ring's bottom it
    // wraps to the ring's top, at screen row w.
    static FIXED void PrepareSplits() {
        splitsReady = false;
        u16 ringY = cameraY;
        while (ringY >= RingPx()) ringY -= RingPx();
        const u16 bottom = static_cast<u16>(kHudPx + PlayfieldPx());
        const u16 w      = static_cast<u16>(kHudPx + RingPx() - ringY);
        u16 row = 0;
        if (w < bottom) {
            if (kWrapCopies && w <= kHudPx + kCopyBand) {
                ringY = static_cast<u16>(ringY + PagePx());   // last slot's copy; hardware wraps on into the top
            } else if (!(kWrapCopies && w >= bottom - kCopyBand)) {   // else hardware wraps into slot 0's copy
                row = w;
                nextWrapScroll = ppu::CartesianToScroll({.x = cameraX, .y = 0});
            }
        }
        nextWrapRow   = row;
        nextWrapLatch       = WrapLatch(row);
        nextWrapVBlankLatch = static_cast<u8>(VBlankIrqRow() - row - video::Is50Hz());
        nextHudScroll = ppu::CartesianToScroll({.x = cameraX, .y = ringY});
        splitsReady   = true;   // last: the IRQ may land anywhere above
    }

    // After the playfield's last split at fromRow: blank the lower panel, or wait for vblank.
    AI static void AfterPlayfieldSplit(const u16 fromRow) {
#ifdef LEVEL_BLANK_LOWER_PANEL
        (void)fromRow;
        pIRQ = irq_handler;
        nextBlankRow = kLowerPanelRow;
        mmc3::ScheduleScanlineIRQ(0, {0, kLowerPanelRow});
#else
        ScheduleVBlankIrq(fromRow);
#endif
    }

    static FIXED void ApplyHudSplit() {
        // Scroll and level tiles land together; HUDSplitDelay times both.
        raster::MidFrameScroll(hudScroll, HUDSplitDelay(), mmc3::chr3Control,
                               mmc3::BankOf<blob::staticLevelTiles::__lma>());   // R3, PPU $0400

        if (const u16 row = wrapRow) {
            pIRQ = WrapIrqHandler;
            mmc3::ScheduleScanlineIRQ(wrapLatch, {0, row});
            return;
        }
        AfterPlayfieldSplit(kHudSplitRow);
    }

    // The ring's wrap: back to its top row, timed as the HUD split is.
    static FIXED void WrapIrqHandler() {
        mmc3::AcknowledgeScanlineIRQ();
        raster::MidFrameScroll(wrapScroll, HUDSplitDelay(), mmc3::chr3Control,
                               mmc3::BankOf<blob::staticLevelTiles::__lma>());   // unchanged; the commit needs one
#ifdef LEVEL_BLANK_LOWER_PANEL
        AfterPlayfieldSplit(wrapRow);
#else
        pIRQ = VBlankIrqHandler;
        mmc3::ScheduleScanlineIRQ(wrapVBlankLatch, {.x = 0, .y = video::viewport_py()});
#endif
    }

#ifdef LEVEL_BLANK_LOWER_PANEL
    static FIXED void ApplyLowerPanelBlank() {
        ppu::SetScroll({kBlankPlaneX, kBlankPlaneY});

        const u16 next = static_cast<u16>(nextBlankRow + kBlankRows);
        if (next < video::viewport_py()) {
            nextBlankRow = next;
            mmc3::ScheduleScanlineIRQ(0, {0, next});
        } else {
            nextBlankRow = 0;
            ScheduleVBlankIrq(kHudSplitRow);
        }
    }
#endif
}
