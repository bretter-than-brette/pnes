#include "levels.hpp"
#include "collision_map.hpp"   // ColMapColumn: read the composited column the window already built
#include "../../graphics/metatiles.hpp"
#include "../../banks.hpp"     // ACTORS, level_graphics_tag
#include <pnes/mappers/mmc3.hpp>  // mmc3::CallInBlock
#include <pnes/video.hpp>
#include "types.hpp"

#include <intsh>
#include <pnes/technology.hpp>

#include "../level.hpp"         // cameraX, cameraY
#include "../../main.hpp"        // frameCounter: streaming stops when vblank comes
#include <pnes/logger.hpp>      // profile(): zero-cost labels for pnes.lua
#include "../../types.hpp"
using namespace br0::intsh;

namespace demo::level {
    u16 nColumns;
    u16 maxCameraX;   // derived from nColumns; see levels.hpp
    vec2<u16> levelSpawn[2];
    u8 levelSpawnFlags[2];

    const u8* TileData;   // static plane: flat column-major ROM array, see types.hpp

// Level data and the bank each one lives in. Window 2 is pinned to the current
// level bank for the whole session, so a level read costs what a RAM read costs.
    LEVEL_DATA const u8 TileData_1_1[] = {
        #include "../../../tiled/include/1-1_st"
    };

    LEVEL_DYNAMIC const u8 DynData_1_1[] = {
        #include "../../../tiled/include/1-1_dt"
    };

    LEVEL_DATA const u8 DynLengths_1_1[] = {
        #include "../../../tiled/include/1-1_dl"
    };

    LEVEL_DATA const u16 Spawns_1_1[] = {
        #include "1-1_spawn"   // build dir when two-player, else tiled/include
    };

    static_assert(sizeof(TileData_1_1) % kHeight_1_1 == 0, "1-1's static plane is not whole columns");
    static_assert(sizeof(DynLengths_1_1) <= DynRunCapacity,
                  "1-1's dynamic plane has more runs than DynRunCapacity: thin its coins");

    constexpr Level Levels[] = {
        {TileData_1_1, sizeof(TileData_1_1) / kHeight_1_1, kHeight_1_1,
         DynData_1_1, DynLengths_1_1, sizeof(DynLengths_1_1),
         Spawns_1_1, sizeof(Spawns_1_1) / (3 * sizeof(u16))}
    };

    u8 levelHeight = kMaxLevelHeight;   // LoadLevel's; these only cover reads before it
    u8 ringSlots   = kRingSlotsMax < kMaxLevelHeight ? kRingSlotsMax : kMaxLevelHeight;

    NI LEVEL_CODE bool LoadLevel(const u16 n) {
        TileData = Levels[n].TileData;
        nColumns = Levels[n].nColumns;
        levelHeight = Levels[n].height;
        ringSlots   = kRingSlotsMax < levelHeight ? kRingSlotsMax : levelHeight;
        maxCameraX = nColumns > viewport_mx()
                   ? static_cast<u16>((nColumns - viewport_mx()) << 4) : 0;

        mmc3::SwitchBank(mmc3::window2Control, LevelDynamicBank(n));
        LoadDynamicLayer(Levels[n].DynLengths, Levels[n].DynData, Levels[n].DynRuns);

        mmc3::SwitchBank(mmc3::window2Control, LevelGraphicsBank(n));
        LoadMetatilePlanes();

        mmc3::SwitchBank(mmc3::window2Control, LevelDataBank(n));
        const u16* sp = Levels[n].Spawns;   // LEVEL_DATA: readable now window 2 holds it
        for (u8 i = 0; i < 2; ++i) {
            const u8 k = i < Levels[n].nSpawns ? i : 0;   // one-player export: player 2 shares 1's
            levelSpawn[i]      = { sp[k * 3], sp[k * 3 + 1] };
            levelSpawnFlags[i] = static_cast<u8>(sp[k * 3 + 2]);
        }
        return true;
    }

    // --- Nametable geometry -------------------------------------------------
    // Page and ring sizes live in levels.hpp. PageEnd serves the title preview's
    // immediate fill, which still lays the level out under a page-0 HUD.
    AI static u16 PageEnd(const u16 y) {
#ifdef TARGET_NES
        return y < 30 ? 30 : 60;
#else
        const u16 th = PageRows();
        return static_cast<u16>((y / th + 1) * th);
#endif
    }
    // A metatile's tile at (right column?, bottom row?).
    AI static u8 MetatileTile(const u8 m, const bool right, const bool bottom) {
        return right ? (bottom ? Metatiles_BR[m] : Metatiles_BL[m])
                     : (bottom ? Metatiles_UR[m] : Metatiles_UL[m]);
    }

    // Palette of the 16px quadrant whose top tile row is y. col points at the
    // metatile drawn at kLevelNtRow; rows outside the nRows drawn are HUD band.
    AI static u8 QuadPal(const u8* col, const u8 nRows, const u16 y) {
        if (y < kLevelNtRow || ((y - kLevelNtRow) >> 1) >= nRows) return 3;
        if (!col) return 0;
        return Metatiles_ATTR[col[(y - kLevelNtRow) >> 1]] & MetatilePaletteMask;
    }

    // The attribute byte for the block topped at tile row y, over two metatile columns.
    NI FIXED static u8 AttrByte(const u8* l, const u8* r, const u8 nRows, const u16 y) {
        u8 v = static_cast<u8>(QuadPal(l, nRows, y) | QuadPal(r, nRows, y) << 2);
        const u16 yb = static_cast<u16>(y + 2);
        if (yb < PageEnd(y))
            v = static_cast<u8>(v | QuadPal(l, nRows, yb) << 4 | QuadPal(r, nRows, yb) << 6);
        else
            v |= 0xF0;   // rows past the page bottom: palette 3, as the HUD
        return v;
    }

    // Top tile row of the attribute block after the one topped at y (blocks never span pages).
    AI static u16 NextAttrRow(const u16 y) {
        const u16 next = static_cast<u16>(y + 4);
        const u16 end  = PageEnd(y);
        return next > end ? end : next;
    }

    // First attribute block that reaches the level; those above are all HUD.
    constexpr u16 kFirstAttrRow = kLevelNtRow & ~3u;

