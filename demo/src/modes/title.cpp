#include "title.hpp"

#ifndef GEN_TARGET_DIR
#error "GEN_TARGET_DIR is not set -- add it to this target's CMakeLists.txt branch."
#endif
#include STRCAT(../../gen/title/GEN_TARGET_DIR/title.hpp)
#include STRCAT(../../gen/gameOptions/GEN_TARGET_DIR/gameOptions.hpp)
#include STRCAT(../../gen/about/GEN_TARGET_DIR/about.hpp)
#include "about_pages.hpp"
#include "../../ui/impl/buttons.hpp"
#include "../../ui/impl/sliders.hpp"
#include "../../ui/impl/singleChoice.hpp"
#include "../../ui/impl/canvas.hpp"
#include "../../ui/impl/sounds.hpp"
#include "../types.hpp"
#include "pnes/logger.hpp"
#include "../banks.hpp"
#include "../graphics/colours.hpp"
#include "../graphics/strings.hpp"
#include "../../chr/chr.h"
#include "../graphics/windows.hpp"
#include "../graphics/animation.hpp"
#include "../../animations/gen/mary_standing.hpp"
#include "level.hpp"
#include "level/levels.hpp"
#include "pregame.hpp"
#include <pnes/mappers/mmc3.hpp>
#include <pnes/extras/raster.hpp>
#include <pnes/interrupts.hpp>
#include "../graphics/palette.hpp"
#include "../gamecontrol.hpp"

namespace title {
    static_assert(gen::title::TitleOptions::nOptions == End + 1,
                  "title.uis and title.hpp's titleOptions enum disagree on the menu's options");

    static atomic bool playModeActive = false;
    static atomic bool optionsLocked = false;

    // Which canvas has focus. A flag, not a Pass pointer: taking a Pass's
    // address would emit an untagged copy in the resident bank.
    static bool audioCanvasSelected = false;

    static atomic bool canvasEntered = false;

    // The ABOUT page: an empty BR nametable, reached by the options transition.
    static atomic bool aboutPage = false;

    // ABOUT's pages (see about_pages.hpp): the one on screen, and the one asked for (LEFT/RIGHT).
    constexpr u8 kAboutPages = about_pages::kPages;
    static atomic u8 aboutShown = 0;
    static atomic u8 aboutWant  = 0;

    static atomic u8 canvasInput = 0;

    // The frame's click for the options page: posted here, spent in vblank by
    // ::nmi_handler_locked, because a component's Click() repaints itself and a
    // nametable write is only legal there. Three scalars rather than an
    // `atomic vec2`, since a volatile vec2 can only be moved field by field --
    // and a pending flag rather than a sentinel, (0,0) being a real tile.
    static atomic u16  canvasClickX = 0;
    static atomic u16  canvasClickY = 0;
    static atomic bool canvasClickPending = false;

    // A press strobe gives one step per press, which is useless for walking a
    // slider's handle, so the payload a Canvas gets carries a repeated L/R.
    // Two constants: the delay has to outlast how long a player holds a button
    // they meant to tap once, while the tick is how fast the handle then walks.
    // The column-level LEFT/RIGHT stays on the raw strobe, or holding a
    // direction would walk through whole columns.
    constexpr u8 kCanvasRepeatBits  = input::LEFT | input::RIGHT;
    constexpr u8 kCanvasRepeatDelay = 16;
    constexpr u8 kCanvasRepeatTick  = 8;

    static u8   canvasRepeatHeld  = 0;
    static u8   canvasRepeatFrame = 0;
    static bool canvasRepeating   = false;

    constexpr u8 kPlayerSprites = static_cast<u8>(gen::mary_standing::kSize) * 2;

    constexpr static bool StandingIsInSpriteTable() {
        for (u16 i = 0; i < gen::mary_standing::kSize; i++) {
            if ((gen::mary_standing::Get()[i] & 1) == 0) return false;
        }
        return true;
    }
    static_assert(StandingIsInSpriteTable(),
                  "the standing pose was exported against a frame in the $0000 pattern table, "
                  "but title mode's 8x8 sprites read $1000 (ppu::ctrl::SPRITE_ADDR)");

    constexpr u8 kPlayerOneSlot = 0;
    constexpr u8 kPlayerTwoSlot = kPlayerOneSlot + kPlayerSprites;

#ifdef PLAYER2_SUPPORTED
    constexpr u8 kSelectorSlot = kPlayerTwoSlot + kPlayerSprites;
#else
    constexpr u8 kSelectorSlot = kPlayerOneSlot + kPlayerSprites;
#endif
    constexpr u8 kCornerSlot = kSelectorSlot + 1;
    static_assert(kCornerSlot + ui::impl::kCorners <= 64,
                  "the title screen's OAM reservations run past the sprite table");

    static_assert(gen::mary_standing::kHeight == 1,
                  "the title's standing pose is more than one sprite tall: its rows need "
                  "offsetting by the sprite height, which the Y placement here does not do");

    static void DrawTitleSelector() {
        namespace menu = gen::title::TitleOptions;
        menu::DrawChange(menu::option, menu::option);
    }

    static void DrawPlayModeSelector() {
        namespace menu = gen::gameOptions::gameOptions;
        menu::DrawChange(menu::option, menu::option);
    }

    static oam::oam_t Clear(u16 _);
    static oam::oam_t StandingTile(u16 i);
    static NI void DrawLevelPreview();
    static void PlaceStandingSprites();
    static void ParkStandingSprites();
    static void nmi_handler_drawPlayMode();
    static void nmi_handler_drawMenu();
    static void nmi_handler_menuReturn();
    static void nmi_handler_enter();
    static void PlaceStandingSpritesAt(u16 scroll);
    static void BuildPaletteFadePhases();
    static void nmi_handler_fadeToOptions();
    static void nmi_handler_lockOptions();
    static void nmi_handler_lockAnim();
    static void nmi_handler_locked();
    static void nmi_handler_lockAnimReverse();
    static void nmi_handler_fadeFromOptions();

    namespace {
        // The handlers live in the title and options banks; the resident stub maps
        // the right one, so an NMI is safe whatever bank the title loop is in. One
        // byte picks handler and bank together, so writes can't be seen half-done.
        enum NmiState : u8 {
            kIdle, kDrawPlayMode, kDrawMenu, kMenuReturn,                     // title bank
            kFadeToOptions, kLockOptions, kLockAnim, kLocked, kLockAnimReverse, kFadeFromOptions,   // options bank
            kEnter,                                                           // options bank: room
        };
    }
    constexpr u8 kFirstOptionsNmi = kFadeToOptions;
    static atomic NmiState nmiState;
    static constexpr void (*kTitleNmi[])() = { nmi_handler, nmi_handler_drawPlayMode, nmi_handler_drawMenu,
        nmi_handler_menuReturn };
    static constexpr void (*kOptionsNmi[])() = { nmi_handler_fadeToOptions, nmi_handler_lockOptions,
        nmi_handler_lockAnim, nmi_handler_locked, nmi_handler_lockAnimReverse, nmi_handler_fadeFromOptions,
        nmi_handler_enter };

#ifdef TARGET_NES
    // Vblank by IRQ once rendering is on, timed by the IRQ itself (no PPUSTATUS).
    // Fired on row 238: the irq wrapper's register saves alone are ~300 cycles
    // (2.6 rows), so the first PPU access lands on 240 at the earliest, the idle
    // post-render row; a row either way still lands in 240-241.
    constexpr u8 kVBlankIrqRow = 238;
    constexpr u16 kChainWatchdog = 6000;   // spins of ~15 cycles: ~3 frames

