/**
 * @file video.cpp
 * @brief Native 2D-hardware presentation backend for the GBA (libgba).
 *
 * The DS backend's model: the GBA is a 2D tile console close enough to the NES
 * PPU that this hands it the PPU's own primitives rather than rasterising. CHR
 * expands to 4bpp tiles at init, paletteRAM becomes BGR555, the nametable becomes
 * a 512x256 text BG, and the OAM shadow goes straight into OAM. Pixel 0 is
 * transparent on both, which reproduces NES transparency for free.
 *
 * Layers are BG0 (layer 0) and BG1 (layer 1, in front), one map each. The maps
 * are kept by write-through: ppu::WriteNametable updates the entries a byte
 * shows, so a frame DMAs only what changed. A full rebuild runs only when the
 * BG pattern table or the mirroring moves. Window 0 hides a layer per line.
 *
 * Driven by emu::GenerateBands, with each band's scroll and CHR atlas recorded
 * into per-scanline tables an HBlank interrupt programs line by line -- so the
 * mid-frame raster scroll, the sprite-0 split and mid-frame CHR bank switches
 * need no per-pixel CPU work.
 *
 * The 240x160 panel is the first target narrower than the NES as well as
 * shorter, so this is a window onto the unaltered 256x240 world; PPU VRAM stays
 * a full 32-wide nametable, which is where the sub-tile scroll margin lives.
 *
 * Performance: the ARM7TDMI is ~4x slower than the DS's cached ARM9 and runs
 * from wait-stated GamePak ROM, so the per-frame hot path is IWRAM_CODE and the
 * shadows it touches are .bss (which is IWRAM here). The large cold buffers,
 * the CHR atlas staging areas, are pushed to EWRAM so they do not crowd them
 * out. There is no data cache on the ARM7, so no flushes before the DMAs.
 */
#include "internal.hpp"

#include <pnes/video.hpp>
#include <pnes/interrupts.hpp>
#include "../emu/emu.hpp"

#include <gba.h>
#include <string.h>

static constexpr u32 nes_rgb[64] = {
    0xFF626262, 0xFF012090, 0xFF1B0CA4, 0xFF3B009E,
    0xFF520080, 0xFF5A004E, 0xFF521610, 0xFF3F2E00,
    0xFF234400, 0xFF0A5200, 0xFF005804, 0xFF004E30,
    0xFF003C62, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFABABAB, 0xFF1F56D8, 0xFF423CF2, 0xFF6E24EC,
    0xFF9218C4, 0xFF9E1A80, 0xFF933434, 0xFF7A5200,
    0xFF576E00, 0xFF2E8400, 0xFF118E0E, 0xFF008848,
    0xFF007898, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFFBFBFB, 0xFF6BA4FF, 0xFF8C88FF, 0xFFB87AFF,
    0xFFE072FF, 0xFFF076D0, 0xFFE88C78, 0xFFCCA830,
    0xFFA8C410, 0xFF7EDC24, 0xFF5AE84E, 0xFF48E490,
    0xFF48D4E0, 0xFF4E4E4E, 0xFF000000, 0xFF000000,
    0xFFFBFBFB, 0xFFBED4FF, 0xFFCACAFF, 0xFFDCC4FF,
    0xFFECC0FF, 0xFFF2C0EA, 0xFFF2C8C4, 0xFFE8D4A4,
    0xFFD8E09C, 0xFFC8EC9C, 0xFFBCF0AC, 0xFFB4F0CC,
    0xFFB4E8F0, 0xFFB8B8B8, 0xFF000000, 0xFF000000,
};