    // --- Immediate fill (rendering off) --------------------------------------
    COLD static void WriteTileRunNow(const u16 x, u16 y, const u8* src, u8 len) {
        while (len) {
            const u16 room = static_cast<u16>(PageEnd(y) - y);
            const u8  n    = len < room ? len : static_cast<u8>(room);
#ifdef TARGET_NES
            ppu::WriteFromBufferToNameTable(NtAddr(x, y), src, n, 1);
#else
            ppu::WriteFromBufferToNameTable({x, y}, src, n, 1);
#endif
            y = static_cast<u16>(y + n); src += n; len = static_cast<u8>(len - n);
        }
    }

    NI COLD void PopulateNameTableColumns(const u16 firstCol, const u16 nTileCols, const u8 firstRow, const u8 nRows) {
        u8 colA[kRingSlotsMax], colB[kRingSlotsMax];   // the shown rows only: [firstRow, firstRow + nRows)
        u8* prev = colA;   // even column of the current pair
        u8* col  = colB;
        u8 tiles[kRingSlotsMax * 2];
        DynamicCursor dyn{ DynLengths, DynData, 0 };
        const u8* stat = TileData + firstCol * levelHeight;
        for (u16 c = 0; c < firstCol; ++c) dyn.Seek(levelHeight);   // Move's i8 stops at 127 rows
        const u16 nMt  = static_cast<u16>((nTileCols + 1) >> 1);

        for (u16 c = 0; c < nMt; ++c) {
            { u8* t = prev; prev = col; col = t; }   // col: this column; prev: the one before
            for (u8 r = 0; r < levelHeight; ++r) {
                const u8 d = dyn.Fetch();
                if (const u8 i = static_cast<u8>(r - firstRow); i < nRows) col[i] = d ? d : stat[r];
                dyn.Move(1);
            }
            stat += levelHeight;

            for (u8 h = 0; h < 2; ++h) {
                const u16 x = static_cast<u16>(c * 2 + h);
                if (x >= nTileCols) break;
                for (u8 t = 0; t < nRows * 2; ++t)
                    tiles[t] = MetatileTile(col[t >> 1], h, t & 1);
                WriteTileRunNow(x, kLevelNtRow, tiles, static_cast<u8>(nRows * 2));
            }

            if ((c & 1) || c + 1 == nMt) {   // pair complete (or the lone last column)
                const u8* l = (c & 1) ? prev : col;
                const u8* r = (c & 1) ? col : nullptr;
                const u16 x = static_cast<u16>((c & ~1u) * 2);
                for (u16 y = kFirstAttrRow; y < kLevelNtRow + nRows * 2; y = NextAttrRow(y)) {
#ifdef TARGET_NES
                    ppu::WriteSingleToAttributeTable(AtAddr(x, y), AttrByte(l, r, nRows, y));
#else
                    ppu::WriteSingleToAttributeTable({x, y}, AttrByte(l, r, nRows, y));
#endif
                }
            }
        }
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;   // back to +1: callers' palette writes need it
    }

    // --- Streaming -----------------------------------------------------------
#ifdef TARGET_NES
    u8 VRAMOpHi[kVRAMBufs][kVRAMOps], VRAMOpLo[kVRAMBufs][kVRAMOps];
#else
    u16 VRAMOpX[kVRAMBufs][kVRAMOps], VRAMOpY[kVRAMBufs][kVRAMOps];
#endif
    u8 VRAMOpLen[kVRAMBufs][kVRAMOps], VRAMOpVal[kVRAMBufs][kVRAMOps];
    u8 VRAMData[kVRAMBufs][kVRAMData];
    atomic u8 vramFlushBuf;
    u8 vramDrainOp, vramDrainData;
    u8 vramBatchesQueued;
    atomic u8 vramBatchesDone;
    static u8 bb;   // the batch being built

    static u8 budget;
    static u8 nOps, nData;

    // Queues a run of len tiles at tile (x, y); its tiles go to VRAMData after.
    AI static void PutRunI(const u16 x, const u16 y, const u8 len) {
#ifdef TARGET_NES
        const u16 a = NtAddr(x, y);
        VRAMOpHi[bb][nOps] = static_cast<u8>(a >> 8);
        VRAMOpLo[bb][nOps] = static_cast<u8>(a);
#else
        VRAMOpX[bb][nOps] = x;
        VRAMOpY[bb][nOps] = y;
#endif
        VRAMOpLen[bb][nOps] = len;
#ifndef TARGET_NES
        VRAMOpVal[bb][nOps] = 0;   // tiles
#endif
        ++nOps;
    }
    NI STREAM static void PutRun(const u16 x, const u16 y, const u8 len) { PutRunI(x, y, len); }
    NI COLS static void PutRunC(const u16 x, const u16 y, const u8 len) { PutRunI(x, y, len); }
    // Queues the attribute byte over tile (x, y).
    NI COLS static void PutAttr(const u16 x, const u16 y, const u8 val);
    atomic u8 vramOpCount[kVRAMBufs];

    // A batch aims to fit one vblank beside what that vblank already owes; the
    // drain enforces it, so a batch that misses just finishes a vblank later.
    u8 vblankReserve;

    // CPU a pass's batch build may spend, in units of ~216 cycles. Streaming
    // runs last and stops at vblank, but not before its minimum: a busy frame
    // (two players) then runs late rather than the level falling behind the camera.
    constexpr u8 kStreamCycles = 250;
    // The minimum, by players and region: PAL moves further a frame, and one
    // player's leftover time covers more of it.
    constexpr u8 kStreamMin1P    = 40;
    constexpr u8 kStreamMin2P    = 56;
    constexpr u8 kStreamMin1PPAL = 48;
    constexpr u8 kStreamMin2PPAL = 68;
    static u8 stopAt;   // cpuLeft at or under this: the pass has had its minimum
    static u8 prepareUnits;   // this frame's StreamPrepare, charged first: ~10 plus a unit per pending row scanned
    constexpr u8 kCyclesAttr    = 1;    // a column attribute byte, from palMap
    constexpr u8 kCyclesRowAttr = 2;    // a row attribute byte, from palMap: ~300
    constexpr u8 kCyclesRun     = 3;    // a row tile run's setup; its tiles cost a unit per two (~120 each)
    constexpr u8 kCyclesColRun  = 14;   // a column tile run: 2880 slowest
    constexpr u8 kCyclesStep    = 3;    // any trip round the build loop: ~570 of glue
    constexpr u8 kCyclesClaim   = 10;   // claiming a column: PickColumn, BeginColumn's entry walk
    static u8 cpuLeft;                  // a row tile costs 1