    static bool irqVBlank;      // NMI off: the IRQ chain does vblank
    static bool splitArmed;     // this frame's vblank work armed the menu split
    static u8   vblankLatch;    // the vblank IRQ's latch, counted from the split
#endif

    static void NmiStub() {
        animation::Tick();        // the preview's animated windows
        animation::BankOuter();   // R2, R5: no menu shares them
        if (const u8 s = nmiState; s < kFirstOptionsNmi) mmc3::CallInBlock<title_tag>([s] { kTitleNmi[s](); });
        else                      mmc3::CallInBlock<options_tag>([s] { kOptionsNmi[s - kFirstOptionsNmi](); });
    }

#ifdef TARGET_NES
    // Armed in vblank: reloads on the pre-render row, fires on row latch - 1.
    AI static inline void ArmVBlankIrqFromVBlank() {
        mmc3::ScheduleScanlineIRQ(kVBlankIrqRow + 1, {0, video::viewport_py()});
    }

    // The frame's vblank work. A frame with no split arms the next vblank IRQ itself.
    static NI void VBlankWork() {
        frameCounter = static_cast<u16>(frameCounter + 1);
        splitArmed = false;
        NmiStub();
        if (!splitArmed) ArmVBlankIrqFromVBlank();
        irq::nmi_done = true;
    }

    // Startup runs on NMI; the first one to light the screen hands over to the IRQ.
    static void TitleNmi() {
        splitArmed = false;   // rendering off never fired the last one
        NmiStub();
        if (ppu::PPUMASK & (ppu::mask::BG | ppu::mask::SPRITE)) {   // A12 now clocks the counter
            if (!splitArmed) ArmVBlankIrqFromVBlank();
            irqVBlank = true;
            ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::GEN_NMI;
        }
    }

    // Back to NMI, for whatever runs next.
    static NI void EndIrqVBlank() {
        irq::DisableInterrupts();
        mmc3::AcknowledgeScanlineIRQ();
        irqVBlank = false;
        ppu::PPUCTRL = ppu::PPUCTRL | ppu::ctrl::GEN_NMI;
        irq::EnableInterrupts();
    }
#endif

    // The frame wait. If the IRQ chain ever stops, NMI takes the next vblank,
    // and TitleNmi hands back to the IRQ from there.
    static NI void WaitForFrame() {
#ifdef TARGET_NES
        if (irqVBlank) {
#pragma clang loop unroll(disable)
            for (u16 n = kChainWatchdog; !irq::nmi_done; ) {
                if (!--n) EndIrqVBlank();
            }
            irq::nmi_done = false;
            return;
        }
#endif
        video::WaitForPresent();
    }
#if TARGET_GC
    static void ApplyWidescreenChange(bool on);
#endif

    static u16 kMenuNT;

    static oam::oam_t standingX[2];   // preview sprite x per player, from the spawns
    static i16 standingNtY[2];        // their top, in preview nametable px

    static u16 lockAnimScanline;

    // Lock animation step: a viewport height a second at the running rate, so the
    // transition takes the same time at any size or fps (NES NTSC: 240 / 60 = 4).
    AI static constexpr u16 PxPerFrameAt(const u16 fps) {
        return static_cast<u16>((video::viewport_py() + fps / 2) / fps);
    }
    AI static constexpr u16 TransitionStep() {
        return demo::ByRegion<u16>(PxPerFrameAt(60), PxPerFrameAt(50), PxPerFrameAt(30), PxPerFrameAt(25));
    }

    namespace {
        struct FadeRun { u8 offset; u8 count; };
    }
    constexpr FadeRun kFadeEntries[] = {
        {ppu::BG_0,         4}, // BG_0 sub-palette, incl. the shared backdrop
        {ppu::BG_1 + 1,     3}, // BG_1 colours 1-3
        {ppu::BG_2 + 1,     3}, // BG_2 colours 1-3 (water)
        {ppu::SPRITE_0 + 1, 3}, // Mary's sprite colours
    };

    constexpr u8 kFadePhaseCount = 5;

    static u8 paletteFadePhases[kFadePhaseCount][4 + 3 + 3 + 3];

    static u8 fadePhase;

    constexpr u8 kFadeStepFrames = 2;

    static u8 fadeFrameCounter;

    static u8 levelFade;   // nonzero: fading to the level, at this darkness next
    constexpr u8 kLevelFadeFrames = 4;

    // PLAY without a fade (NES): the band slides off as the preview slides into
    // place, then the level takes the frame over as it stands.
    static bool seamless;       // this preview can be handed over
    static bool entering;
    static atomic bool entryDone;   // the frame on screen is the level's
    static u8   entryPx;        // px slid so far
    static u8   entryHud;       // steps of the level's HUD written
    static u8   entrySelY;      // the selector's y when PLAY was pressed
    static bool entryChainBand; // the menu band's split follows the HUD band's, this frame
    static u8   entryBandLatch; // its latch, counted from the HUD band's row
    // px a frame: fast until the HUD band shows, then slow, so it shows longer.
    constexpr u8 kEntryStepFast = 4;
    constexpr u8 kEntryStepSlow = 2;
    constexpr i8 kHudSwitchSlack = 1;   // rows the HUD band's R3 switch is armed after its edge (measured)
    constexpr u8 kHudSwitchDelay = 15;  // SpinWait: 30 cycles, from mid-line into hblank (measured)
    constexpr u8 kHudFirstD      = 28;  // the first slide offset with the HUD band on screen: its switch
                                        // row (32 - d + slack) must clear the IRQ's lead
    constexpr u8 kEntryHudSteps = demo::level::kEntrySteps;
    constexpr u16 kBandLast     = 232;   // lower, the band is its blank top row: dropped, the level's next row under it
    constexpr i16 kStandingOff  = -64;   // a standing ntY that parks
#ifdef PLAYER2_SUPPORTED
    static bool p2Shown;        // the preview's player 2: hidden while singleplayer is picked
#endif

    constexpr u8 kMenuBandRows = 6;

    constexpr bool kUiOnOwnPanel = video::panel_count() > 1;

#if defined(TARGET_NDS) || defined(TARGET_CTR)
    constexpr bool kUiBankSplit = kUiOnOwnPanel;
#else
    constexpr bool kUiBankSplit = false;
#endif

    static u8 SplitRow() {
        if_cexpr(PNES_FIXED_VIEWPORT) (video::panel_ty(0) < 30) return static_cast<u8>(video::panel_ty(0) - kMenuBandRows);
        return (((demo::viewport_my() + 1) >> 1) - 2) << 2;
    }

    static u16 PreviewScrollYForPixels(const u16 splitPixelRow) {
        if constexpr (kUiOnOwnPanel) {
            (void)splitPixelRow;
            return static_cast<u16>(240 - video::panel_rect(0).h);
        }
        cexpr(LANDSCAPE) u16 ntHeight = video::viewport_py() < 240 ? 240 : video::viewport_py();
        return ntHeight - splitPixelRow;
    }

    static u16 PreviewScrollYFor(const u8 splitRow) {
        return PreviewScrollYForPixels(static_cast<u16>(splitRow) << 3);
    }

    static u16 PreviewScrollY() {
        return PreviewScrollYFor(SplitRow());
    }

    // The absolute plane Y the menu band begins at, and so the Y ApplySplit
    // writes at the raster split: SetScroll's Y names the plane row sourced AT
    // that scanline, so there is nothing to add for the rows behind it. Zero
    // because both scenes sit in nametable quadrant 1.
    constexpr u16 kMenuBandOriginPy = 0;

    // The page column the options transition scrolls into: BL for options, BR for ABOUT.
    static u16 PageScrollX() {
        return aboutPage ? static_cast<u16>(kMenuNT << 3) : 0;
    }