static constexpr int SCREEN_H    = 160;          // visible scanlines
static constexpr unsigned LINES_TOTAL = 228;     // total scanlines (160 visible + 68 vblank)
static constexpr int MAP_COLS    = 64;           // 512px / 8
static constexpr int MAP_ROWS    = 64;           // 2 x (256px / 8)
static constexpr int CHR_TILES   = 512;          // NES tiles in 8 KB CHR
static constexpr int GBA_TILE_SZ = 32;           // bytes per 4bpp 8x8 GBA tile
static constexpr int CHR_WINDOWS = 8;            // 8 KiB of CHR space / 1 KiB
static constexpr int CHR_SLOTS   = 3;            // atlases resident at once

static constexpr int LAYERS          = video::layer_count();
static constexpr int PRIO_BG         = 2;   // layer 0
static constexpr int PRIO_BG1        = 1;   // layer 1, in front of it
static constexpr int PRIO_SPR_FRONT  = 0;
static constexpr int PRIO_SPR_BEHIND = 3;
static_assert(LAYERS <= 2, "the GBA map region holds two 512x512 maps");

namespace {

constexpr u32 DCNT_MODE0    = 0x0000;   // tiled mode 0
constexpr u32 DCNT_BG0      = 0x0100;   // BG0 enable (bit 8)
constexpr u32 DCNT_BG1      = 0x0200;   // BG1 enable (bit 9)
constexpr u32 DCNT_WIN0     = 0x2000;   // window 0 enable (bit 13)
constexpr u16 WIN_OBJ       = 0x0010;   // WININ: sprites inside window 0
constexpr u32 DCNT_OBJ      = 0x1000;   // OBJ enable (bit 12)
constexpr u32 DCNT_OBJ_1D   = 0x0040;   // 1D OBJ tile mapping (bit 6)
constexpr u16 DSTAT_HBL_IRQ = 0x0010;   // DISPSTAT HBlank-IRQ enable (bit 4)

constexpr u16 BGCNT_512x256 = 0x4000;   // size field = 1 (bits 14-15)
constexpr u16 BGCNT_512x512 = 0xC000;   // size field = 3 (bits 14-15) -- four screenblocks, 2x2
inline u16 BGCNT_CHARBASE(int n) { return static_cast<u16>(n << 2); }  // bits 2-3
inline u16 BGCNT_MAPBASE(int n)  { return static_cast<u16>(n << 8); }  // bits 8-12

constexpr u16 ATTR0_DISABLE = 0x0200;   // affine flag 0 + disable bit -> hidden
constexpr u16 ATTR1_HFLIP   = 0x1000;
constexpr u16 ATTR1_VFLIP   = 0x2000;

// Charblock 1 holds the map, so atlases live in 0, 2 and 3.
constexpr int kSlotBlock[CHR_SLOTS] = {0, 2, 3};

inline u8*  bg_tiles(const int slot) { return reinterpret_cast<u8*>(0x06000000 + kSlotBlock[slot] * 0x4000); }
inline u16* bg_map(const int layer) { return reinterpret_cast<u16*>(0x06004000 + layer * 0x2000); }
inline u8*  obj_tiles() { return reinterpret_cast<u8*>(0x06010000); }
inline u16* bg_pal()    { return reinterpret_cast<u16*>(0x05000000); }
inline u16* obj_pal()   { return reinterpret_cast<u16*>(0x05000200); }
inline void* oam_mem()  { return reinterpret_cast<void*>(0x07000000); }

struct ObjAttr { u16 a0, a1, a2, fill; };

alignas(4) u16 g_map_shadow[MAP_COLS * MAP_ROWS];               // layer 0, IWRAM
EWRAM_BSS alignas(4) u16 g_map_shadow1[MAP_COLS * MAP_ROWS];    // layer 1: no IWRAM left
inline u16* map_shadow(const int layer) { return layer ? g_map_shadow1 : g_map_shadow; }
bool g_map_dirty[2];                // written since its last DMA
bool g_map_valid;                   // the shadows match the key below
int  g_map_atlas0, g_map_gw, g_map_gh;
alignas(4) ObjAttr g_oam_shadow[128];

// One atlas per distinct CHR bank state, keyed by where each 1 KiB window
// resolves. Staged in EWRAM; a miss re-expands and uploads only the windows
// whose bank moved.
struct ChrKey { u32 base[CHR_WINDOWS]; };

constexpr int kWinTiles = CHR_TILES / CHR_WINDOWS;     // 64 tiles per 1 KiB
constexpr int kWinBytes = kWinTiles * GBA_TILE_SZ;     // 2 KiB of 4bpp

EWRAM_BSS alignas(4) u8 g_chr4[CHR_SLOTS][CHR_TILES * GBA_TILE_SZ];
EWRAM_BSS u32 g_expand[256];        // a bitplane byte as eight 4bpp pixels
ChrKey g_slot_key[CHR_SLOTS];
bool   g_slot_valid[CHR_SLOTS];
u8     g_slot_upload[CHR_SLOTS];    // windows awaiting their VRAM upload
u32    g_slot_frame[CHR_SLOTS];     // last frame a band used it, for eviction
u32    g_frame = 1;
ChrKey g_obj_key;
bool   g_obj_valid;
int    g_last_slot;
u16    g_bgcnt;                     // BG0CNT minus the char base

u16          sh_h[SCREEN_H], sh_v[SCREEN_H], sh_cnt[SCREEN_H], sh_win[SCREEN_H];
volatile u16 g_h[SCREEN_H],  g_v[SCREEN_H],  g_cnt[SCREEN_H],  g_win[SCREEN_H];

// WININ for a layer mask: the layers it shows, and sprites always.
inline u16 win_for(const u8 mask) { return static_cast<u16>(WIN_OBJ | (mask & ((1u << LAYERS) - 1))); }

// BG1CNT from BG0CNT: same atlas and size, its own map and priority.
inline u16 bg1cnt(const u16 cnt) {
    return static_cast<u16>((cnt & ~0x1F03u) | BGCNT_MAPBASE(8 + 4) | PRIO_BG1);
}

inline u16 to_bgr555(const u32 argb) {
    const u32 r = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, b = argb & 0xFF;
    return static_cast<u16>((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10));
}

// Pixel x of a bitplane byte (bit 7 - x) lands in nibble x.
void init_expand() {
    for (int b = 0; b < 256; b++) {
        u32 v = 0;
        for (int x = 0; x < 8; x++) v |= static_cast<u32>((b >> (7 - x)) & 1) << (x * 4);
        g_expand[b] = v;
    }
}

IWRAM_CODE void build_chr_window(const int slot, const int w) {
    u32* out = reinterpret_cast<u32*>(g_chr4[slot] + w * kWinBytes);
    for (int t = w * kWinTiles; t < (w + 1) * kWinTiles; t++) {
        const u8* nes = CHR_ROM + ppu::ResolveTile(static_cast<u16>(t * 16));
        for (int row = 0; row < 8; row++)
            *out++ = g_expand[nes[row]] | (g_expand[nes[row + 8]] << 1);
    }
}

// Bit w set where the window resolves differently.
u8 key_diff(const ChrKey& a, const ChrKey& b) {
    u8 diff = 0;
    for (int w = 0; w < CHR_WINDOWS; w++) if (a.base[w] != b.base[w]) diff |= 1u << w;
    return diff;
}

int bit_count(u8 v) { int n = 0; for (; v; v &= v - 1) n++; return n; }

// The slot holding the current bank state, patching one if none does: an empty
// slot first, else the one needing the fewest windows rebuilt, oldest on a tie.
// Slots this frame has claimed are never touched.
IWRAM_CODE int acquire_slot() {
    ChrKey key;
    for (int w = 0; w < CHR_WINDOWS; w++) key.base[w] = ppu::ResolveTile(static_cast<u16>(w * 0x400));

    int victim = -1, victimCost = CHR_WINDOWS + 1;
    for (int s = 0; s < CHR_SLOTS; s++) {
        const int cost = g_slot_valid[s] ? bit_count(key_diff(g_slot_key[s], key)) : -1;
        if (cost == 0) {
            g_slot_frame[s] = g_frame;
            return g_last_slot = s;
        }
        if (g_slot_frame[s] == g_frame) continue;
        if (victim < 0 || cost < victimCost
            || (cost == victimCost && g_slot_frame[s] < g_slot_frame[victim])) {
            victim = s; victimCost = cost;
        }
    }
    if (victim < 0) return g_last_slot;   // more bank states than slots this frame

    const u8 diff = g_slot_valid[victim] ? key_diff(g_slot_key[victim], key) : 0xFF;
    for (int w = 0; w < CHR_WINDOWS; w++) if (diff & (1u << w)) build_chr_window(victim, w);
    g_slot_key[victim]     = key;
    g_slot_valid[victim]   = true;
    g_slot_upload[victim] |= diff;
    g_slot_frame[victim]   = g_frame;
    return g_last_slot = victim;
}

// Copies the windows in mask from slot's staging area to dst.
void upload_windows(const int slot, u8* dst, const u8 mask) {
    for (int w = 0; w < CHR_WINDOWS; w++)
        if (mask & (1u << w)) dmaCopy(g_chr4[slot] + w * kWinBytes, dst + w * kWinBytes, kWinBytes);
}

inline u16 bgcnt_for(const int slot) { return static_cast<u16>(g_bgcnt | BGCNT_CHARBASE(kSlotBlock[slot])); }

IWRAM_CODE void build_palettes() {
    for (int p = 0; p < 4; p++) {
        for (int c = 1; c < 4; c++) {
            bg_pal()[p * 16 + c]  = to_bgr555(nes_rgb[paletteRAM[p * 4 + c]        & 0x3F]);
            obj_pal()[p * 16 + c] = to_bgr555(nes_rgb[paletteRAM[0x10 + p * 4 + c] & 0x3F]);
        }
    }
    bg_pal()[0] = to_bgr555(nes_rgb[paletteRAM[0] & 0x3F]);
}

// The full rebuild; write-through keeps it current after.
IWRAM_CODE void build_map(const int layer) {
    const int atlas0 = g_map_atlas0;
    const emu::NtGeometry geo = emu::ComputeNtGeometry();
    u16* const shadow = map_shadow(layer);
    const int activeRows = 32 * geo.gridH;

    for (int row = 0; row < activeRows; row++) {
        const int nt_row    = row >> 5;
        const int row_in_sb = row & 31;
        const int local_row = row_in_sb % geo.tileH;
        const int row32     = local_row * geo.tileW;
        const int at_roff   = (local_row >> 2) * geo.atW;
        const int at_rbits  = ((local_row >> 1) & 1) * 4;

        for (int col = 0; col < MAP_COLS; col++) {
            const int nt_col    = col >> 5;          // 0 or 1 (which nametable)
            const int local_col = col & 31;
            const int nt_off    = (nt_col + nt_row * geo.gridW) * geo.pageBytes;

            const u8  tile_id = ppu::ReadNametable(static_cast<u16>(nt_off + row32 + local_col), static_cast<u8>(layer));
            const u8  attr    = ppu::ReadNametable(static_cast<u16>(nt_off + geo.ntBytes + at_roff + (local_col >> 2)), static_cast<u8>(layer));
            const int pal     = (attr >> (((local_col >> 1) & 1) * 2 + at_rbits)) & 3;

            const u16 entry = static_cast<u16>((atlas0 + tile_id) | (pal << 12));
            const int sb  = (col >> 5) + nt_row * 2;
            const int idx = sb * 1024 + row_in_sb * 32 + local_col;
            shadow[idx] = entry;
        }
    }
}

// Rebuilds both maps if the BG pattern table or the mirroring moved.
void sync_maps() {
    const int atlas0 = (ppu::PPUCTRL & ppu::ctrl::BG_ADDR) ? 256 : 0;
    const emu::NtGeometry geo = emu::ComputeNtGeometry();
    if (g_map_valid && atlas0 == g_map_atlas0 && geo.gridW == g_map_gw && geo.gridH == g_map_gh) return;
    g_map_atlas0 = atlas0; g_map_gw = geo.gridW; g_map_gh = geo.gridH;
    for (int l = 0; l < LAYERS; l++) { build_map(l); g_map_dirty[l] = true; }
    g_map_valid = true;
}

// Sets the entry for page cell (r, c) everywhere build_map shows it: keep is
// the bits the write leaves alone (palette for a tile, tile for an attribute).
void put_cell(u16* shadow, const emu::NtGeometry& geo, const int page,
              const int r, const int c, const u16 bits, const u16 keep) {
    for (int by = 0; by < geo.gridH; by++) {
        for (int bx = 0; bx < 2; bx++) {
            if (bx + by * geo.gridW != page) continue;
            u16* sb = shadow + (bx + by * 2) * 1024 + c;
            sb[r * 32] = static_cast<u16>((sb[r * 32] & keep) | bits);
            if (r + geo.tileH < 32)   // the screenblock's spare rows repeat the top ones
                sb[(r + geo.tileH) * 32] = static_cast<u16>((sb[(r + geo.tileH) * 32] & keep) | bits);
        }
    }
}

IWRAM_CODE void build_sprites() {
    const oam::sprite_t* oam = emu::OamShadow();
    const bool tall   = ppu::PPUCTRL & ppu::ctrl::SPRITE_SIZE;
    const int  atlas0 = (ppu::PPUCTRL & ppu::ctrl::SPRITE_ADDR) ? 256 : 0;


    for (int s = 0; s < OAM_SPRITES; s++) {
        const oam::sprite_t& o = oam[s];
        const int sx = static_cast<int>(o.x);
        const int sy = static_cast<int>(o.y) + 1;

        if (sx >= 240 || sy >= SCREEN_H) {
            g_oam_shadow[s].a0 = ATTR0_DISABLE;
            continue;
        }

        const int  pal    = o.attributes & 0x03;
        const bool behind = (o.attributes & 0x20) != 0;
        const bool hflip  = (o.attributes & 0x40) != 0;
        const bool vflip  = (o.attributes & 0x80) != 0;
        const int  ti     = tall ? ((o.tile & 1) * 256 + (o.tile & 0xFE)) : (atlas0 + o.tile);
        const int  prio   = behind ? PRIO_SPR_BEHIND : PRIO_SPR_FRONT;

        g_oam_shadow[s].a0 = static_cast<u16>((sy & 0xFF) | (tall ? ATTR0_TALL : 0));
        g_oam_shadow[s].a1 = static_cast<u16>((sx & 0x1FF)
                                            | (hflip ? ATTR1_HFLIP : 0)
                                            | (vflip ? ATTR1_VFLIP : 0));
        g_oam_shadow[s].a2 = static_cast<u16>(ti | (prio << 10) | (pal << 12));
    }
}

// Called with the banks as they stand for this band, so the split IRQ's
// switch lands on the lines below it.
// A nametable is 30 rows but its screenblock 32, so world Y is walked per line
// and mapped onto the plane, skipping each screenblock's last two rows.
IWRAM_CODE void band_emit(int y0, int y1, vec2<u16> scroll) {
    const u16 cnt = bgcnt_for(acquire_slot());
    const u16 win = win_for(emu::LayerMask());
    const int a = y0 < 0 ? 0 : y0;
    const int b = y1 > SCREEN_H ? SCREEN_H : y1;
    if (a >= b) return;

    const emu::NtGeometry geo = emu::ComputeNtGeometry();
    const int ntH   = geo.tileH * 8;
    const int planeMask = (ppu::nametableCount > 2 ? 512 : 256) - 1;

    const int w = (static_cast<int>(scroll.y) + (a - y0)) % geo.worldH;
    int nt = w / ntH, r = w % ntH;

    for (int sy = a; sy < b; sy++) {
        sh_h[sy] = scroll.x;
        sh_v[sy] = static_cast<u16>((nt * 256 + r - sy) & planeMask);
        sh_cnt[sy] = cnt;
        sh_win[sy] = win;
        if (++r == ntH) { r = 0; if (++nt == geo.gridH) nt = 0; }
    }
}

void band_noop(int, int, vec2<u16>) {}

// Programs the band scroll tables into the scroll registers line by line, which
// is what reproduces the NES's mid-frame raster scroll.
IWRAM_CODE void hblank_scroll() {
    unsigned next = REG_VCOUNT + 1u;
    if (next >= LINES_TOTAL) next = 0u;     // wrap: last vblank line seeds line 0
    if (next < static_cast<unsigned>(SCREEN_H)) {
        const u16 h = g_h[next], v = g_v[next], cnt = g_cnt[next];
        REG_BG0HOFS = h;
        REG_BG0VOFS = v;
        REG_BG0CNT  = cnt;
        if constexpr (LAYERS > 1) {
            REG_BG1HOFS = h;
            REG_BG1VOFS = v;
            REG_BG1CNT  = bg1cnt(cnt);
        }
        REG_WININ = g_win[next];   // a layer's show/hide, from this line
    }
}

} // namespace