    // Pending entries missing the view, nearest row first: built once a frame
    // in the ring bank. Urgency can't change within a pass, so the build
    // works down it instead of rescanning.
    static u8 urgentList[kRingSlotsMax + 2];
    static u8 urgentCount, urgentNext;

    // The palette each ring slot shows at each ring metatile column, recorded
    // as tiles are queued: a row's attribute bytes come from here, not from
    // the level's columns.
#ifdef TARGET_NES
    constexpr u8 kPalCols = 32;
    AI static u8 PalPos(const u16 m) { return static_cast<u8>(m & 31); }
#else
    constexpr u8 kPalCols = 128;
    AI static u8 PalPos(const u16 m) { return static_cast<u8>(m % (RingTiles() >> 1)); }
#endif
    static u8 palMap[kRingSlotsMax][kPalCols];
    static u8 palDirty[kPalCols];   // == palGen: this chunk changed that column's palette
    static u8 palGen;


    constexpr u8  kNoRow = 0xFF;
    constexpr u16 kNoCol = 0xFFFF;

    // Palette of level row of col; kNoRow (off the ring) gets palette 3, as the HUD.
    AI static u8 PalI(const u8* col, const u8 row) {
        if (row == kNoRow) return 3;
        return col ? static_cast<u8>(Metatiles_ATTR[col[row]] & MetatilePaletteMask) : 0;
    }
    // An attribute byte: quadrant rows rt (top) and rb (bottom), halves from l and r.
    AI static u8 AttrValueI(const u8* l, const u8* r, const u8 rt, const u8 rb) {
        return static_cast<u8>(PalI(l, rt) | PalI(r, rt) << 2 | PalI(l, rb) << 4 | PalI(r, rb) << 6);
    }

    // --- Vertical ring ---------------------------------------------------------
    u8 ringTop, ringTopSlot;

    AI static u8 RowOfSlotI(const u8 s) {
        const u8 d = s >= ringTopSlot ? static_cast<u8>(s - ringTopSlot)
                                      : static_cast<u8>(s + RingSlots() - ringTopSlot);
        return static_cast<u8>(ringTop + d);
    }
    // Level rows of attribute block b's quadrants; copy: those its bottom-page copy shows.
    AI static void BlockRowsI(const u8 b, const bool copy, u8& rt, u8& rb) {
        const u8 s0 = static_cast<u8>(b * 2), s1 = static_cast<u8>(s0 + 1);
        rt = !copy || HasCopy(s0) ? RowOfSlotI(s0) : kNoRow;
        rb = s1 < RingSlots() && (!copy || HasCopy(s1)) ? RowOfSlotI(s1) : kNoRow;
    }
    // One out-of-line copy each for the stream bank.
    NI STREAM static u8 RowOfSlot(const u8 s) { return RowOfSlotI(s); }
    // The attribute byte of block b over ring metatile columns p0 and p1, from
    // palMap; copy: its bottom-page copy (quadrants it doesn't hold show palette 3).
    AI static u8 MapAttr(const u8 b, const bool copy, const u8 p0, const u8 p1) {
        const u8 s0 = static_cast<u8>(b * 2), s1 = static_cast<u8>(s0 + 1);
        const u8 t = !copy || HasCopy(s0) ? static_cast<u8>(palMap[s0][p0] | palMap[s0][p1] << 2) : 0x0F;
        const u8 v = s1 < RingSlots() && (!copy || HasCopy(s1))
                   ? static_cast<u8>(palMap[s1][p0] << 4 | palMap[s1][p1] << 6) : 0xF0;
        return static_cast<u8>(t | v);
    }
    NI COLS static void PutAttr(const u16 x, const u16 y, const u8 val) {
#ifdef TARGET_NES
        const u16 a = AtAddr(x, y);
        VRAMOpHi[bb][nOps] = static_cast<u8>(a >> 8);
        VRAMOpLo[bb][nOps] = static_cast<u8>(a);
#else
        VRAMOpX[bb][nOps] = static_cast<u16>(x & ~3u);
        VRAMOpY[bb][nOps] = y;
#endif
        VRAMOpLen[bb][nOps] = 0;
        VRAMOpVal[bb][nOps] = val;
        ++nOps;
        budget = static_cast<u8>(budget - kAttrCost);
    }
    // Queues n attribute bytes across from the one over tile (x, y); they go to VRAMData after.
    NI STREAM static void PutAttrRun(const u16 x, const u16 y, const u8 n) {
#ifdef TARGET_NES
        const u16 a = AtAddr(x, y);
        VRAMOpHi[bb][nOps] = static_cast<u8>(a >> 8);
        VRAMOpLo[bb][nOps] = static_cast<u8>(a);
#else
        VRAMOpX[bb][nOps] = static_cast<u16>(x & ~3u);
        VRAMOpY[bb][nOps] = y;
        VRAMOpVal[bb][nOps] = 1;   // attribute bytes, 4 tile columns apart
#endif
        VRAMOpLen[bb][nOps] = static_cast<u8>(n | kVRAMHoriz);
        ++nOps;
    }
    AI static u16 CopyRows(const bool copy) { return copy ? PageRows() : 0; }
    AI static u8  AttrBlocks() { return static_cast<u8>((RingSlots() + 1) >> 1); }

    static u16 drawnL, drawnR;   // tile columns claimed in the nametable

    // The column being streamed: ring tile rows [jobRow, 2 * RingSlots()), its
    // slot copies (jobCopy), then for the column completing its pair, the
    // pair's attribute blocks from jobAttr: the ring's, then the copies'.
    static bool jobActive;
    static u16  jobCol;
    static u8   jobRow, jobCopy, jobAttr;
    static const u8* jobSrc;          // this frame's column data (nullptr: air)