    // The scroll the menu band is drawn under, not the frame's top-of-screen
    // one, which is what converts a plane coordinate to a screen position.
    //
    // Negative on a single-screen target: the band's plane rows start at 0 but
    // its scanlines start at the split. Returned as the u16 that wraps to it,
    // which is exactly what PlaceSelector's own subtraction undoes -- and why it
    // cannot be folded into the plane height the way SetScroll folds its own.
    static vec2<u16> MenuBandScroll() {
        if constexpr (kUiOnOwnPanel) return {0, PreviewScrollY()};
        return {static_cast<u16>(kMenuNT << 3),
                static_cast<u16>(kMenuBandOriginPy - (static_cast<u16>(SplitRow()) << 3))};
    }

    constexpr u8 kSplitDelayBase = 26;
    constexpr u8 kSplitDelayPAL  = 10;
    AI static constexpr u8 SplitDelay()   { return demo::ByRegion(kSplitDelayBase, kSplitDelayPAL); }
    static void ApplySplit();

    constexpr u8 kSplitLatencyBase = 4;
    constexpr u8 kSplitLatencyPAL  = 5;
    AI static constexpr u8 SplitLatency() { return demo::ByRegion(kSplitLatencyBase, kSplitLatencyPAL); }

    static void ArmSplitIRQForPixels(const u16 splitPixelRow) {
        if constexpr (kUiOnOwnPanel && !kUiBankSplit) {
            (void)splitPixelRow;
            return;
        }
        const u16 row = kUiBankSplit ? static_cast<u16>(video::panel_rect(0).h)
                                     : splitPixelRow;
        const u8 splitReload = row > SplitLatency()
            ? static_cast<u8>(row - SplitLatency()) : 0;
        mmc3::ScheduleScanlineIRQ(splitReload, {0, row});
#ifdef TARGET_NES
        splitArmed  = true;
        vblankLatch = static_cast<u8>(kVBlankIrqRow - row);   // reloads on the split's row, as the level's does
#endif
    }

    static void ArmSplitIRQFor(const u8 splitRow) {
        ArmSplitIRQForPixels(static_cast<u16>(splitRow) << 3);
    }

    static void DrawOptionsPanel() {
        gen::options::optionsTitle::Draw();
        gen::options::superMarySistersText::Draw();
        gen::options::videoOptions::Draw();
        gen::options::audioText::Draw();

        gen::options::DrawBoxes();
        gen::options::videoCanvas::DrawComponents();
        gen::options::audioCanvas::DrawComponents();
    }

    static bool AudioCanvasSelected() {
        return audioCanvasSelected;
    }

    static Rect SelectedCanvasRect() {
        if (AudioCanvasSelected()) {
            return gen::options::audioCanvas::audioCanvasRect::rect;
        }
        return gen::options::videoCanvas::videoCanvasRect::rect;
    }

    static void SelectFocusedComponent() {
        if (AudioCanvasSelected()) {
            namespace ac = gen::options::audioCanvas;
            const Rect r = *ac::components[ac::index].rect;
            ac::DrawComponentSelection(r);
            return;
        }
        namespace vc = gen::options::videoCanvas;
        const Rect r = *vc::components[vc::index].rect;
        vc::DrawComponentSelection(r);
    }

    static u8 CanvasRepeat(const u8 inputs, const u8 pressed) {
        if (const u8 edge = static_cast<u8>(pressed & kCanvasRepeatBits); edge) {
            canvasRepeatHeld  = edge;
            canvasRepeatFrame = 0;
            canvasRepeating   = false;   // the delay is served before any tick
            return edge;                 // the strobe itself, passed straight through
        }

        const u8 held = static_cast<u8>(inputs & canvasRepeatHeld);
        if (!held) {
            canvasRepeatHeld  = 0;
            canvasRepeatFrame = 0;
            canvasRepeating   = false;
            return 0;
        }

        if (++canvasRepeatFrame < (canvasRepeating ? kCanvasRepeatTick
                                                   : kCanvasRepeatDelay)) return 0;
        canvasRepeatFrame = 0;
        canvasRepeating   = true;
        return held;
    }

#if TARGET_GC
    static bool WidescreenBit() {
        return gen::options::videoCanvas::enableWidescreenButton::Enabled();
    }
#endif

    static constexpr u8 kButtonStateBytes =
            // ReSharper disable once CppUseStdSize
            static_cast<u8>(sizeof(gen::options::button_state) /
                            sizeof(gen::options::button_state[0]));

    static void ReadButtonState(u8 (&out)[kButtonStateBytes]) {
        for (u8 i = 0; i < kButtonStateBytes; i++) out[i] = gen::options::button_state[i];
    }

    static bool ButtonStateChanged(const u8 (&before)[kButtonStateBytes]) {
        for (u8 i = 0; i < kButtonStateBytes; i++) {
            if (before[i] != gen::options::button_state[i]) return true;
        }
        return false;
    }

    OPTIONS static void SpendCanvasInput() {
        const u8 payload = canvasInput;
        if (!payload) return;
        canvasInput = 0;
#if TARGET_GC
        const bool wideBefore = WidescreenBit();
#endif
        u8 buttonsBefore[kButtonStateBytes];
        ReadButtonState(buttonsBefore);

        if (audioCanvasSelected) gen::options::audioCanvas::Pass(payload);
        else                     gen::options::videoCanvas::Pass(payload);

        if (ButtonStateChanged(buttonsBefore)) ui::impl::PostSfx(sfx::toggle);
#if TARGET_GC
        if (const bool wideNow = WidescreenBit(); wideNow != wideBefore) {
            ApplyWidescreenChange(wideNow);
        }
#endif
    }

    // The pointer in the plane TILE space every generated rect is in. The
    // scroll comes from ui::impl::CanvasScroll rather than being recomputed, so
    // this resolves to the component the player can actually see under their
    // finger -- two copies of that scroll could disagree, one cannot.
    //
    // The add comes BEFORE the shift, which is what makes it exact: shifting
    // first quantizes the scroll separately and loses up to a whole tile.
    static vec2<u16> ClickTile() {
        const auto [clickX, clickY] = input::click.Get();
        const auto [x, y]           = ui::impl::CanvasScroll();
        return { static_cast<u16>((clickX + x) >> 3),
                 static_cast<u16>((clickY + y) >> 3) };
    }

    static void EnterCanvasFromClick(const bool audio) {
        const bool switched = audioCanvasSelected != audio;
        audioCanvasSelected = audio;
        if (switched || !canvasEntered) {
            canvasEntered = true;
            SelectFocusedComponent();
        }
    }

    static void SpendCanvasClick() {
        if constexpr (!input::has_click) return;

        if (!canvasClickPending) return;
        canvasClickPending = false;

        const vec2 at{canvasClickX, canvasClickY};
#if TARGET_GC
        const bool wideBefore = WidescreenBit();
#endif
        u8 buttonsBefore[kButtonStateBytes];
        ReadButtonState(buttonsBefore);

        if (gen::options::videoCanvas::PassClick(at)) {
            EnterCanvasFromClick(false);
        } else if (gen::options::audioCanvas::PassClick(at)) {
            EnterCanvasFromClick(true);
        }

        if (ButtonStateChanged(buttonsBefore)) ui::impl::PostSfx(sfx::toggle);
#if TARGET_GC
        if (const bool wideNow = WidescreenBit(); wideNow != wideBefore) {
            ApplyWidescreenChange(wideNow);
        }
#endif
    }

    static void ParkOptionsCorners() {
        ui::impl::ParkCorners();
    }

    static void PlaceOptionsCorners() {
        ui::impl::SelectComponent(SelectedCanvasRect());
    }

