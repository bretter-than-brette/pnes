/**
 * @file video.cpp
 * @brief PS2 presentation backend for the shared software PPU (ps2sdk + gsKit).
 *
 * The GS's VRAM is not CPU-addressable at all, unlike the PSP's: every pixel has
 * to arrive via a GIF/DMA transfer, which is what a textured quad is for. So the
 * core renders the native 256x240 frame into an ARGB8888 staging buffer in EE
 * RAM, this uploads it as one texture per frame and draws one scaled quad.
 *
 * Widescreen is anamorphic: the TV type comes from the console's system config
 * and picks 40 or 52 tiles of world, squeezed into the same 640px framebuffer.
 */
#include "internal.hpp"

#include <sifrpc.h>
#include <iopcontrol.h>
#include <kernel.h>
#include <gsKit.h>
#include <osd_config.h>
#include <dmaKit.h>

#include <pnes/video.hpp>
#include <pnes/interrupts.hpp>
#include <pnes/logger.hpp>
#include "../emu/emu.hpp"

#include <cstring>

u16 ps2_world_tx = 40;

static constexpr u16 WORLD_TX_4_3  = 40;   // 320px: exactly 4:3 at 240 lines
static constexpr u16 WORLD_TX_16_9 = 52;   // 416px: ~16:9, kept on the 32px attribute grid
static constexpr int VP_W_MAX = WORLD_TX_16_9 << 3;
static constexpr int VP_H     = 240;

static GSGLOBAL  *gsGlobal = nullptr;
static GSTEXTURE  frameTex;

alignas(64) static u32 frameBuf[VP_W_MAX * VP_H];

static constexpr float SCREEN_W = 640.0f;
// Exactly 2x VP_H: at 448, nearest sampling gave 32 rows one line instead of two.
// gsKit centres it in the mode's display area (NTSC 480, PAL 576 lines).
static constexpr float SCREEN_H = VP_H * 2.0f;

// The framebuffer always spans the whole TV, so only the display aspect sets
// how wide square world pixels come out; 52 tiles is a touch under 16:9.
static float quad_w  = SCREEN_W;
static float quad_x0 = 0.0f;
static constexpr float QUAD_H  = SCREEN_H;
static constexpr float QUAD_Y0 = 0.0f;

// A real kernel wait on vblank rather than a spin, which is what lets the kernel
// switch to the audio thread at all -- see src/ps2/audio.cpp on why that only
// donates time that actually exists.
static s32 vblank_sema = -1;

// Half rate for now (30fps at 60Hz, 25 at 50Hz): a flip every second vblank.
static constexpr u32 kVblanksPerFrame = 2;
static volatile u32 vblank_count = 0;
static u32 last_flip = 0;

static s32 vblank_handler(s32) {
    vblank_count = vblank_count + 1;
    iSignalSema(vblank_sema);
    ExitHandler();
    return 0;
}

static void vblank_pacing_init() {
    ee_sema_t sema{};
    sema.init_count = 0;
    sema.max_count  = 1;
    const s32 sid = CreateSema(&sema);
    if (sid < 0) {
        log("irq::init: CreateSema failed (%d), falling back to gsKit CSR spin", sid);
        return;
    }
    vblank_sema = sid;

    if (AddIntcHandler(INTC_VBLANK_S, vblank_handler, 0) < 0) {
        log("irq::init: AddIntcHandler(INTC_VBLANK_S) failed, falling back to gsKit CSR spin");
        vblank_sema = -1;
        return;
    }
    EnableIntc(INTC_VBLANK_S);
}

static void present_flip() {
    gsKit_queue_exec(gsGlobal);

    if (vblank_sema >= 0) {
        do WaitSema(vblank_sema); while (vblank_count - last_flip < kVblanksPerFrame);
        last_flip = vblank_count;
    } else {
        for (u32 i = 0; i < kVblanksPerFrame; i++) gsKit_vsync_wait();
    }

    gsKit_display_buffer(gsGlobal);
    gsKit_switch_context(gsGlobal);
    gsKit_setactive(gsGlobal);
}

static inline u32 argb_to_rgba(const u32 p) {
    return (p & 0xFF00FF00u) | ((p & 0x00FF0000u) >> 16) | ((p & 0x000000FFu) << 16);
}