    // Pending rewrites. Entry e: slot e, or past the ring the copy of slot 0
    // (then of the last slot). Each keeps the one run of tile columns
    // [doneL, doneR) already rewritten; empty when the two are equal.
    constexpr u8 kEntryCap = kRingSlotsMax + 2;
    static bool pend[kEntryCap];
    static bool enterTop[kEntryCap];    // entered above the view: its bottom tile row shows first
    static u16  doneL[kEntryCap], doneR[kEntryCap];
    static u8   oldRow[kEntryCap];      // row VRAM held there before, kNoRow if mixed
    static u8   nPending;
    static u8   slotVram[kRingSlotsMax];  // row whole in VRAM per slot, kNoRow once touched

    // The chunk being written: an entry's columns [chunkL, chunkR), parts in
    // order: the entering tile row, attributes (from its palettes), the other tile row.
    static bool chunkActive, chunkUrgent;

    // Whether slot 0's copy (then the last slot's) is in use: within a row of
    // its edge of the view. Columns skip a copy that is not.
    static bool copyLive[2];
    static u8   chunkEntry, chunkPart;
    static u16  chunkL, chunkR, chunkX;
    static u8   rowSlot, rowOld;        // the chunk's entry, resolved for the emitters
    static bool rowCopy;

    constexpr u16 kViewMargin = 2;      // tile columns either side of the view counted as visible
    constexpr u16 kTailChunk  = 8;      // off-screen columns per chunk: fits one frame's budget

    static u16  lastCamX;
    static bool scrollRight = true;
    static bool scrolling;   // the camera moved sideways this frame
    static u16  viewL, viewR;   // the view's tile columns and margins, this frame (ring bank)
    bool ringSpareBelow = true;
    u8   lookTiles = kLookTiles;

    AI static u16 JobAttrEnd() { return static_cast<u16>(AttrBlocks() + (HasCopy(0) ? 2 : 0)); }

    NI LEVEL_CODE void StreamSeed(const u16 drawnTileCols) {   // setup only: lives with the level code
        drawnL = 0;
        drawnR = drawnTileCols;
        jobActive = chunkActive = false;
        copyLive[0] = copyLive[1] = true;   // setup draws them; the first frame sorts it out
        urgentCount = urgentNext = 0;
        for (bool& b : pend) b = false;
        nPending = 0;
        lastCamX = cameraX;

        // The view's rows, spare slots split either side of it.
        const u8 S = RingSlots();
        const i16 v0 = static_cast<i16>(cameraY >> 4);
        const i16 v1 = static_cast<i16>((cameraY + PlayfieldPx() - 1) >> 4);
        i16 t = static_cast<i16>(v0 - ((S - (v1 - v0 + 1)) >> 1));
        if (t > levelHeight - S) t = levelHeight - S;
        if (t < 0) t = 0;
        u8 k = static_cast<u8>(t);
        while (k >= S) k = static_cast<u8>(k - S);
        ringTop     = static_cast<u8>(t);
        ringTopSlot = k;
        for (u8 s = 0, r = ringTop; s < S; ++s) {   // slot ringTopSlot holds ringTop
            const u8 at = static_cast<u8>(s + ringTopSlot >= S ? s + ringTopSlot - S : s + ringTopSlot);
            slotVram[at] = r++;
        }
        vramOpCount[0] = vramOpCount[1] = 0;
        bb = vramFlushBuf = 0;
        vramDrainOp = vramDrainData = 0;
        vramBatchesDone = vramBatchesQueued;   // dropped batches count as done
    }

    NI COLS static const u8* ColPtr(const u16 m) {
        return m == kNoCol ? nullptr : ColMapColumn(m);
    }
    // Resolves the job's column pointers; the collision window can slide between frames.
    NI COLS static void Bind() {
        jobSrc = ColPtr(jobCol >> 1);
    }

    AI static u16 WinL() { return static_cast<u16>(ColMapBaseCol * 2); }
    AI static u16 WinR() {
        const u16 r = static_cast<u16>((ColMapBaseCol + ColMapWidth()) * 2);
        return r > nColumns * 2 ? static_cast<u16>(nColumns * 2) : r;
    }

    // Unclaims columns the collision window has left: a row task cannot reach them.
    NI RING static void ClipDrawn() {
        const u16 l = WinL(), r = WinR();
        if (drawnL < l) drawnL = l;
        if (drawnR > r) drawnR = r;
        if (drawnR < drawnL) drawnR = drawnL;
        if (jobActive && (jobCol < drawnL || jobCol >= drawnR)) jobActive = false;
    }

    // The next tile column the camera wants claimed, if any.
    NI COLS static bool PickColumn(u16& col, bool& right) {
        const u16 c  = static_cast<u16>((cameraX + 7) >> 3);   // first unclipped tile
        const u8 look = lookTiles;
        u16 dL = c > look ? static_cast<u16>(c - look) : 0;
        u16 dR = static_cast<u16>(c + video::viewport_tx() + look);
        const u16 wL = WinL();                                    // data the window holds
        const u16 wR = WinR();
        if (dL < wL) dL = wL;
        if (dR > wR) dR = wR;

        if (drawnR <= dL || drawnL >= dR) {   // no overlap: start over
            drawnL = drawnR = dL;
            jobActive = false;
        }

        const bool needR = drawnR < dR;
        const bool needL = drawnL > dL;
        if (!needR && !needL) return false;
        right = needR && (scrollRight || !needL);
        col   = right ? drawnR : static_cast<u16>(drawnL - 1);
        return true;
    }

    // Claims col as the job, evicting the slot's old column.
    NI COLS static void BeginColumn(const u16 col, const bool right) {
        const u16 ring = RingTiles();
        if (right) {
            if (col + 1 > ring && drawnL < col + 1 - ring) drawnL = static_cast<u16>(col + 1 - ring);
            drawnR = static_cast<u16>(col + 1);
        } else {
            if (drawnR > col + ring) drawnR = static_cast<u16>(col + ring);
            drawnL = col;
        }

        jobCol   = col;
        jobRow   = 0;
        jobCopy  = kWrapCopies ? 0 : 2;
        // The column completing its pair writes the pair's attributes: the odd
        // one moving right, the even one moving left. palMap has both halves then.
        jobAttr  = (col & 1) == right ? 0 : static_cast<u8>(JobAttrEnd());
        jobActive = true;
        Bind();

        // A claimed column is streamed whole on the current rows: it extends
        // any pending run it touches.
        if (nPending) {
            for (u8 e = 0; e < kEntryCap; ++e) {
                if (!pend[e] || doneL[e] == doneR[e]) continue;
                if (col == doneR[e])          doneR[e] = static_cast<u16>(col + 1);
                else if (col + 1 == doneL[e]) doneL[e] = col;
            }
        }
    }