    static constexpr u16 kUiBandRow0 = 30;
    static void ClearUiBand() {
        for (u16 r = kUiBandRow0; r < video::viewport_ty(); r++)
            ppu::WriteRepeatedToNameTable({0, r}, (windows::ui + blob::ui::hud_whitespace),
                                          static_cast<u8>(kMenuNT), 0);
    }

    // ABOUT's page, in the scene's own bank beside its text.
    // Boxes per target and page come from about_pages.hpp (generate_about.py).
    ABOUT NI static void DrawAboutPageInBank(const u8 page) {
        if (page != aboutShown) about_pages::Erase(aboutShown);
        about_pages::Draw(page);
        aboutShown = page;
    }

    static void DrawAboutPage(const u8 page) {
        mmc3::CallInBlock<about_tag>([page] { DrawAboutPageInBank(page); });
    }

    static void BankPreviewTiles() {
        animation::BankInner();   // R3, R4: the level's
    }

    static void BankMenuTiles() {
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma + mmc3::kChrBankSize>()>(mmc3::chr4Control);   // R4: ui's second KiB
    }


    // One frame of the audio engine and the UI effect waiting on it, under a
    // single bank pair. The engine has to be driven here at all because nothing
    // sounds until famistudio_update walks the stream; it costs a stopped song
    // nothing, which is why it is unconditional. The effect is played here
    // because this is where the engine is already mapped -- see
    // ui::impl::pendingSfx. Both in ONE CallPairedBlock, since the pair is most
    // of the cost. Nothing in the block may touch ordinary banked code.
    static void DriveAudio() {
        mmc3::CallPairedBlock<audio_tag, audio_data_tag>([] {
            audio::Update();
            if (const u8 queued = ui::impl::pendingSfx) {
                ui::impl::pendingSfx = 0;
                if (ui::impl::SfxEnabled()) {
                    audio::SfxPlay(static_cast<u8>(queued - 1), ui::impl::kSfxChannel,
                                   ui::impl::SfxLevel());
                }
            }
        });
    }


    TITLE NI void main() {
        log("title::main: entered");

        // Reached at boot or from play (LEAVE LEVEL): start from boot's state
        // either way. Setup draws assuming nothing interrupts it and that every
        // palette entry it doesn't set is black; the end of setup turns NMI on.
        irq::DisableInterrupts();
        mmc3::AcknowledgeScanlineIRQ();
        ppu::PPUMASK = 0;
        ppu::PPUCTRL = 0;   // NMI off, +1 increment, 8x8 sprites, nametable 0
        ppu::EnableLayers(1);
        palette::Init();
#ifdef TARGET_NES
        irq::nmi_done = false;   // the last mode's frame, not ours
#endif

#if TARGET_GC
        video::ogc::SetWidescreen(gen::options::videoCanvas::enableWidescreenButton::Enabled());
#endif

        kMenuNT = video::viewport_tx() < 32 ? 32 : video::viewport_tx();

        oam::PopulateFromProvider(OAMBuffer, 0, oam::y, Clear, 64);

        for (u8 i = 0; i < ui::impl::kCorners; i++) {
            OAMBuffer[kCornerSlot + i].tile       = ui::impl::kCornerTiles[i];
            OAMBuffer[kCornerSlot + i].attributes = ui::impl::kCornerAttributes;
        }
        pIRQ = irq_handler;
        nmiState = kIdle;
#ifdef TARGET_NES
        irqVBlank  = false;
        splitArmed = false;
        pNMI     = TitleNmi;
#else
        pNMI     = NmiStub;
#endif
        log("title::main: pIRQ/pNMI set");

        // R2 and R5 follow the preview level's windows from its load (NmiStub).
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3, PPU $0400
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::normalSprites::__lma>()>(mmc3::chr0Control);   // R0, PPU $1000, 2 KiB

        static_assert(blob::normalSprites::__lma + blob::normalSprites::__size <= blob::ui::__lma &&
                      blob::dynamicLevelTiles::__lma + blob::dynamicLevelTiles::__size <= blob::ui::__lma &&
                      blob::staticLevelTiles::__lma + blob::staticLevelTiles::__size <= blob::ui::__lma,
                      "something is packed before ui that R1 should not cover");
        static_assert(blob::ui::__lma % (2 * mmc3::kChrBankSize) == 0 &&
                      blob::ui::__size == 2 * mmc3::kChrBankSize,
                      "ui is one 2 KiB chunk: R1 shows it whole as sprites, R3+R4 as background");
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr1Control);   // R1, PPU $1800, 2 KiB
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma + mmc3::kChrBankSize>()>(mmc3::chr4Control);   // R4, PPU $0800: ui's second KiB
        mmc3::SetMirroring(false);
        ppu::Flush((windows::ui + blob::ui::hud_whitespace), 0xff);
        palette::Set(13, titleScreenColours, 3);
        palette::Set(ppu::SPRITE_1 + 1, titleScreenColours, 3);

#ifdef PLAYER2_SUPPORTED
        p2Shown = true;
#endif
        log("title::main: before DrawLevelPreview");
        DrawLevelPreview();
        log("title::main: after DrawLevelPreview");

        BuildPaletteFadePhases();

        // The loaded settings, lifted out from under Make(): every control on
        // this page IS a field of saveData.config, and every component's Make()
        // writes its authored default into that same field. The two cannot both
        // be in one byte, so the file's copy comes out first and goes back
        // after. A copy, because there is nowhere else the config exists.
        const SaveFile::Config loadedConfig = saveData.config;

        gen::options::Make();

        saveData.config = loadedConfig;

#ifndef TARGET_NES
        namespace ac = gen::options::audioCanvas;
        cexpr(PNES_FIXED_VIEWPORT) Rect mr = ac::musicSlider::rect;
        cexpr(PNES_FIXED_VIEWPORT) Rect sr = ac::SFXSlider::rect;

        // A stored handle position is not portable between track widths, and
        // the save holds the position rather than the proportion -- travel moves
        // with the GameCube's aspect and with a desktop window. Clamped rather
        // than rescaled, because with no record of what travel it meant the
        // nearest legal cell is all this can honestly recover.
        //
        // It is also what resolves "full volume" on a cold boot: pregame parks
        // both amounts at 0xFF -- the right-hand end, whatever that turns out to
        // be -- which nothing there could compute.
        cexpr(PNES_FIXED_VIEWPORT) u8 mTravel = ui::impl::SliderTravel(mr.size.x);
        cexpr(PNES_FIXED_VIEWPORT) u8 sTravel = ui::impl::SliderTravel(sr.size.x);
        if (mTravel && ac::musicSlider::amount >= mTravel) {
            ac::musicSlider::amount = static_cast<u8>(mTravel - 1);
        }
        if (sTravel && ac::SFXSlider::amount >= sTravel) {
            ac::SFXSlider::amount = static_cast<u8>(sTravel - 1);
        }

        audio::TrackVolume(ui::impl::SliderPercent(mr.size.x, ac::musicSlider::amount));
#endif

        gen::about::Make();
        if constexpr (!kUiOnOwnPanel) {
            DrawOptionsPanel();
            DrawAboutPage(0);
        }

        InitTitleScreen();

        gen::title::Make();
        gen::gameOptions::Make();
        playModeActive = false;
        levelFade = 0;
        entering = false;
        entryDone = false;
        entryChainBand = false;

        gen::title::TitleOptions::Draw();
        DrawTitleSelector();

        ppu::SetScroll({0, 0xff});
        palette::Stage(0);   // the NMI shows it, and turns rendering on with it
#ifdef TARGET_NES
        // A vblank already under way would fire NMI late in it; its handover then
        // arms the IRQ chain after the pre-render row, and the chain slips every frame.
        tech::peek(ppu::raw::PPUSTATUS);
#endif
        ppu::PPUCTRL = ppu::ctrl::SPRITE_ADDR | ppu::ctrl::GEN_NMI;
        irq::EnableInterrupts();
        log("title::main: entering input loop");

