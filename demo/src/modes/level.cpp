// The play mode: one frame of level logic per present, with the raster split
// that keeps the HUD still while the playfield scrolls beside it.
#include "level.hpp"

// First: libogc (via save.hpp on GC) #defines FIXED, mmc3.hpp must override it.
#include "../save.hpp"
#include "../tracks.hpp"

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
#include "../graphics/animation.hpp"

#include "level/collision_map.hpp"
#include "level/levels.hpp"
#include "pnes/extras/debug/emphasis.hpp"
#include "pnes/logger.hpp"

#include "../../animations/gen/mary_standing.hpp"
#include "../../animations/gen/mary_walking.hpp"
#include "../../ui/impl/buttons.hpp"   // DrawTextBox: the pause frame
#include "../../ui/impl/sounds.hpp"    // the pause's effects
#include "../../ui/impl/singleChoice.hpp"   // the pause menu's arrow
#include "../gamecontrol.hpp"          // LEAVE LEVEL: back to the title
#include STRCAT(../../gen/pause/GEN_TARGET_DIR/pause.hpp)
using namespace demo;

namespace demo::level {
    u8 port1;
    u8 port2;

    u8 lastPort1;
    u8 lastPort2;


    constexpr u8 kHudSplitRow   = kPlayfieldTop;   // the playfield split: under the HUD, or row 0 on dual-screen
    constexpr u8 kHudSplitLeadBase  = 4;
    constexpr u8 kHudSplitLeadPAL   = 5;
    constexpr u8 kHudSplitDelayBase = 15;
    constexpr u8 kHudSplitDelayPAL  = 24;
    // PAL's HUD IRQ spins this long first: staging before line 30's dot 257 would
    // copy the playfield's page bit into the HUD's last rows.
    constexpr u8 kHudStageSpinPAL   = 49;
    // The wrap has no pre-spin, so its delay covers it.
    constexpr u8 kWrapSplitDelayPAL = 92;
    // PAL's split lands a row later, so latches count one less.
    constexpr u8 kSplitSlipBase     = 0;
    constexpr u8 kSplitSlipPAL      = 1;
    FIXED static constexpr u8 HudSplitMMC3()  { return kHudSplitRow - ByRegion(kHudSplitLeadBase, kHudSplitLeadPAL); }
    FIXED static constexpr u8 HUDSplitDelay() { return ByRegion(kHudSplitDelayBase, kHudSplitDelayPAL); }
    AI static constexpr u8 SplitSlip()        { return ByRegion(kSplitSlipBase, kSplitSlipPAL); }
    FIXED static constexpr u8 WrapSplitDelay() { return ByRegion(kHudSplitDelayBase, kWrapSplitDelayPAL); }

    // The ring's wrap, when it falls inside the playfield: the screen row it
    // lands on (0: none) and the scroll that row resumes at.
    static u16 wrapRow;
    // Latches worked out ahead: a split handler must re-arm before the next
    // row's A12 clock, so no arithmetic after its stores.
    static u8 wrapLatch, wrapVBlankLatch;
    static ppu::scroll_t wrapScroll;

#ifdef TARGET_NES
    // A wrap too close under the HUD split for its own IRQ: the HUD handler
    // spins to it instead. wrapSpin is the SpinWait count; 0: no spin.
    static u16 wrapSpin, nextWrapSpin;
    // Cycles from the HUD's $2005 commit to the spin path's, less the spin.
    // Counted off the disassembly: re-count if ApplyHudSplit's codegen changes.
    constexpr u16 kWrapSpinOverhead = 220;
    constexpr u8  kWrapSpinHiZero   = 4;    // a zero high byte takes the longer test
    constexpr u8  kWrapSpinDelay    = 15;   // the spin commit's MidFrameScroll delay
    // Spin when the wrap's IRQ latch would fall under 1.
    FIXED static constexpr u8 WrapSpinMaxRows() {
        return static_cast<u8>(kHudSplitRow - HudSplitMMC3() + 1 + SplitSlip());
    }
    // Fewer rows than the overhead covers; the slot copy takes those.
    AI static constexpr u8 WrapSpinMinRows() { return ByRegion<u8>(2, 3); }
    // Cycles a row: NTSC 341/3, PAL 341/3.2.
    AI static u16 RowsToCycles(const u8 rows) {
        return video::Is50Hz() ? static_cast<u16>((rows * 1705u + 8) / 16)
                               : static_cast<u16>((rows * 341u + 1) / 3);
    }
#endif

    // Next frame's splits, built by the main loop; the vblank IRQ takes them
    // only once all are written (splitsReady), and keeps the last frame's otherwise.
    static ppu::scroll_t nextHudScroll, nextWrapScroll;
    static u16 nextWrapRow;
    static u8 nextWrapLatch, nextWrapVBlankLatch;
    static atomic bool splitsReady;
    static FIXED void PrepareSplits();

    static bool stopTrack;   // LEAVE LEVEL: the title starts silent, as at boot
    static u8 playTrack;     // a track to start, plus one; 0 for none

    // A frame of the engine, then any effect posted since; runs inside the audio banks.
    AI static inline void AudioFrame() {
        if (stopTrack) {
            stopTrack = false;
            audio::TrackStop();
        }
        if (const u8 t = playTrack) {
            playTrack = 0;
            audio::TrackPlay(static_cast<u8>(t - 1));
        }
        audio::Update();
        if (const u8 queued = ui::impl::pendingSfx) {
            ui::impl::pendingSfx = 0;
            if (ui::impl::SfxEnabled())
                audio::SfxPlay(static_cast<u8>(queued - 1), ui::impl::kSfxChannel, ui::impl::SfxLevel());
        }
    }

    // The frame's stream unit, built in the stream bank.
    static void StreamBuild() {
        mmc3::CallInBlock<stream_tag>([] { StreamFrame(); });
    }