    AI static u8 FitTilesI() {
        if (nOps >= kVRAMOps || budget <= kRunCost) return 0;
        const u8 fit  = static_cast<u8>(budget - kRunCost);
        const u8 room = static_cast<u8>(kVRAMData - nData);
        return fit < room ? fit : room;
    }
    NI STREAM static u8 FitTiles() { return FitTilesI(); }
    NI COLS static u8 FitTilesC() { return FitTilesI(); }

    // Tiles of level tile rows [row, row + n) into VRAMData[d...], a metatile (two rows) per step.
    AI static void FillRun(const u8* Top, const u8* Bot, const u8* src, u8 row, u8 d, u8 n) {
        u8 mt = static_cast<u8>(row >> 1);
        if (row & 1) { VRAMData[bb][d++] = Bot[src[mt++]]; --n; }
        for (; n >= 2; n = static_cast<u8>(n - 2), d = static_cast<u8>(d + 2)) {
            const u8 m = src[mt++];
            VRAMData[bb][d] = Top[m];
            VRAMData[bb][d + 1] = Bot[m];
        }
        if (n) VRAMData[bb][d] = Top[src[mt]];
    }

    // Queues n tiles down the job's column from nametable row y: level tile rows from lt.
    NI COLS static void EmitColRun(const u16 y, const u8 lt, const u8 n) {
        profile(SColRun);
        PutRunC(jobCol, y, n);
        const u8* src = jobSrc;
        const u8 d = nData;
        if (!src) {
            for (u8 i = 0; i < n; ++i) VRAMData[bb][d + i] = 0;
        } else {   // one copy, tables picked here: the stream bank is full
            const bool odd = jobCol & 1;
            FillRun(odd ? Metatiles_BL.data() : Metatiles_UL.data(),
                    odd ? Metatiles_BR.data() : Metatiles_UR.data(), src, lt, d, n);
        }
        if (y < PageRows()) {   // the ring's own rows: record their palettes
            u8* p = &palMap[y >> 1][PalPos(jobCol >> 1)];
            u8 k = static_cast<u8>(((y + n + 1) >> 1) - (y >> 1));   // slots touched
            u8 r = static_cast<u8>(lt >> 1);
            #pragma clang loop unroll(disable)
            for (; k; --k, ++r, p += kPalCols) *p = PalI(src, r);
        }
        nData = static_cast<u8>(d + n);
        budget = static_cast<u8>(budget - kRunCost - n);
    }

    // Queues attribute block i of the job's pair: ring blocks, then slot 0's and the last slot's copies.
    NI COLS static void EmitColAttr(const u8 i) {
        profile(SColAttr);
        const u8 nb = AttrBlocks();
        const bool copy = i >= nb;
        const u8 b = !copy ? i : (i == nb ? 0 : static_cast<u8>((RingSlots() - 1) >> 1));
        const u16 pm = static_cast<u16>((jobCol >> 1) & ~1u);   // the pair's metatile columns, as the ring shows them
        PutAttr(jobCol, static_cast<u16>(b * 4 + CopyRows(copy)), MapAttr(b, copy, PalPos(pm), PalPos(static_cast<u16>(pm + 1))));
    }

    // One op of the column job; false when the batch is full.
    NI COLS static bool ColumnStep() {
        const u8 rows = static_cast<u8>(RingSlots() * 2);
        if (jobRow < rows) {
            const u8 fit = FitTilesC();
            if (!fit || cpuLeft < kCyclesColRun) return false;
            cpuLeft = static_cast<u8>(cpuLeft - kCyclesColRun);
            const u8 s   = static_cast<u8>(jobRow >> 1);
            const u8 end = s < ringTopSlot ? static_cast<u8>(ringTopSlot * 2) : rows;   // rows run on to here
            u8 n = static_cast<u8>(end - jobRow);
            if (n > fit) n = fit;
            EmitColRun(jobRow, static_cast<u8>(RowOfSlotI(s) * 2 + (jobRow & 1)), n);
            jobRow = static_cast<u8>(jobRow + n);
        } else if (jobCopy < 2) {
            const u8 s = jobCopy ? static_cast<u8>(RingSlots() - 1) : 0;
            if (HasCopy(s) && copyLive[jobCopy]) {
                if (FitTilesC() < 2 || cpuLeft < kCyclesColRun) return false;
                cpuLeft = static_cast<u8>(cpuLeft - kCyclesColRun);
                EmitColRun(static_cast<u16>(PageRows() + s * 2), static_cast<u8>(RowOfSlotI(s) * 2), 2);
            }
            ++jobCopy;
        } else if (jobAttr < JobAttrEnd()) {
            const u8 nb = AttrBlocks();
            if (jobAttr >= nb && !copyLive[jobAttr - nb]) { ++jobAttr; return true; }
            if (nOps >= kVRAMOps || budget < kAttrCost || cpuLeft < kCyclesAttr) return false;
            cpuLeft = static_cast<u8>(cpuLeft - kCyclesAttr);   // the same palette work as a row's
            EmitColAttr(jobAttr++);
        } else {
            jobActive = false;
        }
        return true;
    }

    AI static u8 EntrySlot(const u8 e) {
        return e < RingSlots() ? e : (e == RingSlots() ? 0 : static_cast<u8>(RingSlots() - 1));
    }

    // The claimed tile columns the view (and a margin) shows: [l, r).
    NI STREAM static void ViewCols(u16& l, u16& r) {
        l = viewL > drawnL ? viewL : drawnL;
        r = viewR < drawnR ? viewR : drawnR;
        if (r < l) r = l;
    }

    // Whether entry e's run still misses part of [l, r).
    AI static bool Misses(const u8 e, const u16 l, const u16 r) {
        return l < r && (doneL[e] == doneR[e] || doneL[e] > l || doneR[e] < r);
    }