        u8 seed1 = 0, seed2 = 0;
        input::PollControllers(&seed1, &seed2);
        u8 prevInputs = static_cast<u8>(seed1 | seed2);
        while (true) {
            u8 port1, port2;
            input::PollControllers(&port1, &port2);
            const u8 inputs  = port1 | port2;
            const u8 pressed = inputs & static_cast<u8>(~prevInputs); // strobe: only the frame a button goes down
            prevInputs = inputs;
            const u8 repeated = CanvasRepeat(inputs, pressed);

            if (entering) {
#ifdef TARGET_NES
                if (entryDone && entryHud >= kEntryHudSteps) {
                    InColdBank(demo::level::PrepareWarmEntry);
                    while (demo::level::warmReady) {}   // the next vblank is play's
                    entering = false;
                    gameMode = eGameModes::Level;
                    return;
                }
#endif
            } else if (levelFade) {
                if (++fadeFrameCounter >= kLevelFadeFrames) {
                    fadeFrameCounter = 0;
                    if (levelFade > palette::kFadeSteps) {   // black has been shown
                        ppu::PPUMASK = 0;
#ifdef TARGET_NES
                        EndIrqVBlank();   // level setup waits on NMI
#endif
                        gameMode = eGameModes::Level;
                        return;
                    }
                    palette::Stage(levelFade++);
                }
            } else if (!optionsLocked) {
                if (playModeActive) gen::gameOptions::gameOptions::Pass(pressed);
                else                gen::title::TitleOptions::Pass(pressed);

                if (pressed & input::A) {
                    ui::impl::PostSfx(sfx::select);

                    if (playModeActive) {
#ifdef PLAYER2_SUPPORTED
                        demo::level::multiplayer = gen::gameOptions::gameOptions::option != 0;
#endif
                        if (seamless) {
                            entering  = true;
                            entryDone = false;
                            entryPx   = 0;
                            entryHud  = 0;
                            entrySelY = OAMBuffer[kSelectorSlot].y;
                            nmiState = kEnter;
                        } else {
                            levelFade = 1;   // fade out first; audio keeps ticking
                            fadeFrameCounter = 0;
                        }
                    } else switch (gen::title::TitleOptions::option) {
                        case NewGame:
                        case Continue:
                            playModeActive = true;
                            nmiState = kDrawPlayMode;
                            break;

                        case Options:
                        case About:
                            aboutPage = gen::title::TitleOptions::option == About;
                            aboutWant = 0;
                            fadePhase = 0;
                            fadeFrameCounter = 0;
                            optionsLocked = true;
                            nmiState = kFadeToOptions;
                            break;

#if defined(TARGET_MACOS) || defined(TARGET_WINDOWS) || defined(TARGET_LINUX)
                        case Quit:
                            quit = true;
                            return;
#endif

                        default: ;
                    }
                }

                // Confirm wins a frame with both, as on the options pages: B after PLAY
                // would swap kEnter for kDrawMenu and leave the entry waiting forever.
                if (pressed & input::B && !(pressed & input::A) && playModeActive && !levelFade) {
                    ui::impl::PostSfx(sfx::deselect);
                    playModeActive = false;
                    nmiState = kDrawMenu;
                }
#ifdef PLAYER2_SUPPORTED
                // Player 2 stands in the preview unless singleplayer is the pick.
                if (const bool p2 = !playModeActive || gen::gameOptions::gameOptions::option != 0; p2 != p2Shown) {
                    p2Shown = p2;
                    PlaceStandingSprites();
                }
#endif
            } else if (nmiState == kLocked && aboutPage) {
                if (kAboutPages > 1 && (pressed & (input::LEFT | input::RIGHT))) {
                    const u8 cur  = aboutWant;
                    const u8 next = (pressed & input::RIGHT) ? (cur + 1 < kAboutPages ? cur + 1 : cur)
                                                             : (cur ? cur - 1 : 0);
                    if (next != cur) {
                        aboutWant = next;   // drawn by ::nmi_handler_locked
                        ui::impl::PostSfx(sfx::selectnext);
                    }
                } else if (pressed & input::B) {
                    ui::impl::PostSfx(sfx::deselect);
                    nmiState = kLockAnimReverse;
                }
            } else if (nmiState == kLocked) {
                bool clickPosted = false;
                if constexpr (input::has_click) {
                    if (!pressed && !repeated && input::click.Down()) {
                        const auto [x, y] = ClickTile();
                        canvasClickX = x;
                        canvasClickY = y;
                        canvasClickPending = true;
                        clickPosted = true;
                    }
                }

                if (clickPosted) {
                } else if (!canvasEntered) {
                    if (pressed & (input::LEFT | input::RIGHT)) {
                        const bool want = !(pressed & input::LEFT);
                        if (want != audioCanvasSelected) {
                            audioCanvasSelected = want;
                            ui::impl::PostSfx(sfx::selectnext);
                            PlaceOptionsCorners();
                        }
                    } else if (pressed & input::A) {
                        canvasEntered = true;
                        SelectFocusedComponent();
                    } else if (pressed & input::B) {
                        ui::impl::PostSfx(sfx::deselect);
#ifndef TARGET_NES
                        // The one place the page's settings are written out:
                        // every control writes straight into saveData.config, so
                        // leaving the page is the moment the file and the screen
                        // stop agreeing. pregame::SaveScreen runs its own
                        // RETRY/CONTINUE wheel if the device will not take it.
                        //
                        // No platform list here, and that is deliberate: gated
                        // to the GameCube, a Wii player could change anything on
                        // this page and nothing was ever written. Every target
                        // reaches this line and the backend it linked decides
                        // what happens.
                        //
                        // The corners go first, being screen-space sprites that
                        // would otherwise bracket a column no longer on screen.
                        // The return value is deliberately unused: the player has
                        // already answered that wheel, and refusing to leave
                        // would trap them here with nothing to save to.
                        ParkOptionsCorners();
                        (void)pregame::SaveScreen();

                        {
                            u8 back1 = 0, back2 = 0;
                            input::PollControllers(&back1, &back2);
                            prevInputs = static_cast<u8>(back1 | back2);
                        }
#endif
                        nmiState = kLockAnimReverse;
                    }
                } else if (pressed & input::B) {
                    ui::impl::PostSfx(sfx::deselect);
                    canvasEntered = false;
                    PlaceOptionsCorners();
                } else {
                    if (const u8 payload = static_cast<u8>(
                            (pressed & static_cast<u8>(~kCanvasRepeatBits)) | repeated); payload) {
                        canvasInput = payload;
                    }
                }
            }

            WaitForFrame();
            {
                static bool firstPresentLogged = false;
                if (!firstPresentLogged) {
                    firstPresentLogged = true;
                    log("title::main: first WaitForPresent returned");
                }
            }
            if_cexpr(TARGET_NES) (quit) return;

            DriveAudio();
        }
    }

    static NI void ArmSplitIRQ() {
        ArmSplitIRQFor(SplitRow());
    }

    TITLE void nmi_handler() {
        if (palette::pending) {
            palette::Flush();
            ppu::PPUMASK = ppu::mask::BG_L | ppu::mask::SPRITE_L;
        }
        ui::impl::AnimateSelector();
        oam::RefreshSprites(OAMBuffer);

        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();

        ArmSplitIRQ();
    }

    TITLE static void nmi_handler_drawPlayMode() {
        gen::title::TitleOptions::Erase();
        gen::gameOptions::gameOptions::Draw();
        DrawPlayModeSelector();
        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();
        ArmSplitIRQ();

        nmiState = kIdle;
    }

    TITLE static void nmi_handler_menuReturn() {
        if constexpr (kUiOnOwnPanel) {
            ClearUiBand();
            gen::title::GameTitle::Draw();
        }
        gen::title::TitleOptions::Draw();
        DrawTitleSelector();
        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();
        ArmSplitIRQ();

        fadeFrameCounter = 0;
        if constexpr (!kUiOnOwnPanel) PlaceStandingSprites();
        nmiState = kFadeFromOptions;
    }

    TITLE static void nmi_handler_drawMenu() {
        gen::gameOptions::gameOptions::Erase();
        gen::title::TitleOptions::Draw();
        DrawTitleSelector();
        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();
        ArmSplitIRQ();

        nmiState = kIdle;
    }

    static u8 FadeStep(const u8 colour) {
        if ((colour & 0xf0) == 0) return 0x1f;
        return static_cast<u8>(colour - 0x10);
    }

    TITLE static void BuildPaletteFadePhases() {
        CallLevelGraphics([] {
            u8* dst = paletteFadePhases[0];
            *dst++ = BGColours[0]; *dst++ = BGColours[1]; *dst++ = BGColours[2]; *dst++ = BGColours[3];
            *dst++ = BGColours[5]; *dst++ = BGColours[6]; *dst++ = BGColours[7];
            *dst++ = BGColours[9]; *dst++ = BGColours[10]; *dst++ = BGColours[11];
            *dst++ = maryColors[0]; *dst++ = maryColors[1]; *dst = maryColors[2];
        });
        for (u8 phase = 1; phase < kFadePhaseCount; ++phase) {
            for (u8 i = 0; i < sizeof(paletteFadePhases[0]); ++i) {
                paletteFadePhases[phase][i] = FadeStep(paletteFadePhases[phase - 1][i]);
            }
        }
    }

    static void WritePaletteFadePhase(const u8 phase) {
        const u8* src = paletteFadePhases[phase];
        for (const auto&[offset, count] : kFadeEntries) {
            ppu::pal::WriteFromBuffer(offset, src, count);
            src += count;
        }
    }

    static bool StepPaletteFade() {
        if (fadePhase >= kFadePhaseCount - 1) return false;
        WritePaletteFadePhase(++fadePhase);
        return fadePhase < kFadePhaseCount - 1;
    }

    static bool StepPaletteFadeIn() {
        if (fadePhase == 0) return false;
        WritePaletteFadePhase(--fadePhase);
        return fadePhase != 0;
    }