    // Wrap IRQ latch, counted from the HUD split: fires as far ahead of wrapRow
    // as the HUD's IRQ fires ahead of kHudSplitRow, so the same delay lands it.
    FIXED static u8 WrapLatch(const u16 row) {
        return static_cast<u8>(row - kHudSplitRow - (kHudSplitRow - HudSplitMMC3()) - 1 - SplitSlip());
    }

#ifdef LEVEL_HUD_LOWER_PANEL
    // Lower panel: the HUD band, then the bottom-right page, which nothing writes.
    constexpr u16 kLowerPanelRow = video::panel_rect(1).y;                  // DS 192, 3DS 240
    constexpr u16 kBlankPlaneX   = video::viewport_px();                    // DS 256, 3DS 400: right nametables
    constexpr u16 kBlankPlaneY   = PagePx();                                // DS 384, 3DS 480: the bottom pages
#ifdef TARGET_NDS
    constexpr u16 kPlaneBottom   = 512;   // DS BG holds 512px; rows past it alias the top
#else
    constexpr u16 kPlaneBottom   = 2 * video::viewport_py();
#endif
    constexpr u16 kBlankRows     = kPlaneBottom - kBlankPlaneY;             // DS 128, 3DS 480: re-latched until the panel ends

    static atomic u16 nextLowerRow;   // the lower panel's next split; 0: the playfield's

    static FIXED void ApplyLowerPanel();
#endif

    static FIXED void ApplyHudSplit();
    static FIXED void WrapIrqHandler();
#ifdef TARGET_NES
    static FIXED void HudIrqPAL();
#endif

    // NMI is off in level mode; this IRQ does the vblank work instead.
    // NTSC fires at 236: the interrupt entry and the splits copy run over the
    // last visible rows, so the OAM DMA starts on line 240 (lag frame) or 241.
    // 235 would put a lag frame's DMA inside line 239.
    // PAL's vblank is long enough at 238; not 239, as a one-row slip past 239
    // would miss vblank.
    constexpr u8 kVBlankIrqRowBase = 236;
    constexpr u8 kVBlankIrqRowPAL  = 238;
    FIXED static constexpr u8 VBlankIrqRow() { return ByRegion(kVBlankIrqRowBase, kVBlankIrqRowPAL); }
    static FIXED void VBlankIrqHandler();

#ifdef TARGET_NES
    // The frame wait in play. If the IRQ chain ever stops (an IRQ armed and
    // never clocked), vblank never comes; after ~3 frames NMI takes the next
    // one, whose work re-arms the HUD and restarts the chain.
    constexpr u16 kChainWatchdog = 6000;   // spins of ~15 cycles
    static FIXED void WaitForVBlankWork() {
        bool resync = false;
#pragma clang loop unroll(disable)
        for (u16 n = kChainWatchdog; !irq::nmi_done; ) {
            if (!--n) {
                resync = true;
                ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;
            }
        }
        irq::nmi_done = false;
        if (resync) ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;   // back on the chain
    }
#else
    static void WaitForVBlankWork() { video::WaitForPresent(); }
#endif

    // NES counts the latch from the split row; elsewhere y = viewport_py() means VBlank.
    AI static void ScheduleVBlankIrq(const u16 fromRow) {
        pIRQ = VBlankIrqHandler;
        mmc3::ScheduleScanlineIRQ(static_cast<u8>(VBlankIrqRow() - fromRow - SplitSlip()), {.x = 0, .y = video::viewport_py()});
    }

    constexpr u8 kCoinVRAMRec = 4;                   // address hi, lo, then a tile pair
    constexpr u8 kCoinVRAMCap = 8 * kCoinVRAMRec;    // 4 coins, 2 records each
    static u8 CoinVRAM[kCoinVRAMCap];
    static u8 CoinVRAMLen;                  // bytes used

    // A collected coin's attribute byte, rebuilt so its reveal shows in its own palette.
    constexpr u8 kCoinAttrCap = 4;
    static AttrWrite CoinAttr[kCoinAttrCap];
    static u8 CoinAttrLen;

    // Coin writes go up once, after the vblank's stream unit: a unit is built
    // from the collision window, which already holds the reveal.
    static void CoinVRAMReset() { CoinVRAMLen = 0; CoinAttrLen = 0; }

    // The HUD's coin digits: latest wins, written with a coin's writes.
    static u16 HudCoinsAddr;
    static u8  HudCoins[2];
    static bool HudCoinsDirty;

    // The coin row DrawHud writes: icon, then the two digits, at the right edge.
    static vec2<u16> HudCoinsPos() {
        return {.x = static_cast<u16>(HudRightTx() - 3), .y = static_cast<u16>(HudTileRow() + 1)};
    }

    ACTORS void HudCoinsPush(const u8 tens, const u8 ones) {
        const vec2<u16> pos = HudCoinsPos();
        HudCoinsAddr = ppu::CartesianToAddress({static_cast<u16>(pos.x + 1), pos.y});   // past the icon
        HudCoins[0]  = tens;
        HudCoins[1]  = ones;
        HudCoinsDirty = true;   // last: vblank may read it any time
    }
    static bool suppressNmiScroll;

    ACTORS void CoinVRAMPush(const u16 address, const u8 v0, const u8 v1) {
        const u8 n = CoinVRAMLen;
        if (n + kCoinVRAMRec > kCoinVRAMCap) return;
        CoinVRAM[n]     = static_cast<u8>(address >> 8);
        CoinVRAM[n + 1] = static_cast<u8>(address & 0xFF);
        CoinVRAM[n + 2] = v0;
        CoinVRAM[n + 3] = v1;
        CoinVRAMLen = static_cast<u8>(n + kCoinVRAMRec);   // last: vblank takes whole records only
    }