    // Entry e now shows another row: restart its run.
    NI RING static void MarkEntry(const u8 e, const bool top) {
        if (!pend[e]) { pend[e] = true; ++nPending; }
        oldRow[e]   = e < RingSlots() ? slotVram[e] : kNoRow;   // kNoRow once a chunk touched it
        doneL[e]    = doneR[e] = 0;
        enterTop[e] = top;
        if (chunkActive && chunkEntry == e) chunkActive = false;
    }

    // Retires entry e once its run spans every claimed column.
    NI STREAM static void CheckDone(const u8 e) {
        if (drawnL < drawnR && (doneL[e] == doneR[e] || doneL[e] > drawnL || doneR[e] < drawnR)) return;
        pend[e] = false;
        --nPending;
        if (e < RingSlots()) slotVram[e] = RowOfSlot(e);
    }

    // Starts a chunk growing entry e's run toward [l, r), at most w columns; false if covered.
    NI STREAM static bool BeginChunk(const u8 e, const u16 l, const u16 r, const u16 w, const bool urgent) {
        if (doneL[e] == doneR[e] || doneR[e] <= drawnL || doneL[e] >= drawnR)
            doneL[e] = doneR[e] = l;   // empty or stranded: grow from l
        u16 cl, cr;
        // An urgent chunk takes at least kTailChunk columns: a sliver costs
        // three runs' overhead for a column or two.
        if (r > doneR[e]) {
            cl = doneR[e];
            cr = r - cl > w ? static_cast<u16>(cl + w) : r;
            if (urgent && cr - cl < kTailChunk)
                cr = drawnR - cl > kTailChunk ? static_cast<u16>(cl + kTailChunk) : drawnR;
        } else if (l < doneL[e]) {
            cr = doneL[e];
            cl = cr - l > w ? static_cast<u16>(cr - w) : l;
            if (urgent && cr - cl < kTailChunk)
                cl = cr - drawnL > kTailChunk ? static_cast<u16>(cr - kTailChunk) : drawnL;
        } else {
            return false;
        }
        chunkActive = true;
        chunkUrgent = urgent;
        chunkEntry  = e;
        chunkL = cl;
        chunkR = cr;
        chunkX = cl;
        chunkPart = 0;
        if (++palGen == 0) {   // wrapped: no stale marks may match
            for (u8& d : palDirty) d = 0;
            palGen = 1;
        }
        rowSlot = EntrySlot(e);
        rowCopy = e >= RingSlots();
        rowOld  = oldRow[e];
        if (e < RingSlots()) slotVram[e] = kNoRow;
        return true;
    }

    // Queues n tiles across the task's slot from world tile column x.
    NI STREAM static void EmitRowRun(const u16 x, const u8 n, const u8 bottom) {
        profile(SRowTiles);
        PutRun(x, static_cast<u16>(rowSlot * 2 + bottom + CopyRows(rowCopy)), static_cast<u8>(n | kVRAMHoriz));
        const u8 row = RowOfSlot(rowSlot);
        const u8* const lt = bottom ? Metatiles_UR.data() : Metatiles_UL.data();   // a metatile's left tile
        const u8* const rt = bottom ? Metatiles_BR.data() : Metatiles_BL.data();   // and its right
        u8 d = nData;
        const u8* const end = VRAMData[bb] + d + n;
        u16 m = static_cast<u16>(x >> 1);
        u8* out = VRAMData[bb] + d;
        bool right = x & 1;
        u8* const pals = palMap[rowSlot];
        #pragma clang loop unroll(disable)
        while (out != end) {
            const u8* col = ColMapColumn(m);   // straight to the window: m is never kNoCol here
            const u8 mt = col ? col[row] : 0;
            const u8 pos = PalPos(m++);
            const u8 pal = col ? static_cast<u8>(Metatiles_ATTR[mt] & MetatilePaletteMask) : 0;
            if (pals[pos] != pal) { pals[pos] = pal; palDirty[pos] = palGen; }
            if (!right) { *out++ = col ? lt[mt] : 0; if (out == end) break; }
            *out++ = col ? rt[mt] : 0;
            right = false;
        }
        d = static_cast<u8>(d + n);
        nData = d;
        budget = static_cast<u8>(budget - kRunCost - n);
    }

    // One step of the chunk; false when the batch is full.
    NI STREAM static bool ChunkStep() {
        if (chunkPart == 1) {   // attributes, from the palettes the entering row recorded
            const u16 g = static_cast<u16>(chunkX & ~3u);
            if (g >= chunkR) { chunkPart = 2; chunkX = chunkL; return true; }
            const u8 fit = FitTiles();
            if (!fit || cpuLeft < kCyclesRowAttr) return false;
            const u8 b  = static_cast<u8>(rowSlot >> 1);
            const u8 s0 = static_cast<u8>(b * 2), s1 = static_cast<u8>(s0 + 1);
            const bool hasT  = !rowCopy || HasCopy(s0);   // else that quadrant shows palette 3
            const bool hasB  = s1 < RingSlots() && (!rowCopy || HasCopy(s1));
            const bool force = rowCopy || rowOld == kNoRow;   // VRAM's old palettes unknown
            const u16 page = static_cast<u16>(RingTiles() >> 1);
            u16 end = static_cast<u16>((g / page + 1) * page);   // attribute rows end at the page
            if (end > chunkR) end = chunkR;
            // Unchanged bytes skipped up to the first change, then a run on to the page's end.
            profile(SRowAttrs);
            u8* const out = VRAMData[bb] + nData;
            u16 first = g, x = g;
            u8 n = 0;
            const u8* const top = hasT ? palMap[s0] : nullptr;
            const u8* const bot = hasB ? palMap[s1] : nullptr;
            #pragma clang loop unroll(disable)
            for (; x < end && n < fit && cpuLeft >= kCyclesRowAttr; x = static_cast<u16>(x + 4)) {
                cpuLeft = static_cast<u8>(cpuLeft - kCyclesRowAttr);
                const u8 p0 = PalPos(x >> 1), p1 = PalPos((x >> 1) + 1);
                if (!n && !force && palDirty[p0] != palGen && palDirty[p1] != palGen) {
                    first = static_cast<u16>(x + 4);
                    continue;
                }
                const u8 t = top ? static_cast<u8>(top[p0] | top[p1] << 2) : 0x0F;
                const u8 v = bot ? static_cast<u8>(bot[p0] << 4 | bot[p1] << 6) : 0xF0;
                out[n++] = static_cast<u8>(t | v);
            }
            if (n) {
                PutAttrRun(first, static_cast<u16>(b * 4 + CopyRows(rowCopy)), n);
                nData = static_cast<u8>(nData + n);
                budget = static_cast<u8>(budget - kRunCost - n);
            }
            chunkX = x;
            return true;
        }
        const u16 x   = chunkX < drawnL ? drawnL : chunkX;   // claims shrink as the camera moves
        const u16 end = chunkR < drawnR ? chunkR : drawnR;
        if (x >= end) {
            if (chunkPart == 0) { chunkPart = 1; chunkX = chunkL; return true; }   // attributes next
            const u8 e = chunkEntry;   // done: the run grows by the chunk
            if (chunkL < doneL[e]) doneL[e] = chunkL;
            if (chunkR > doneR[e]) doneR[e] = chunkR;
            chunkActive = false;
            CheckDone(e);
            return true;
        }
        const u8 fit = FitTiles();
        if (!fit) return false;
        const u16 page    = static_cast<u16>(RingTiles() >> 1);
        const u16 pageEnd = static_cast<u16>((x / page + 1) * page);   // runs never span a page
        u16 n = static_cast<u16>(end - x);
        if (n > pageEnd - x) n = static_cast<u16>(pageEnd - x);
        if (n > fit) n = fit;
        if (cpuLeft <= kCyclesRun) return false;
        const u16 cpuN = static_cast<u16>((cpuLeft - kCyclesRun) * 2);   // a unit per two tiles
        if (n > cpuN) n = cpuN;
        cpuLeft = static_cast<u8>(cpuLeft - kCyclesRun - ((n + 1) >> 1));
        const bool bottom = (chunkPart == 0) == enterTop[chunkEntry];   // the entering tile row first
        EmitRowRun(x, static_cast<u8>(n), bottom);
        chunkX = static_cast<u16>(x + n);
        return true;
    }