#if TARGET_GC
    static void ApplyWidescreenChange(const bool on) {
        const u8 mask = ppu::PPUMASK;
        ppu::PPUMASK = 0;

        video::ogc::SetWidescreen(on);

        kMenuNT = video::viewport_tx() < 32 ? 32 : video::viewport_tx();

        ppu::Flush((windows::ui + blob::ui::hud_whitespace), 0xff);

        // Re-resolve every UI anchor through each scene's OWN top-level Make(),
        // not the two Canvas ones -- those reach only what is under a Canvas,
        // and this scene has four nodes outside them. Each Make() also zeroes
        // its scene's running state, which must not happen here: the display
        // changing shape is no reason to throw away the player's place in the
        // menu, so both scenes go through the same save/restore.
        namespace ac = gen::options::audioCanvas;
        const u8 musicPct = [] {
            const Rect r = ac::musicSlider::rect;
            return ui::impl::SliderPercent(r.size.x, ac::musicSlider::amount);
        }();
        const u8 sfxPct = [] {
            const Rect r = ac::SFXSlider::rect;
            return ui::impl::SliderPercent(r.size.x, ac::SFXSlider::amount);
        }();

        const u8 videoIndex  = gen::options::videoCanvas::index;
        const u8 audioIndex  = gen::options::audioCanvas::index;
        const u8 titleOption = gen::title::TitleOptions::option;
        const u8 playOption  = gen::gameOptions::gameOptions::option;

        const SaveFile::Config cfg = saveData.config;

        gen::options::Make();
        gen::title::Make();
        gen::about::Make();
        gen::gameOptions::Make();

        saveData.config = cfg;
        gen::options::videoCanvas::index  = videoIndex;
        gen::options::audioCanvas::index  = audioIndex;
        gen::title::TitleOptions::option  = titleOption;
        gen::gameOptions::gameOptions::option = playOption;

        {
            const Rect mr = ac::musicSlider::rect;
            const Rect sr = ac::SFXSlider::rect;
            ac::musicSlider::amount = ui::impl::SliderAmountFor(mr.size.x, musicPct);
            ac::SFXSlider::amount   = ui::impl::SliderAmountFor(sr.size.x, sfxPct);
            audio::TrackVolume(ui::impl::SliderPercent(mr.size.x, ac::musicSlider::amount));
        }

        // DrawLevelPreview is written for a cold start, so the two things it
        // does for one are undone here. It uploads the unfaded palettes, so the
        // fade goes back over the top -- the preview has to stay black behind
        // the page. And it places the characters on the ground, which is
        // precisely what this page must not show: they were parked once for the
        // whole page, and OAM is refreshed immediately after this returns.
        DrawLevelPreview();
        WritePaletteFadePhase(fadePhase);
        ParkStandingSprites();
        InitTitleScreen();
        DrawOptionsPanel();
        DrawAboutPage(aboutShown);

        if (canvasEntered) SelectFocusedComponent();
        else               PlaceOptionsCorners();

        ppu::PPUMASK = mask;
    }