static void present_frame() {
    const int vp_w = video::viewport_px();
    emu::GenerateFrame(frameBuf, vp_w);

    for (int i = 0; i < vp_w * VP_H; i++) frameBuf[i] = argb_to_rgba(frameBuf[i]);

    gsKit_texture_upload(gsGlobal, &frameTex);

    gsKit_clear(gsGlobal, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x00, 0x00));
    gsKit_prim_sprite_texture(gsGlobal, &frameTex,
                               quad_x0, QUAD_Y0, 0.0f, 0.0f,
                               quad_x0 + quad_w, QUAD_Y0 + QUAD_H, static_cast<float>(vp_w), static_cast<float>(VP_H),
                               1, GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0x00));

    present_flip();
}

static void present_blank() {
    gsKit_clear(gsGlobal, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x00, 0x00));
    present_flip();
}

namespace video {

void WaitForPresent() {
    if (quit) return;

    if (ppu::PPUMASK & (ppu::mask::BG | ppu::mask::SPRITE)) {
        present_frame();
    } else {
        present_blank();
    }

    emu::EndOfFrame();
}

// gsKit_check_rom already read the console's region into Mode.
bool DetectRefresh() {
    return gsGlobal && gsGlobal->Mode == GS_MODE_PAL;
}

}   // namespace video

void irq::init() {
    log("irq::init: entered");
    sceSifInitRpc(0);

    // A clean IOP before any driver loads: whatever the BIOS or loader left
    // resident (e.g. XMCMAN) makes our rom0 drivers refuse to load.
    while (!SifIopReset("", 0)) {}
    while (!SifIopSync()) {}
    sceSifInitRpc(0);
    log("irq::init: IOP reset, RPC up");

    // TV_SCREEN_FULL means "stretch 4:3 to fill", so only an explicit 16:9 widens.
    const bool widescreen = configGetTvScreenType() == TV_SCREEN_169;
    ps2_world_tx = widescreen ? WORLD_TX_16_9 : WORLD_TX_4_3;
    const float aspect = widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    quad_w  = SCREEN_W * static_cast<float>(video::viewport_px()) / (VP_H * aspect);
    quad_x0 = (SCREEN_W - quad_w) / 2.0f;
    log("irq::init: %s, %u tiles wide", widescreen ? "16:9" : "4:3", ps2_world_tx);

    emu::InitMemory(video::vram_bytes());
    log("irq::init: emu::InitMemory returned");

    gsGlobal = gsKit_init_global();
    log("irq::init: gsKit_init_global returned");
    gsGlobal->Mode            = gsKit_check_rom();   // GS_MODE_NTSC or GS_MODE_PAL, from the console's own ROM
    gsGlobal->Interlace       = GS_INTERLACED;
    gsGlobal->Field           = GS_FIELD;
    gsGlobal->Width           = static_cast<int>(SCREEN_W);
    gsGlobal->Height          = static_cast<int>(SCREEN_H);
    gsGlobal->PSM             = GS_PSM_CT24;
    gsGlobal->PSMZ            = GS_PSMZ_16S;
    gsGlobal->DoubleBuffering = GS_SETTING_ON;
    gsGlobal->ZBuffering      = GS_SETTING_OFF;       // flat 2D textured quad; no depth test needed
    gsGlobal->PrimAlphaEnable = GS_SETTING_OFF;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    log("irq::init: dmaKit init returned");

    gsKit_init_screen(gsGlobal);
    log("irq::init: gsKit_init_screen returned");
    gsKit_mode_switch(gsGlobal, GS_ONESHOT);
    gsKit_clear(gsGlobal, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x00, 0x00));
    log("irq::init: gsKit_clear returned");

    gsGlobal->FirstFrame = GS_SETTING_OFF;

    vblank_pacing_init();
    log("irq::init: vblank pacing installed (sema=%d)", vblank_sema);

    frameTex.Width  = video::viewport_px();
    frameTex.Height = VP_H;
    frameTex.PSM    = GS_PSM_CT32;
    frameTex.Filter = GS_FILTER_NEAREST;   // crisp NES pixels, same convention every other backend keeps
    frameTex.Mem    = frameBuf;
    frameTex.Vram   = gsKit_vram_alloc(gsGlobal,
                                        gsKit_texture_size_ee(frameTex.Width, frameTex.Height, frameTex.PSM),
                                        GSKIT_ALLOC_USERBUFFER);

    std::memset(frameBuf, 0, sizeof(frameBuf));
    log("irq::init: texture/frameBuf setup done");

    input_init();
    log("irq::init: input_init returned");
}

void irq::post() {
}