    ACTORS void CoinAttrPush(const AttrWrite& w) {
        if (CoinAttrLen >= kCoinAttrCap) return;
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
    constexpr u8 kFadeFrames = 4;   // frames per fade step; a power of two
    static u8 pauseFade;   // nonzero: fading out to pause, at this darkness next
    static bool resuming;  // fading back in from pause: play holds still

    // Death freezes play this long, the Die song playing, before the fade: 2s for now, tune by ear.
    AI static constexpr u8 DeathHoldFrames() { return demo::ByRegion<u8>(120, 100, 60, 50); }
    static bool dying;     // frozen on a death, the hold not yet run out
    static u8 deathHold;   // frames still to hold

    // Setup's frame wait: audio keeps ticking so nothing hangs mid-note.
    static COLD void SetupTick() {
        mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] { AudioFrame(); });
    }

    static COLD void SetupWait() {
        video::WaitForPresent();
        SetupTick();
    }

    // Long VRAM work: NMI stays on but touches nothing, so a frame's audio is ticked between writes.
    static FIXED void QuietNmi() {}

    static COLD void TickIfFramePassed() {
#ifdef TARGET_NES
        if (irq::nmi_done) {
            irq::nmi_done = false;
            SetupTick();
        }
#endif
    }

    // NMI off for the swap: the pointer is two bytes.
    static COLD void SetNmi(void (*const handler)()) {
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;
        pNMI = handler;
        ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;
    }

    // The loaded level's windows (animation::Load). The HUD reads only ui's first
    // KiB, so R3 alone switches at the split; R2, R4 and R5 are the level's all frame.
    static_assert(blob::ui::font + 0x3b < blob::ui::__lma / 16 + 64 && blob::ui::hud_coin < blob::ui::__lma / 16 + 64 &&
                  blob::ui::hud_whitespace < blob::ui::__lma / 16 + 64,
                  "the HUD's tiles must stay in ui's first KiB: only R3 switches at the HUD split");
    AI static inline void BankLevelSprites() {
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::normalSprites::__lma>()>(mmc3::chr0Control);     // R0, PPU $1000, 2 KiB

        constexpr u32 padLma = blob::normalSprites::__lma + blob::normalSprites::__size;
        static_assert(padLma + 2 * mmc3::kChrBankSize <= blob::dynamicLevelTiles::__lma,
                      "R1 runs past normalSprites into the next entry: give "
                      "PPU $1800-$1FFF an entry of its own, or re-point it");
        mmc3::SwitchCHRBank<mmc3::BankOf<padLma>()>(mmc3::chr1Control);
    }

    static COLD void BankLevelChr() {
        animation::BankOuter();                                                   // R2, R5
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);  // R3, PPU $0400: the HUD's until the split
        mmc3::SwitchCHRBank(mmc3::chr4Control, animation::bank[2]);               // R4, PPU $0800
        BankLevelSprites();
        mmc3::SetMirroring(false);
    }

    // Every page blank: the HUD's and the coin layer's ground.
    static COLD void ClearLevelPlanes() {
        ppu::Flush((windows::ui + blob::ui::hud_whitespace), 0xff);
        // Layered: the coin layer starts as air. Guarded, as one layer would fold it over the HUD.
        if constexpr (video::layer_count() > 1)
            ppu::Flush(Metatiles_UL[0], 0, kCoinLayer);   // metatile 0: the dynamic plane's "none"
    }

    static COLD void DrawHud() {
        CallLevelGraphics([] {
            ppu::WriteFromBufferToNameTable(
        {.x = static_cast<u16>(HudRightTx() - tech::nes_str::length(msg_mary)), .y = HudTileRow()}, SIZED_STR(msg_mary), 0
            );
        });
        constexpr u8 coinUI[] = {windows::ui + blob::ui::hud_coin, windows::ui + (blob::ui::font + 0), windows::ui + (blob::ui::font + 0)};
        static_assert(sizeof(coinUI) == 3, "HudCoinsPos assumes icon + two digits");
        ppu::WriteFromBufferToNameTable(HudCoinsPos(), SIZED_OBJ(coinUI), 0);
    }

    // The draw window around the camera, a unit at a time. NMI off: its upload would split ours.
    // Setup seeds the collision window too; a resume keeps the one play left.
    static COLD void DrawPlayWindow(const bool seedColMap) {
        mmc3::CallInBlock<level_code_tag>([seedColMap] {
            if (seedColMap) ColMapSeedAt(cameraX >> 4);
            StreamSeed();
        });
        for (;;) {
            StreamBuild();
            if (!StreamUnitReady()) break;   // the window is drawn
            UploadStreamUnit();
            TickIfFramePassed();   // setup runs NMI off: never fires there
        }
    }

    static COLD NI void SetLevelPalettes() {
        CallLevelGraphics([] {
            palette::Set(ppu::BG_0,         SIZED_OBJ(BGColours));
            palette::Set(13,                SIZED_OBJ(hudColours));   // BG palette 3 (HUD), same colours as the title screen's
            palette::Set(ppu::SPRITE_0 + 1, SIZED_OBJ(maryColors));
            palette::Set(ppu::SPRITE_1 + 1, SIZED_OBJ(hudColours));   // the pause arrow
        });
    }

    // The splits, the track and the players: setup's last steps, cold or warm.
    static COLD NI void BeginPlay() {
        PrepareSplits();

        if (ShouldPlay()) {
            mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] {
                audio::TrackPlay(track::overworld);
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
    }

    static COLD NI void EnterLevelSetup() {
        irq::DisableInterrupts();   // VRAM writes clock A12, so an armed split would fire mid-setup
        suppressNmiScroll = true;   // see ::suppressNmiScroll's own comment
        pNMI = nmi_handler;
        pIRQ = irq_handler;
        frameCounter = 0;   // animation starts on frame 0

        SetupWait();

        const bool levelLoaded = mmc3::CallInBlock<level_code_tag>([] {
            return LoadLevel(0);
        });

        if (!levelLoaded) {
            irq::reset();    // spin reset on NES, exit on SDL3
        }
        BankLevelChr();   // the windows LoadLevel read
        mmc3::CallInBlock<actor_tag>([] { PlacePlayers(); });   // sets cameraX for the draw below

        ClearLevelPlanes();

        oam::PopulateFromProvider(OAMBuffer, 0, oam::y, Clear, 64);

        oam::PopulateFromProvider(OAMBuffer, 0, oam::attributes, Zero, 64);


        SetupWait();
        SetLevelPalettes();

        palette::Stage(palette::kFadeSteps);   // black; play fades it in
        SetupWait();                            // the NMI writes it
        fadeIn = palette::kFadeSteps;

        DrawHud();

        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;
        ringColOff = 0;         // the title's origin doesn't outlive its preview
#ifdef TARGET_NES
        introEase  = false;
#endif
        DrawPlayWindow(true);   // wherever the camera starts
        ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;

        suppressNmiScroll = false;

        ppu::SetScroll({.x = 0, .y = HudScrollY()});
        BeginPlay();
        mmc3::Call<FeedOAM>();
        oam::RefreshSprites(OAMBuffer);   /* seed the first frame's sprite snapshot */

        SetupWait();
        ppu::EnableRendering(ppu::ctrl::SPRITE_SIZE | ppu::ctrl::SPRITE_ADDR, ppu::mask::BG_L | ppu::mask::SPRITE_L);

        apu::DisableFrameIRQ();
        apu::DisableDMCIRQ();
    }

#ifdef TARGET_NES
    // --- Warm entry ----------------------------------------------------------
    atomic bool warmReady;
    static bool warmEntry;   // main: the title handed over a running frame

    u8 entryStep;

    // Vblank, OPTIONS' page in BL going unseen: the level's row under the view
    // (the slide shows it under the band's edge), then the HUD, where play reads it.
    COLD NI void WriteEntryStep() {
        if (entryStep == 0) {
            ppu::WriteFromBufferToNameTable(NtAddr(0, PageRows()), previewBelow, 32, 0);
            for (u8 x = 0; x < 8; ++x)
                ppu::WriteSingleToAttributeTable(AtAddr(static_cast<u16>(x * 4), PageRows()), previewBelow[32 + x]);
        } else if (entryStep < 3) {   // the HUD band's rows, a pair a frame
            const u16 r = static_cast<u16>(HudTileRow() + (entryStep - 1) * 2);
            ppu::WriteRepeatedToNameTable(NtAddr(0, r), windows::ui + blob::ui::hud_whitespace, 32, 0);
            ppu::WriteRepeatedToNameTable(NtAddr(0, static_cast<u16>(r + 1)), windows::ui + blob::ui::hud_whitespace, 32, 0);
        } else {
            DrawHud();
            for (u8 x = 0; x < 32; x += 4) ppu::WriteSingleToAttributeTable(AtAddr(x, HudTileRow()), 0xff);
        }
    }

    // Runs while the title's IRQ chain still shows its last frame, which is this
    // level's first: nothing here may touch VRAM. The title drew the ring and the
    // HUD, and set the camera and players (SetCamera).
    COLD NI void PrepareWarmEntry() {
        suppressNmiScroll = false;
        pNMI = nmi_handler;   // NMI stays off; StopChain's turns it back on
        SetLevelPalettes();   // shadow only: the screen already shows these
        fadeIn = 0;
        StreamRestale(kHudRows);   // the title's HUD band sits in those slots
        BeginPlay();
        introEase = true;
        warmEntry = true;
        apu::DisableFrameIRQ();
        apu::DisableDMCIRQ();

        // The title no longer sends OAM (entryDone); the handover sends this, in 8x16.
        oam::PopulateFromProvider(OAMBuffer, 0, oam::y, Clear, 64);
        oam::PopulateFromProvider(OAMBuffer, 0, oam::attributes, Zero, 64);
        mmc3::Call<FeedOAM>();
        warmReady = true;
    }
#endif

    // --- Pause ---------------------------------------------------------------
    // The menu's options, in pause.uis order.
    enum PauseChoice : u8 {
        kContinue, kRestart, kLeave,
#ifndef NDEBUG
        kToggleAirJump,   // debug only: flips debugAirJump and stays paused
        kToggleNoclip,    // debug only: flips debugNoclip and stays paused
#endif
        kPauseChoices
    };
    static_assert(gen::pause::pauseOptions::nOptions == kPauseChoices, "pause.uis's menu no longer matches PauseChoice");
    static u8 pauseChoice;

    constexpr u8 kPauseArrowSlot = 0;   // every other sprite is parked while paused
    static u16 pauseArrowX;

    // The title's arrow, in screen space: the pause screen sits at scroll 0.
    AI static inline void PlacePauseArrow(const Rect& option) {
        oam::sprite_t& arrow = OAMBuffer[kPauseArrowSlot];
        pauseArrowX      = static_cast<u16>(option.pos.x * 8 - ui::impl::kSelectorGap);
        arrow.tile       = ui::impl::kSelectorTile;
        arrow.attributes = ui::impl::kSelectorAttributes;
        arrow.y          = static_cast<oam::oam_t>(option.pos.y * 8);
        arrow.x          = static_cast<oam::oam_t>(pauseArrowX + ui::impl::SwayOffset(frameCounter));
    }

    // The scene's text and rects are OPTIONS_DATA: read from its bank.
    OPTIONS NI static void DrawPauseMenu() {
        namespace menu = gen::pause::pauseOptions;
        gen::pause::pauseText::Draw();
        menu::Draw();
        menu::DrawChange(menu::option, menu::option);   // places the arrow, silently
    }

    OPTIONS NI static void PauseMenuInput(const u8 pressed) {
        gen::pause::pauseOptions::Pass(pressed);
    }

    // Selects the option under the pointer; the pause screen sits at scroll 0.
    OPTIONS NI static bool PauseMenuClick(const vec2<u16> at) {
        return gen::pause::pauseOptions::Click(at);
    }

    // Entered on black with the splits stopped and NMI on; the screen is UL, scroll 0.
    static FIXED void PauseNmi() {
        if (palette::pending) {
            palette::Flush();
            ppu::PPUMASK = ppu::mask::BG_L | ppu::mask::SPRITE_L;   // the first flush shows it
        }
        oam::RefreshSprites(OAMBuffer);
        ppu::SetScroll({0, 0});   // after Flush: it leaves PPUADDR on the palette
    }

    static FIXED void PauseIrq() {
        mmc3::AcknowledgeScanlineIRQ();
    }

    // A fade step every kFadeFrames, ending fully lit (in) or black (out).
    static COLD void PauseFade(const bool out) {
        for (u8 i = 1; i <= palette::kFadeSteps; ++i) {
            palette::Stage(out ? i : static_cast<u8>(palette::kFadeSteps - i));
            for (u8 f = 0; f < kFadeFrames; ++f) SetupWait();
        }
    }

    // The pause screen, then the level redrawn where it was: returns black,
    // rendering on, NMI on, ready for the chain to restart.
    static COLD NI void PauseScreen() {
        u8 p1, p2;
        // The arrow borrows slot 0 from play; it gets it back as the menu closes.
        SHADOW(OAMBuffer[kPauseArrowSlot].y, OAMBuffer[kPauseArrowSlot].tile,
               OAMBuffer[kPauseArrowSlot].attributes, OAMBuffer[kPauseArrowSlot].x) {
            SetNmi(QuietNmi);   // whole-plane writes: nothing in the NMI may touch the PPU
            pIRQ = PauseIrq;
            mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400: the font
            mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma + mmc3::kChrBankSize>()>(mmc3::chr4Control);   // R4, PPU $0800: the box
            mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr1Control);   // R1, PPU $1800: the arrow
            ppu::PPUCTRL = (ppu::PPUCTRL & ~ppu::ctrl::SPRITE_SIZE) | ppu::ctrl::SPRITE_ADDR;   // 8x8 from $1000, as the title
            oam::PopulateFromProvider(OAMBuffer, 0, oam::y, Clear, 64);
            ppu::Flush((windows::ui + blob::ui::hud_whitespace), 0xff);
            TickIfFramePassed();
            gen::pause::Make();
            {
                cexpr(PNES_FIXED_VIEWPORT) Rect r = gen::pause::frame::rect;
                ui::impl::DrawTextBox(gen::pause::frame::pos, r.size);
            }
            mmc3::CallInBlock<options_tag>([] { DrawPauseMenu(); });
            ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;   // DrawTextBox leaves +32: Flush and palette writes need +1
            SetNmi(PauseNmi);

            PauseFade(false);

            input::PollControllers(&p1, &p2);
            u8 held = static_cast<u8>(p1 | p2);   // the START that paused us is not a press
            for (;;) {
                SetupWait();
                OAMBuffer[kPauseArrowSlot].x = static_cast<oam::oam_t>(pauseArrowX + ui::impl::SwayOffset(frameCounter));
                input::PollControllers(&p1, &p2);
                const u8 in = static_cast<u8>(p1 | p2);
                const u8 pressed = static_cast<u8>(in & ~held);
                held = in;
                if (pressed & (input::B | input::START)) {   // a shortcut for CONTINUE
                    pauseChoice = kContinue;
                    break;
                }
                bool activate = (pressed & input::A) != 0;
                if constexpr (input::has_click) {
                    if (!activate && input::click.Down()) {   // a tap picks and confirms
                        const auto [cx, cy] = input::click.Get();
                        const vec2<u16> at{static_cast<u16>(cx >> 3), static_cast<u16>(cy >> 3)};
                        activate = mmc3::CallInBlock<options_tag>([at] { return PauseMenuClick(at); });
                    }
                }
                if (activate) {
                    pauseChoice = gen::pause::pauseOptions::option;
    #ifndef NDEBUG
                    if (pauseChoice >= kToggleAirJump) {
                        bool& flag = pauseChoice == kToggleAirJump ? debugAirJump : debugNoclip;
                        flag = !flag;
                        ui::impl::PostSfx(sfx::toggle);
                        continue;
                    }
    #endif
                    break;
                }
                if (pressed & (input::UP | input::DOWN))
                    mmc3::CallInBlock<options_tag>([pressed] { PauseMenuInput(pressed); });
            }
            // No effect for RESTART/LEAVE: one outlasts the fade, and nothing can cut it
            // before the next screen draws unticked and holds its note.
            if (pauseChoice == kContinue) ui::impl::PostSfx(sfx::deselect);   // played by the fade's first tick

            PauseFade(true);
        }   // slot 0 restored: black, so nothing shows it
        CoinVRAMReset();   // nothing queued may land on the redraw or the next setup

        if (pauseChoice != kContinue) {   // left as death leaves it: rendering off, the level's NMI
            ppu::PPUMASK = 0;
            SetNmi(nmi_handler);
            pIRQ = irq_handler;
            return;   // main silences the audio on the way out
        }

        // Back to the level, drawn as it was left, rendering off; audio ticks on through it.
        irq::DisableInterrupts();   // VRAM writes clock A12
        ppu::PPUMASK = 0;
        SetNmi(QuietNmi);
        pIRQ = irq_handler;
        BankLevelChr();
        ClearLevelPlanes();
        TickIfFramePassed();
        DrawHud();
        DrawPlayWindow(false);   // already shows any coin the reset dropped
        SetNmi(nmi_handler);

        // The camera hasn't moved: the splits from the last frame before the pause still hold.
        ppu::SetScroll({.x = 0, .y = HudScrollY()});
        mmc3::Call<FeedOAM>();
        oam::RefreshSprites(OAMBuffer);

#ifdef TARGET_NES
        irq::nmi_done = false;   // a quiet frame left unticked: wait for the level's own NMI
#endif
        SetupWait();
        ppu::EnableRendering(ppu::ctrl::SPRITE_SIZE | ppu::ctrl::SPRITE_ADDR, ppu::mask::BG_L | ppu::mask::SPRITE_L);

        port1 = lastPort1 = p1;   // play sees no fresh START edge from the one that left
        port2 = lastPort2 = p2;
    }

    // Starts the IRQ chain from a setup that left NMI on.
    AI static inline void StartChain() {
        mmc3::AcknowledgeScanlineIRQ();   // drop whatever setup's NMIs armed; the next NMI re-arms it
        irq::EnableInterrupts();
        video::WaitForPresent();   // last real NMI: arms the HUD IRQ that starts the chain
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;
    }

    // Stop the IRQ chain and blank the screen, as the title does before setup.
    AI static inline void StopChain() {
        irq::DisableInterrupts();
        mmc3::AcknowledgeScanlineIRQ();
        ppu::PPUMASK  = 0;
        ppu::EnableLayers(1);   // other modes draw layer 0 only
        ppu::PPUCTRL  = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;   // setup and other modes run on NMI
        irq::EnableInterrupts();   // safe: no scanline IRQs while rendering is off
    }

    LEVEL_CODE void main() {
        for (;;) {
#ifdef TARGET_NES
            if (warmEntry) {   // already running on the play chain
                warmEntry = false;
                irq::nmi_done = false;   // the handover's vblank: this frame's is next
            } else
#endif
            {
                InColdBank(EnterLevelSetup);
                StartChain();
            }
            while (!quit) {
                profile_begin(Frame);   // pnes.lua's per-frame sample boundary
                input::PollControllers(&port1, &port2);
                if (port1 & input::START && (port1 ^ lastPort1) & input::START && !pauseFade && !resuming && !dying) {
                    pauseFade = 1;
                    fadeIn = 0;
                    ui::impl::PostSfx(sfx::select);
                }

                if (playerDied && !dying && !pauseFade) {   // death: freeze with the Die song, then fade and rerun
                    dying = true;
                    deathHold = DeathHoldFrames();
                    if (track::hasDie && ShouldPlay()) playTrack = static_cast<u8>(track::die + 1);
                }
                if (dying && deathHold && !--deathHold) {   // hold over: the pause's fade out
                    pauseFade = 1;
                    fadeIn = 0;
                }

                if (pauseFade) {
                    if (!(++fadeTick & (kFadeFrames - 1))) {
                        if (pauseFade > palette::kFadeSteps) {   // black has been shown
                            profile_end(Frame);
                            if (playerDied) {
                                pauseFade = 0;
                                break;
                            }
                            StopChain();
                            InColdBank(PauseScreen);
                            pauseFade = 0;
                            if (pauseChoice != kContinue) {   // RESTART: the death path. LEAVE: the title
                                if (pauseChoice == kRestart) playerDied = true;
                                else                         gameMode = eGameModes::Title;
                                break;
                            }
                            StartChain();
                            resuming  = true;
                            fadeIn    = palette::kFadeSteps;
                            continue;
                        }
                        palette::Stage(pauseFade++);
                    }
                } else if (fadeIn && !(++fadeTick & (kFadeFrames - 1))) {
                    palette::Stage(--fadeIn);
                }
                if (!fadeIn) resuming = false;

                // Tints, top to bottom: 1 red UpdateActors, 2 green ColMapTrack, 3 blue Audio,
                // 4 red FeedOAM, 5 green StreamFrame. Untinted = everything else.
                if (!pauseFade && !resuming && !dying) {   // play holds still while the pause fades, and on a death
#ifdef TARGET_NES
                    if (!introEase || StreamIdle())   // warm entry: the window whole before the camera eases
#endif
                    {
                        debug::Zone zone{debug::colour::RED};   profile(UpdateActors); mmc3::Call<UpdateActors>();
                    }
                    { debug::Zone zone{debug::colour::GREEN}; profile(ColMapTrack);   ColMapTrack(cameraX >> 4); }
                }
                { debug::Zone zone{debug::colour::BLUE};  profile(Audio);
                  mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] { AudioFrame(); }); }
                { debug::Zone zone{debug::colour::RED};   profile(FeedOAM);
                  mmc3::Call<FeedOAM>(); }
                profile_end(Frame);   // the frame's own work is done: streaming fills what's left

                // The unit, from this frame's camera and window, then the splits:
                // a frame that overruns shows the last one whole, not this camera
                // before its rows.
                { debug::Zone zone{debug::colour::GREEN}; profile(StreamFrame); StreamBuild(); }
                PrepareSplits();
                WaitForVBlankWork();
            }

            StopChain();
            // Out of play, or rerunning it: silence first. The next screen draws for
            // frames unticked, and anything still sounding would hold its note.
            stopTrack = true;
            InColdBank(SetupTick);

            // No progression: the next setup, here or after the title, starts from the spawn.
            const bool rerun = playerDied;
            playerDied = false;
            dying      = false;
            cameraX    = 0;
            cameraY    = 0;
            CoinVRAMReset();
            player1    = Player{};