    // Slot s now holds another row; fromBottom: it entered below the view.
    NI RING static void MarkSlot(const u8 s, const bool fromBottom) {
        MarkEntry(s, !fromBottom);
        if (HasCopy(s) && copyLive[s ? 1 : 0])
            MarkEntry(s ? static_cast<u8>(RingSlots() + 1) : RingSlots(), !fromBottom);
    }

    // Moves the resident rows with the camera, the spare slot on ringSpareBelow's side.
    NI RING static void UpdateRing() {
        const u8 S = RingSlots();
        if (S >= levelHeight) return;   // the whole level is resident
        const u16 cy = cameraY;
        const i16 v0 = static_cast<i16>(cy >> 4);
        const i16 v1 = static_cast<i16>((cy + PlayfieldPx() - 1) >> 4);
        i16 t = ringTop;
        if (ringSpareBelow) { if (t < v1 + 2 - S) t = static_cast<i16>(v1 + 2 - S); }
        else                { if (t > v0 - 1)     t = static_cast<i16>(v0 - 1); }
        if (t > v0)         t = v0;
        if (t < v1 - S + 1) t = static_cast<i16>(v1 - S + 1);
        if (t > levelHeight - S) t = levelHeight - S;
        if (t < 0) t = 0;
        if (t == ringTop) return;
        while (ringTop < t) {
            const u8 s = ringTopSlot;
            ++ringTop;
            ringTopSlot = s + 1 == S ? 0 : static_cast<u8>(s + 1);
            MarkSlot(s, true);
        }
        while (ringTop > t) {
            --ringTop;
            ringTopSlot = ringTopSlot ? static_cast<u8>(ringTopSlot - 1) : static_cast<u8>(S - 1);
            MarkSlot(ringTopSlot, false);
        }
    }

    // Off-screen columns of a pending entry, when nothing else wants the batch.
    NI STREAM static bool StartTail() {
        profile(STailPick);
        for (u8 e = 0; nPending && e < kEntryCap; ++e) {
            if (!pend[e]) continue;
            if (BeginChunk(e, drawnL, drawnR, kTailChunk, false)) return true;
            CheckDone(e);
        }
        return false;
    }

    NI ACTORS AttrWrite AttrAt(const u16 col, const u8 slot, const bool copy) {
        const u8 b = static_cast<u8>(slot >> 1);
        u8 rt, rb;
        BlockRowsI(b, copy, rt, rb);
        const u16 pm = static_cast<u16>(col & ~1u);
        if (!copy) palMap[slot][PalPos(col)] = PalI(ColMapColumn(col), RowOfSlotI(slot));   // the reveal's
        const u8 v = AttrValueI(ColMapColumn(pm), ColMapColumn(static_cast<u16>(pm + 1)), rt, rb);
        const u16 y = static_cast<u16>(b * 4 + CopyRows(copy));
#ifdef TARGET_NES
        return { AtAddr(static_cast<u16>(pm * 2), y), v };
#else
        return { { static_cast<u16>(pm * 2), y }, v };
#endif
    }

    // A copy coming into use is rewritten whole; one leaving it is dropped.
    NI RING static void UpdateCopies() {
        const u8 S = RingSlots();
        if (!HasCopy(0)) return;
        const u8 v0 = static_cast<u8>(cameraY >> 4);
        const u8 v1 = static_cast<u8>((cameraY + PlayfieldPx() - 1) >> 4);
        for (u8 c = 0; c < 2; ++c) {
            const u8 row  = RowOfSlotI(c ? static_cast<u8>(S - 1) : 0);
            const u8 edge = c ? v0 : v1;
            const bool live = (row > edge ? row - edge : edge - row) <= 1;
            if (live == copyLive[c]) continue;
            copyLive[c] = live;
            const u8 e = static_cast<u8>(S + c);
            if (live) {
                MarkEntry(e, c != 0);   // the top copy shows its bottom tile row first
            } else if (pend[e]) {
                pend[e] = false;
                --nPending;
                if (chunkActive && chunkEntry == e) chunkActive = false;
            }
        }
    }