#endif

    OPTIONS static void nmi_handler_fadeToOptions() {
        ui::impl::AnimateSelector();
        oam::RefreshSprites(OAMBuffer);
        mmc3::AcknowledgeScanlineIRQ();

        bool stillFading;
        if constexpr (!kUiOnOwnPanel) {
            stillFading = true;
            if (++fadeFrameCounter >= kFadeStepFrames) {
                fadeFrameCounter = 0;
                stillFading = StepPaletteFade();
            }
        } else stillFading = false;

        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();

        ArmSplitIRQ();

        if (!stillFading) {
            if constexpr (!kUiOnOwnPanel) ParkStandingSprites();
            nmiState = kLockOptions;
        }
    }

    OPTIONS static void nmi_handler_lockOptions() {
        ui::impl::ParkSelector();
        gen::title::TitleOptions::Erase();
        mmc3::AcknowledgeScanlineIRQ();
        oam::RefreshSprites(OAMBuffer);

        if constexpr (kUiOnOwnPanel) {
            ClearUiBand();
            if (aboutPage) DrawAboutPage(0);
            else           DrawOptionsPanel();
        } else if (aboutPage && aboutShown != 0) {
            DrawAboutPage(0);   // left on a later page last time; the screen is still black
        }

        lockAnimScanline = static_cast<u16>(SplitRow()) << 3;
        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();

        ArmSplitIRQ();

        if constexpr (kUiOnOwnPanel) {
            lockAnimScanline = 0;
            if (!aboutPage) PlaceOptionsCorners();
            nmiState = kLocked;
            return;
        }

        nmiState = kLockAnim;
    }

    OPTIONS static void nmi_handler_lockAnim() {
        ui::impl::AnimateSelector();
        oam::RefreshSprites(OAMBuffer);

        cexpr(DEMO_30FPS) u16 step = TransitionStep();
        lockAnimScanline = lockAnimScanline > step
            ? static_cast<u16>(lockAnimScanline - step) : 0;

        ppu::SetScroll({PageScrollX(), PreviewScrollYForPixels(lockAnimScanline)});
        BankMenuTiles();

        if (lockAnimScanline == 0) {
            if (!aboutPage) PlaceOptionsCorners();
            nmiState = kLocked;
        }
    }

    OPTIONS static void nmi_handler_locked() {
        ui::impl::AnimateSelector();
        ui::impl::AnimateCorners();
        SpendCanvasInput();
        SpendCanvasClick();
        if (aboutPage && aboutWant != aboutShown) DrawAboutPage(aboutWant);
        oam::RefreshSprites(OAMBuffer);

        if constexpr (kUiOnOwnPanel) {
            ppu::SetScroll({0, PreviewScrollY()});
            BankPreviewTiles();
            ArmSplitIRQ();
            return;
        }

        ppu::SetScroll({PageScrollX(), PreviewScrollYForPixels(0)});

        BankMenuTiles();
    }

    OPTIONS static void nmi_handler_lockAnimReverse() {
        ui::impl::AnimateSelector();
        ParkOptionsCorners();
        oam::RefreshSprites(OAMBuffer);

        const u16 target = static_cast<u16>(SplitRow()) << 3;
        cexpr(DEMO_30FPS) u16 step = TransitionStep();
        const u16 next = static_cast<u16>(lockAnimScanline + step);
        lockAnimScanline = next < target ? next : target;
        if constexpr (kUiOnOwnPanel) lockAnimScanline = target;

        if (lockAnimScanline >= target) {
            // The menu's data is in the title bank, so the next NMI draws it.
            ppu::SetScroll({0, PreviewScrollY()});
            BankPreviewTiles();
            ArmSplitIRQ();
            nmiState = kMenuReturn;
            return;
        }

        ppu::SetScroll({PageScrollX(), PreviewScrollYForPixels(lockAnimScanline)});
        BankMenuTiles();
    }

    OPTIONS static void nmi_handler_fadeFromOptions() {
        ui::impl::AnimateSelector();
        oam::RefreshSprites(OAMBuffer);

        bool stillFading;
        if constexpr (!kUiOnOwnPanel) {
            stillFading = true;
            if (++fadeFrameCounter >= kFadeStepFrames) {
                fadeFrameCounter = 0;
                stillFading = StepPaletteFadeIn();
            }
        } else stillFading = false;

        ppu::SetScroll({0, PreviewScrollY()});
        BankPreviewTiles();
        ArmSplitIRQ();

        if (!stillFading) {
            aboutPage = false;
            optionsLocked = false;
            nmiState = kIdle;
        }
    }

    void irq_handler() {
        mmc3::AcknowledgeScanlineIRQ();
#ifdef TARGET_NES
        if (!splitArmed) {
            if (demo::level::warmReady) demo::level::WarmVBlankIrq();   // PLAY: play's chain from here
            else if (irqVBlank) VBlankWork();
            return;
        }
        splitArmed = false;
        ApplySplit();
        if (irqVBlank) mmc3::ScheduleScanlineIRQ(vblankLatch, {0, video::viewport_py()});
        return;
#endif
        ApplySplit();
    }

#ifdef TARGET_NES
    // PLAY's slide: under the HUD's rows, the level's tiles. Its own handler, as
    // a test in ApplySplit's path would land the menu split late.
    static void EntryBankIrq() {
        mmc3::AcknowledgeScanlineIRQ();
        tech::SpinWait(kHudSwitchDelay);   // into hblank: the edge row's line finishes in the HUD's tiles
        mmc3::SwitchCHRBank(mmc3::chr3Control, animation::bank[1]);
        pIRQ = irq_handler;
        splitArmed = entryChainBand;   // the menu band's split next, else vblank
        if (entryChainBand) {
            entryChainBand = false;
            mmc3::ScheduleScanlineIRQ(entryBandLatch, {0, 0});
            return;
        }
        mmc3::ScheduleScanlineIRQ(vblankLatch, {0, video::viewport_py()});
    }