#ifdef PLAYER2_SUPPORTED
            player2    = Player{};
#endif
            if (!rerun) return;   // LEAVE LEVEL, or quit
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

        oam::PopulateFromProvider(OAMBuffer, 0, oam::y, SpriteY, kPlayerSprites);
        oam::PopulateFromProvider(OAMBuffer, 0, oam::x, SpriteX, kPlayerSprites);

        {
            oam::sprite_t* const pair  = &OAMBuffer[0];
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
            oam::PopulateFromProvider(OAMBuffer, kPlayerSprites, oam::y, SpriteY2, kPlayerSprites);
            oam::PopulateFromProvider(OAMBuffer, kPlayerSprites, oam::x, SpriteX2, kPlayerSprites);
            oam::sprite_t* const pair  = &OAMBuffer[kPlayerSprites];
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
    FIXED void nmi_handler() {
        // PPU-free work first: NTSC arrives while line 239 still draws (VBlankIrqRow).
        lastPort1 = port1; lastPort2 = port2;
#ifdef LEVEL_HUD_LOWER_PANEL
        nextLowerRow = 0;
#endif
        if (splitsReady) {   // a copy only: vblank time belongs to the VRAM writes
            hudScroll  = nextHudScroll;
            wrapScroll = nextWrapScroll;
            wrapRow    = nextWrapRow;
            wrapLatch       = nextWrapLatch;
            wrapVBlankLatch = nextWrapVBlankLatch;
#ifdef TARGET_NES
            wrapSpin = nextWrapSpin;
#endif
            splitsReady = false;
        }
        // No vblank wait: VBlankIrqRow times it. That needs one A12 clock a row, so
        // every 8x16 sprite in range must draw from $1000 (odd tile): a $0000 one
        // between them clocks the IRQ early.
        oam::RefreshSprites(OAMBuffer);

        const bool fading = palette::pending;   // before the flush clears it
        if (fading) SHADOW(ppu::PPUMASK) {   // IRQ vblank starts a row early
            ppu::PPUMASK = 0;
            palette::Flush();
        }

        // NTSC fits a unit or a coin's writes or a palette, not two: the unit
        // goes next vblank, still built (rows and columns are queued ahead).
        const u8 coinLen = CoinVRAMLen, attrLen = CoinAttrLen;
        const bool hud = HudCoinsDirty;
        if (video::Is50Hz() || !(fading || coinLen || hud)) UploadStreamUnit();

        if (coinLen || hud) SHADOW(ppu::PPUMASK) {
            ppu::PPUMASK = 0;
            if (hud) {
                ppu::WriteFromBufferToNameTable<2>(HudCoinsAddr, HudCoins, 2, 0);
                HudCoinsDirty = false;
            }
            for (u8 i = 0; i < coinLen; i += kCoinVRAMRec)   // a record: address, then a tile pair across
                ppu::WriteFromBufferToNameTable<2>(static_cast<u16>((CoinVRAM[i] << 8) | CoinVRAM[i + 1]),
                                                   &CoinVRAM[i + 2], 2, 0, kCoinLayer);
            for (u8 i = 0; i < attrLen; ++i)
#ifdef TARGET_NES
                ppu::WriteSingleToAttributeTable(CoinAttr[i].addr, CoinAttr[i].value, kCoinLayer);
#else
                ppu::WriteSingleToAttributeTable(CoinAttr[i].pos, CoinAttr[i].value, kCoinLayer);
#endif
        }
        CoinVRAMReset();

        // Armed after the writes: one stepping VRAM past $2FFF (the bottom-right
        // page's last attribute row) raises A12 and would clock the counter early.
#ifdef TARGET_NES
        pIRQ = video::Is50Hz() ? HudIrqPAL : irq_handler;   // next IRQ is the HUD split, whichever path got us here
#else
        pIRQ = irq_handler;   // next IRQ is the HUD split, whichever path got us here
#endif
        mmc3::ScheduleScanlineIRQ(HudSplitMMC3(), {.x = 0, .y = kHudSplitRow});

        if (!suppressNmiScroll) ppu::SetScroll({.x = 0, .y = HudScrollY()});
        ppu::EnableLayers(1);   // the HUD band: its UI bank would show the coin layer's air as UI tiles
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400: the HUD
        animation::Tick();
        animation::BankOuter();                                       // R2, R5
        mmc3::SwitchCHRBank(mmc3::chr4Control, animation::bank[2]);   // R4, PPU $0800
    }

    static FIXED void VBlankIrqHandler() {
        mmc3::AcknowledgeScanlineIRQ();
        frameCounter = static_cast<u16>(frameCounter + 1);   // NMI wrapper's jobs, now ours
        nmi_handler();
#ifdef TARGET_NES
        irq::nmi_done = true;
#endif
    }

#ifdef TARGET_NES
    // The title's vblank IRQ, once warmReady: this frame's OAM is 8x16, as play's.
    FIXED void WarmVBlankIrq() {
        ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::SPRITE_SIZE;
        BankLevelSprites();
        warmReady = false;
        VBlankIrqHandler();   // installs the play chain
    }
#endif

    FIXED void irq_handler() {
        mmc3::AcknowledgeScanlineIRQ();
#ifdef LEVEL_HUD_LOWER_PANEL
        if (nextLowerRow) {
            ApplyLowerPanel();
            return;
        }
#endif
        ApplyHudSplit();
    }

#ifdef TARGET_NES
    // The spin, then the shared handler: NTSC's path, with the split inlined, stays as it was.
    static FIXED void HudIrqPAL() {
        tech::SpinWait(kHudStageSpinPAL);
        irq_handler();
    }
#endif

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
    // wraps to the ring's top, at screen row w. NES: both split handlers commit
    // after the Y increment (same code, same IRQ lead), so each takes its y as is.
    static FIXED void PrepareSplits() {
        splitsReady = false;
        // The view's top row is resident: the ring moved with this camera.
        u16 ringY = static_cast<u16>((RingSlotOf(static_cast<u8>(cameraY >> 4)) << 4) | (cameraY & 15));
#ifdef TARGET_NES
        const u16 ringX = static_cast<u16>((cameraX + (ringColOff << 4)) & 511);
#else
        const u16 ringX = static_cast<u16>(cameraX + (ringColOff << 4));   // ringColOff: 0 here
#endif
        const u16 bottom = static_cast<u16>(kPlayfieldTop + PlayfieldPx());
        const u16 w      = static_cast<u16>(kPlayfieldTop + RingPx() - ringY);
        u16 row = 0;
#ifdef TARGET_NES
        u16 spin = 0;
        const u16 gap = static_cast<u16>(w - kHudSplitRow);
        if (w < bottom && gap >= WrapSpinMinRows() && gap <= WrapSpinMaxRows()) {
            row  = w;
            spin = static_cast<u16>(RowsToCycles(static_cast<u8>(gap)) - kWrapSpinOverhead);
            if (spin < 256) spin = static_cast<u16>(spin - kWrapSpinHiZero);
            nextWrapScroll = ppu::CartesianToScroll({.x = ringX, .y = 0});
        } else
#endif
        if (w < bottom) {
            if (kWrapCopies && w <= kPlayfieldTop + kCopyBand) {
                ringY = static_cast<u16>(ringY + PagePx());   // last slot's copy; hardware wraps on into the top
            } else if (!(kWrapCopies && w >= bottom - kCopyBand)) {   // else hardware wraps into slot 0's copy
                row = w;
                nextWrapScroll = ppu::CartesianToScroll({.x = ringX, .y = 0});
            }
        }
        nextWrapRow   = row;
        nextWrapLatch       = WrapLatch(row);
        nextWrapVBlankLatch = static_cast<u8>(VBlankIrqRow() - row - SplitSlip());
#ifdef TARGET_NES
        nextWrapSpin = spin;
#endif
        nextHudScroll = ppu::CartesianToScroll({.x = ringX, .y = ringY});
        splitsReady   = true;   // last: the IRQ may land anywhere above
    }

    // After the playfield's last split at fromRow: on to the lower panel, or wait for vblank.
    AI static void AfterPlayfieldSplit(const u16 fromRow) {
#ifdef LEVEL_HUD_LOWER_PANEL
        (void)fromRow;
        pIRQ = irq_handler;
        nextLowerRow = kLowerPanelRow;
        mmc3::ScheduleScanlineIRQ(0, {0, kLowerPanelRow});
#else
        ScheduleVBlankIrq(fromRow);
#endif
    }

    static FIXED void ApplyHudSplit() {
        // Scroll and level tiles land together; HUDSplitDelay times both.
        raster::MidFrameScroll(hudScroll, HUDSplitDelay(), mmc3::chr3Control,
                               animation::bank[1]);   // R3, PPU $0400: the level's
        ppu::EnableLayers(1 | 1 << kCoinLayer);   // the playfield: coins over the statics

        if (const u16 row = wrapRow) {
#ifdef TARGET_NES
            if (const u16 spin = wrapSpin) {   // too close for an IRQ: spin to it
                tech::SpinWait(spin);
                raster::MidFrameScroll(wrapScroll, kWrapSpinDelay, mmc3::chr3Control, animation::bank[1]);
                pIRQ = VBlankIrqHandler;
                mmc3::ScheduleScanlineIRQ(wrapVBlankLatch, {.x = 0, .y = video::viewport_py()});
                return;
            }
#endif
            pIRQ = WrapIrqHandler;
            mmc3::ScheduleScanlineIRQ(wrapLatch, {0, row});
            return;
        }
        AfterPlayfieldSplit(kHudSplitRow);
    }

    // The ring's wrap: back to its top row, timed as the HUD split is.
    static FIXED void WrapIrqHandler() {
        mmc3::AcknowledgeScanlineIRQ();
        raster::MidFrameScroll(wrapScroll, WrapSplitDelay(), mmc3::chr3Control,
                               animation::bank[1]);   // unchanged; the commit needs one
#ifdef LEVEL_HUD_LOWER_PANEL
        AfterPlayfieldSplit(wrapRow);
#else
        pIRQ = VBlankIrqHandler;
        mmc3::ScheduleScanlineIRQ(wrapVBlankLatch, {.x = 0, .y = video::viewport_py()});
#endif
    }

#ifdef LEVEL_HUD_LOWER_PANEL
    // The HUD band at the panel's top, in the UI bank; empty plane under it,
    // re-latched before the plane runs out.
    static FIXED void ApplyLowerPanel() {
        const u16 row = nextLowerRow;
        u16 next;
        if (row == kLowerPanelRow) {
            raster::MidFrameScroll(ppu::CartesianToScroll({.x = 0, .y = HudScrollY()}), 0,
                                   mmc3::chr3Control, mmc3::BankOf<blob::ui::__lma>());   // R3, PPU $0400
            ppu::EnableLayers(1);   // the HUD band, as in the NMI
            next = static_cast<u16>(row + kHudPx);
        } else {
            ppu::SetScroll({kBlankPlaneX, kBlankPlaneY});
            next = static_cast<u16>(row + kBlankRows);
        }

        if (next < video::viewport_py()) {
            nextLowerRow = next;
            mmc3::ScheduleScanlineIRQ(0, {0, next});
        } else {
            nextLowerRow = 0;
            ScheduleVBlankIrq(kHudSplitRow);
        }
    }
#endif
}

// The pause menu's arrow; in the options bank with the rects it reads.
namespace gen::pause::pauseOptions {
    OPTIONS void DrawChange(const u8 from, const u8 to) {
        if (from != to) ui::impl::PostSfx(sfx::selectnext);
        const Rect r = options[to];   // a copy: volatile on a runtime viewport
        demo::level::PlacePauseArrow(r);
    }
}