// Write-through: the byte lands in layer RAM, then in every map entry it shows.
void ppu::WriteNametable(const u16 logical, const u8 value, const u8 layer) {
    const u8 l = video::FoldLayer(layer);
    emu::LayerRAM(l)[logical] = value;
    if (!g_map_valid) return;   // the next frame's rebuild reads it

    const emu::NtGeometry geo = emu::ComputeNtGeometry();
    const int page  = logical / geo.pageBytes;
    const int local = logical % geo.pageBytes;
    u16* const shadow = map_shadow(l);
    if (local < geo.ntBytes) {
        put_cell(shadow, geo, page, local / geo.tileW, local % geo.tileW,
                 static_cast<u16>(g_map_atlas0 + value), 0xF000);
    } else {   // an attribute byte: the palette of its 4x4 tiles
        const int a = local - geo.ntBytes;
        const int r0 = (a / geo.atW) * 4, c0 = (a % geo.atW) * 4;
        for (int r = r0; r < r0 + 4 && r < geo.tileH; r++)
            for (int c = c0; c < c0 + 4 && c < geo.tileW; c++) {
                const int pal = (value >> (((c >> 1) & 1) * 2 + ((r >> 1) & 1) * 4)) & 3;
                put_cell(shadow, geo, page, r, c, static_cast<u16>(pal << 12), 0x0FFF);
            }
    }
    g_map_dirty[l] = true;
}