#endif

    static void ApplySplit() {
        if constexpr (kUiBankSplit) {
            BankMenuTiles();
            return;
        }
        // Scroll and menu tiles land together; SplitDelay times both.
        raster::MidFrameScroll(ppu::CartesianToScroll({static_cast<u16>(kMenuNT << 3), kMenuBandOriginPy}),
                               SplitDelay(), mmc3::chr3Control, mmc3::BankOf<blob::ui::__lma>());
        // The menu chrome, just after: the band's first rows land under the old R4.
        mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma + mmc3::kChrBankSize>()>(mmc3::chr4Control);
    }

    void InitTitleScreen() {
        gen::title::GameTitle::Draw();
    }

    static oam::oam_t Clear(const u16) {
        return demo::ParkedSpriteY();
    }

    static oam::oam_t StandingTile(const u16 i) {
        const u8 pair = gen::mary_standing::Get()[i / 2] & 0xFE;
        return static_cast<oam::oam_t>(pair + (i % 2));
    }

    // Facing left swaps the two columns and flips each.
    static void PlaceStandingX(const u8 slot, const oam::oam_t x, const bool left) {
        static_assert(kPlayerSprites == 4, "assumes a 2x2 standing sprite");
        for (u8 i = 0; i < kPlayerSprites; i++) {
            OAMBuffer[slot + i].x          = static_cast<oam::oam_t>(x + ((i / 2) ^ left) * 8);
            OAMBuffer[slot + i].attributes = left ? 0x40 : 0;
        }
    }

    static void PlaceStandingY(const u8 slot, const oam::oam_t y) {
        for (u16 i = 0; i < kPlayerSprites; i++) {
            OAMBuffer[slot + i].y = static_cast<oam::oam_t>(y + (i % 2) * 8);
        }
    }


    // PLAY: the band slides off in step with the preview, so the level's bottom
    // edge stays on it. Once the HUD's text rows show, R3 is the HUD's at the top
    // and the level's from the band's blank rows; the menu band's split follows.
    OPTIONS static void nmi_handler_enter() {
#ifdef TARGET_NES
        if (entryHud < kEntryHudSteps) {
            demo::level::entryStep = entryHud++;
            InColdBank(demo::level::WriteEntryStep);
        }

        const u8  d0   = static_cast<u8>(PreviewScrollY());
        const u8  k    = entryPx;
        const u8  d    = static_cast<u8>(d0 - k);
        const u16 top  = static_cast<u16>(SplitRow()) << 3;
        const u16 band = static_cast<u16>(top + k);

        if (!entryDone) {   // once done, OAMBuffer is play's to fill (PrepareWarmEntry)
            PlaceStandingSpritesAt(d);
            OAMBuffer[kSelectorSlot].y = band < kBandLast
                ? static_cast<oam::oam_t>(entrySelY + (band - top)) : demo::ParkedSpriteY();
            oam::RefreshSprites(OAMBuffer);
        }

        ppu::SetScroll({0, d});
        BankPreviewTiles();
        entryChainBand = false;
        if (d < 32) {   // the HUD band shows: R3 the HUD's down to its bottom edge
            const u16 hud = static_cast<u16>(32 - d + kHudSwitchSlack);
            mmc3::SwitchCHRBank<mmc3::BankOf<blob::ui::__lma>()>(mmc3::chr3Control);   // R3: the HUD's
            ArmSplitIRQForPixels(hud);
            pIRQ = EntryBankIrq;
            if (band < kBandLast) {   // counted as vblankLatch is: from the split's row
                entryChainBand = true;
                entryBandLatch = static_cast<u8>(band - SplitLatency() - hud);   // measured: one more than vblankLatch's sum
                vblankLatch    = static_cast<u8>(kVBlankIrqRow - band);
            }
        } else if (band < kBandLast) {
            ArmSplitIRQForPixels(band);
        }

        const u8 step = d > kHudFirstD ? kEntryStepFast : kEntryStepSlow;
        if (k >= d0) entryDone = true;
        else         entryPx = static_cast<u8>(d0 - k > step ? k + step : d0);
#else
        nmiState = kIdle;
#endif
    }

    TITLE static NI void DrawLevelPreview() {
        using namespace demo::level;

        if (const bool loaded = mmc3::CallInBlock<level_code_tag>([] { return LoadLevel(0); }); !loaded) return;

        constexpr u16 tyBase = kHudRows * 2;
        constexpr u8  kPreviewRows = 15 - kHudRows;   // metatile rows under the HUD on a 240px screen
        u16 firstCol, firstRow;

#ifdef TARGET_NES
        // The level's first frame, drawn as play keeps it (a ring), so PLAY can
        // hand it over as it stands. Not a ring shorter than a page: it would
        // wrap through the HUD band. Those fade.
        seamless = levelHeight >= kRingSlotsMax;
        if (seamless) {
            mmc3::CallInBlock<cold_tag>(PreviewPlacePlayers);
            mmc3::CallInBlock<level_code_tag>(PreviewSeed);
            mmc3::CallInBlock<stream_tag>(StreamPreview);
            firstCol = static_cast<u16>(cameraX >> 4);
            firstRow = static_cast<u16>(cameraY >> 4);
        } else
#endif
        {
            // Framed as the level will open: camera centred on player 1, whose feet
            // sit two rows above the preview's bottom (the part the split shows).
            cexpr(PNES_FIXED_VIEWPORT) u16 centre = static_cast<u16>(video::viewport_px() >> 1);
            u16 cam = levelSpawn[0].x > centre ? static_cast<u16>(levelSpawn[0].x - centre) : 0;
            if (cam > maxCameraX) cam = maxCameraX;
            firstCol = static_cast<u16>(cam >> 4);
            cexpr(PNES_FIXED_VIEWPORT) u16 wantMt   = static_cast<u16>((video::viewport_tx() + 1) >> 1);
            const u16 colsWide = nColumns - firstCol < wantMt ? static_cast<u16>(nColumns - firstCol) : wantMt;

            const u16 feetRow  = static_cast<u16>((levelSpawn[0].y + 16) >> 4);
            firstRow = feetRow > kPreviewRows - 2 ? static_cast<u16>(feetRow - (kPreviewRows - 2)) : 0;
            const u16 lastFirst = levelHeight > kPreviewRows ? static_cast<u16>(levelHeight - kPreviewRows) : 0;
            if (firstRow > lastFirst) firstRow = lastFirst;

            const u16 previewTileCols = static_cast<u16>(colsWide * 2);
            const u8  previewRow      = static_cast<u8>(firstRow);
            const u8  previewRows     = levelHeight < kPreviewRows ? levelHeight : kPreviewRows;   // a short level shows whole
            const u16 col             = firstCol;
            mmc3::CallInBlock<cold_tag>([col, previewTileCols, previewRow, previewRows] {
                PopulateNameTableColumns(col, previewTileCols, previewRow, previewRows);
            });
        }

        CallLevelGraphics([] {
            ppu::WriteFromBufferToNameTable({static_cast<u16>(video::viewport_tx() - ::tech::nes_str::length(msg_mary)), 0}, SIZED_STR(msg_mary), 0);
        });
        constexpr u8 coinUI[] = {windows::ui + blob::ui::hud_coin, windows::ui + (blob::ui::font + 0), windows::ui + (blob::ui::font + 0)};
        ppu::WriteFromBufferToNameTable({static_cast<u16>(video::viewport_tx() - sizeof(coinUI)), 1}, SIZED_OBJ(coinUI), 0);

        CallLevelGraphics([] {
            oam::PopulateFromProvider(OAMBuffer, kPlayerOneSlot, oam::tile,
                                      StandingTile, kPlayerSprites);
#ifdef PLAYER2_SUPPORTED
            oam::PopulateFromProvider(OAMBuffer, kPlayerTwoSlot, oam::tile,
                                      StandingTile, kPlayerSprites);
#endif
            palette::Set(ppu::SPRITE_0 + 1, SIZED_OBJ(maryColors));
            palette::Set(0, BGColours, 4);
            palette::Set(5, BGColours + 5, 3);
            palette::Set(9, BGColours + 9, 3);
        });

        // Each player where its spawn falls in the drawn patch (the ring's: x as play's first frame).
        cexpr(PNES_FIXED_VIEWPORT) auto maxX = static_cast<i16>(video::viewport_px() - 16);
        for (u8 i = 0; i < 2; ++i) {
            const i16 x = static_cast<i16>(levelSpawn[i].x - (firstCol << 4));
            standingX[i]    = static_cast<oam::oam_t>(x < 0 ? 0 : (x > maxX ? maxX : x));
            standingNtY[i]  = static_cast<i16>(levelSpawn[i].y - (firstRow << 4) + tyBase * 8);
        }
#ifdef TARGET_NES
        if (seamless) {
            standingX[0] = player1.actor.screen.x;
#ifdef PLAYER2_SUPPORTED
            standingX[1] = player2.actor.screen.x;   // pulled on-screen, as play's
#endif
        }
#endif
        PlaceStandingX(kPlayerOneSlot, standingX[0], levelSpawnFlags[0] & kSpawnFaceLeft);
#ifdef PLAYER2_SUPPORTED
        PlaceStandingX(kPlayerTwoSlot, standingX[1], levelSpawnFlags[1] & kSpawnFaceLeft);
#endif
        PlaceStandingSprites();
    }

    static void PlaceStandingSprites() {
        cexpr(TARGET_GBA) u16 spriteScroll = (!kUiOnOwnPanel && video::panel_ty(0) < 30)
            ? 0
            : PreviewScrollY();
        PlaceStandingSpritesAt(spriteScroll);
    }

    static void PlaceStandingSpritesAt(const u16 spriteScroll) {
        const auto screenY = [spriteScroll](const i16 ntY) {
            const i16 y = static_cast<i16>(ntY - static_cast<i16>(spriteScroll));
            return y < 0 ? demo::ParkedSpriteY() : static_cast<oam::oam_t>(y);
        };
        PlaceStandingY(kPlayerOneSlot, screenY(standingNtY[0]));
#ifdef PLAYER2_SUPPORTED
        PlaceStandingY(kPlayerTwoSlot, p2Shown ? screenY(standingNtY[1]) : demo::ParkedSpriteY());
#endif
    }

    static void ParkStandingSprites() {
        PlaceStandingY(kPlayerOneSlot, demo::ParkedSpriteY());
#ifdef PLAYER2_SUPPORTED
        PlaceStandingY(kPlayerTwoSlot, demo::ParkedSpriteY());
#endif
    }

}

namespace ui::impl {
    u8 SelectorSlot() { return title::kSelectorSlot; }
    vec2<u16> SelectorScroll() { return title::MenuBandScroll(); }
    u8 CornerSlot() { return title::kCornerSlot; }

    vec2<u16> CanvasScroll() { return {0, title::PreviewScrollYForPixels(0)}; }

    bool SfxEnabled() {
#ifdef TARGET_NES
        return gen::options::audioCanvas::disableSFX::Enabled();
#else
        return true;
#endif
    }

    u8 SfxLevel() {
#ifdef TARGET_NES
        return 0;
#else
        namespace ac = gen::options::audioCanvas;
        cexpr(PNES_FIXED_VIEWPORT) Rect r = ac::SFXSlider::rect;
        if (!r.size.x) return ac::SFXSlider::amount ? 255 : 0;
        return SliderCoefficient(r.size.x, ac::SFXSlider::amount);
#endif
    }
}