    // The columns counted as visible: the view and a margin, and while the
    // camera moves sideways, the claims ahead, so rows reach them as they change.
    NI RING static void UpdateView() {
        scrolling = cameraX != lastCamX;
        if (scrolling) { scrollRight = cameraX > lastCamX; lastCamX = cameraX; }
        const u16 c = static_cast<u16>(cameraX >> 3);
        viewL = c > kViewMargin ? static_cast<u16>(c - kViewMargin) : 0;
        viewR = static_cast<u16>(c + video::viewport_tx() + 1 + kViewMargin);
        if (scrolling) { if (scrollRight) viewR = 0xFFFF; else viewL = 0; }
    }

    // Fills urgentList: pending entries missing the view and margin, nearest
    // row first (ties: lower entry first).
    NI RING static void BuildUrgent() {
        profile(SUrgentScan);
        urgentCount = urgentNext = 0;
        prepareUnits = 10;
        if (!nPending) return;
        const u16 l = viewL > drawnL ? viewL : drawnL;
        const u16 r = viewR < drawnR ? viewR : drawnR;
        if (r <= l) return;
        const u8 v0 = static_cast<u8>(cameraY >> 4);
        const u8 v1 = static_cast<u8>((cameraY + PlayfieldPx() - 1) >> 4);
        u8 dists[kEntryCap];
        for (u8 e = 0; e < kEntryCap; ++e) {
            if (!pend[e]) continue;
            ++prepareUnits;
            if (!Misses(e, l, r)) continue;
            const u8 s   = EntrySlot(e);
            const u8 row = RowOfSlotI(s);
            u8 dist = row < v0 ? static_cast<u8>(v0 - row) : (row > v1 ? static_cast<u8>(row - v1) : 0);
            if (HasCopy(s)) {
                const u8 edge = s ? v0 : v1;   // slot 0's copy shows as the bottom row, the last slot's as the top
                if (e >= RingSlots()) {
                    dist = row > edge ? static_cast<u8>(row - edge) : static_cast<u8>(edge - row);
                    if (dist > 1) continue;    // further off, a tail
                } else if (s ? row <= edge : row >= edge) {
                    ++dist;                    // there the copy shows; the slot a row later
                }
            }
            u8 i = urgentCount++;
            while (i && dists[i - 1] > dist) { urgentList[i] = urgentList[i - 1]; dists[i] = dists[i - 1]; --i; }
            urgentList[i] = e;
            dists[i] = dist;
        }
    }

    NI RING void StreamPrepare() {
        prepareUnits = 0;
        if (vramOpCount[bb]) return;   // both batches still waiting
        UpdateView();
        UpdateRing();
        UpdateCopies();
        if (nPending) ClipDrawn();
        BuildUrgent();
    }

    // A pass's batch, in three phases by bank: the view's rows, then columns,
    // then off-screen row work, each while budget and CPU last.
    static bool streamBuilt;   // this pass builds a batch (the last one was uploaded)
    static bool streamOn;      // budget and CPU remain for the next phase
    static u8   streamFrame;   // frameCounter's low byte when this batch began

    // Vblank came while building: stop, and the batch goes up at the next one.
    // Time to stop: vblank came and the pass has had its minimum.
    AI static bool VBlankCame() {
        return static_cast<u8>(frameCounter) != streamFrame && cpuLeft <= stopAt;
    }

    NI STREAM void StreamRows() {
        streamBuilt = streamOn = !vramOpCount[bb];   // both batches still waiting: no batch
        if (!streamOn) return;
        streamFrame = static_cast<u8>(frameCounter);
#ifdef PLAYER2_SUPPORTED
        const bool two = multiplayer;
#else
        constexpr bool two = false;
#endif
        stopAt = static_cast<u8>(kStreamCycles - (video::Is50Hz() ? (two ? kStreamMin2PPAL : kStreamMin1PPAL)
                                                                   : (two ? kStreamMin2P    : kStreamMin1P)));
        cpuLeft = kStreamCycles > prepareUnits ? static_cast<u8>(kStreamCycles - prepareUnits) : 0;
        if (chunkActive && !chunkUrgent && urgentCount) {   // a tail yields to the view
            chunkActive = false;
            oldRow[chunkEntry] = kNoRow;   // its tiles may be out without its attributes: rewrite them all
        }
        const u8 full = video::Is50Hz() ? kVBlankUnitsPAL : kVBlankUnits;
        budget = full > vblankReserve ? static_cast<u8>(full - vblankReserve) : 0;
        nOps = nData = 0;
        for (;;) {
            if (cpuLeft < kCyclesStep || VBlankCame()) { streamOn = false; return; }   // no step is free
            cpuLeft = static_cast<u8>(cpuLeft - kCyclesStep);
            if (chunkActive) {
                if (!ChunkStep()) { streamOn = false; return; }
                continue;
            }
            if (urgentNext >= urgentCount) return;   // the view's rows are done: columns next
            const u8 e = urgentList[urgentNext];     // nearest first
            u16 l, r;
            ViewCols(l, r);
            if (pend[e] && Misses(e, l, r) && BeginChunk(e, l, r, 0xFFFF, true)) continue;
            ++urgentNext;
        }
    }

    NI COLS void StreamCols() {
        if (!streamOn) return;
        if (jobActive) Bind();   // the collision window may have slid since
        for (;;) {
            if (cpuLeft < kCyclesStep || VBlankCame()) { streamOn = false; return; }
            cpuLeft = static_cast<u8>(cpuLeft - kCyclesStep);
            if (!jobActive) {
                if (cpuLeft < kCyclesClaim) { streamOn = false; return; }
                cpuLeft = static_cast<u8>(cpuLeft - kCyclesClaim);
                u16 col; bool right;
                if (!PickColumn(col, right)) return;   // nothing to claim: off-screen work next
                BeginColumn(col, right);
            }
            bool stepped;
            { profile(SColumnStep); stepped = ColumnStep(); }
            if (!stepped) { streamOn = false; return; }
        }
    }

    NI STREAM void StreamTails() {
        if (streamOn) {
            for (;;) {
                if (cpuLeft < kCyclesStep || VBlankCame()) break;
                cpuLeft = static_cast<u8>(cpuLeft - kCyclesStep);
                if (chunkActive) {
                    if (!ChunkStep()) break;
                    continue;
                }
                if (!StartTail()) break;
            }
        }
        if (streamBuilt && nOps) {   // queue it; the next batch builds in the other
            vramOpCount[bb] = nOps;
            bb ^= 1;
            ++vramBatchesQueued;
        }
    }
}