namespace video {

// When the ARM7 misses a VBlank the line-0 wrap-seed keeps the top of the screen
// stable rather than stranding it on the previous scanline's gameplay scroll.
IWRAM_CODE NI void WaitForPresent() {
    const bool bg  = ppu::PPUMASK & ppu::mask::BG;
    const bool spr = ppu::PPUMASK & ppu::mask::SPRITE;

    ++g_frame;
    // Sprites take the banks as the frame starts, before any split moves them.
    const int top = acquire_slot();
    const u16 top_cnt = bgcnt_for(top);

    const u16 top_win = win_for(emu::LayerMask());
    for (int i = 0; i < SCREEN_H; i++) { sh_h[i] = 0; sh_v[i] = 0; sh_cnt[i] = top_cnt; sh_win[i] = top_win; }

    sync_maps();

    emu::GenerateBands(bg ? band_emit : band_noop);

    if (spr) build_sprites();
    else for (int s = 0; s < OAM_SPRITES; s++) g_oam_shadow[s].a0 = ATTR0_DISABLE;

    VBlankIntrWait();   // 60fps. No vblank handler of ours: maxmod owns IRQ_VBLANK

    for (int s = 0; s < CHR_SLOTS; s++) {
        upload_windows(s, bg_tiles(s), g_slot_upload[s]);
        g_slot_upload[s] = 0;
    }
    upload_windows(top, obj_tiles(), g_obj_valid ? key_diff(g_obj_key, g_slot_key[top]) : 0xFF);
    g_obj_key   = g_slot_key[top];
    g_obj_valid = true;

    build_palettes();

    constexpr u32 kAllBg = LAYERS > 1 ? (DCNT_BG0 | DCNT_BG1) : DCNT_BG0;
    if (bg) {
        for (int l = 0; l < LAYERS; l++) {
            if (!g_map_dirty[l]) continue;
            dmaCopy(map_shadow(l), bg_map(l), sizeof g_map_shadow);
            g_map_dirty[l] = false;
        }
        REG_DISPCNT |= kAllBg;
    } else {
        REG_DISPCNT &= ~kAllBg;
    }

    memcpy(const_cast<u16*>(g_h), sh_h, sizeof sh_h);
    memcpy(const_cast<u16*>(g_v), sh_v, sizeof sh_v);
    memcpy(const_cast<u16*>(g_cnt), sh_cnt, sizeof sh_cnt);
    memcpy(const_cast<u16*>(g_win), sh_win, sizeof sh_win);
    REG_BG0HOFS = g_h[0];
    REG_BG0VOFS = g_v[0];
    REG_BG0CNT  = g_cnt[0];
    if constexpr (LAYERS > 1) {
        REG_BG1HOFS = g_h[0];
        REG_BG1VOFS = g_v[0];
        REG_BG1CNT  = bg1cnt(g_cnt[0]);
    }
    REG_WININ = g_win[0];

    dmaCopy(g_oam_shadow, oam_mem(), sizeof g_oam_shadow);

    emu::EndOfFrame();
}

} // namespace video

void irq::init() {
    irqInit();
    irqSet(IRQ_HBLANK, hblank_scroll);
    irqEnable(IRQ_VBLANK);   // required for VBlankIntrWait frame pacing

    REG_DISPSTAT |= DSTAT_HBL_IRQ;
    irqEnable(IRQ_HBLANK);

    g_bgcnt = static_cast<u16>(PRIO_BG | BGCNT_MAPBASE(8)
        | (ppu::nametableCount > 2 ? BGCNT_512x512 : BGCNT_512x256));

    init_expand();
    const int s = acquire_slot();
    dmaCopy(g_chr4[s], bg_tiles(s), sizeof g_chr4[s]);
    dmaCopy(g_chr4[s], obj_tiles(), sizeof g_chr4[s]);
    g_slot_upload[s] = 0;
    g_obj_key   = g_slot_key[s];
    g_obj_valid = true;
    REG_BG0CNT  = bgcnt_for(s);
    REG_BG1CNT  = bg1cnt(bgcnt_for(s));
    REG_WIN0H   = 240;                 // window 0 is the whole screen: WININ picks the layers
    REG_WIN0V   = SCREEN_H;
    REG_WININ   = win_for(1);

    for (int s = 0; s < 128; s++) g_oam_shadow[s].a0 = ATTR0_DISABLE;
    dmaCopy(g_oam_shadow, oam_mem(), sizeof g_oam_shadow);

    emu::InitMemory(video::vram_bytes());

    REG_DISPCNT = DCNT_MODE0 | DCNT_BG0 | (LAYERS > 1 ? DCNT_BG1 : 0) | DCNT_WIN0 | DCNT_OBJ | DCNT_OBJ_1D;
}

void irq::post() {
    REG_DISPSTAT &= ~DSTAT_HBL_IRQ;
    irqDisable(IRQ_HBLANK);
}
