/**
 * @file save.cpp
 * @brief PS2 memory-card save (libmc over rom0:MCMAN/MCSERV). Ticked: one libmc
 *        command per call, so frames keep presenting while the card works.
 *
 * A save is a directory holding the data, icon.sys and a generated icon -- the
 * browser lists a directory without icon.sys as corrupted data. Paths are
 * "mc0:/<dir>/<file>" or "mc1:/<dir>/<file>", compared exactly. Never logs.
 */
#include "internal.hpp"
#include <pnes/save.hpp>

#include <libmc.h>
#include <loadfile.h>
#include <sjis.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {

#ifndef PS2_SAVE_DIR
#define PS2_SAVE_DIR "PNES"
#endif
#ifndef PS2_SAVE_FILENAME
#define PS2_SAVE_FILENAME "pnes_save"
#endif
#ifndef PS2_SAVE_TITLE
#define PS2_SAVE_TITLE "pnes"
#endif
#ifndef PS2_SAVE_MAX_BYTES
#define PS2_SAVE_MAX_BYTES 8192
#endif

constexpr bool IsPlainName(const char* s) {
    if (!*s) return false;
    for (; *s; ++s) {
        if (*s == '/' || *s == '\\' || *s == ':') return false;
    }
    return true;
}

constexpr bool Same(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static_assert(IsPlainName(PS2_SAVE_DIR),
    "PS2_SAVE_DIR must be a single non-empty name with no '/', '\\' or ':'");
static_assert(IsPlainName(PS2_SAVE_FILENAME),
    "PS2_SAVE_FILENAME must be a single non-empty name with no '/', '\\' or ':'");
// mcman entry names are 31 characters plus the terminator.
static_assert(sizeof(PS2_SAVE_DIR) <= 32, "PS2_SAVE_DIR must be at most 31 characters");
static_assert(sizeof(PS2_SAVE_FILENAME) <= 32, "PS2_SAVE_FILENAME must be at most 31 characters");
static_assert(!Same(PS2_SAVE_FILENAME, "icon.sys") && !Same(PS2_SAVE_FILENAME, "icon.icn"),
    "PS2_SAVE_FILENAME would overwrite the browser's icon files");
// mcIcon::title is 34 SJIS characters, terminator included.
static_assert(sizeof(PS2_SAVE_TITLE) <= 34, "PS2_SAVE_TITLE must be at most 33 characters");

// mcman's open flags (io_common.h's FIO_O_*, which newlib forbids including).
// libmc passes the mode through untouched, so newlib's O_* would be wrong.
constexpr int kRdOnly = 0x0001;
constexpr int kWrOnly = 0x0002;
constexpr int kCreat  = 0x0200;

constexpr char kDir[]      = "/" PS2_SAVE_DIR;
constexpr char kDataName[] = "/" PS2_SAVE_DIR "/" PS2_SAVE_FILENAME;
constexpr char kSysName[]  = "/" PS2_SAVE_DIR "/icon.sys";
constexpr char kIconName[] = "/" PS2_SAVE_DIR "/icon.icn";
constexpr char kIconFile[] = "icon.icn";   // icon.sys names it relative to the directory

constexpr char kPath0[] = "mc0:/" PS2_SAVE_DIR "/" PS2_SAVE_FILENAME;
constexpr char kPath1[] = "mc1:/" PS2_SAVE_DIR "/" PS2_SAVE_FILENAME;

// Port 0 and 1, slot 0. Multitap slots are not searched.
constexpr u8 kDeviceCount = 2;
static_assert(kDeviceCount <= 8, "::save::AccessibleDevices returns the mask in a u8");
constexpr const char* kDevicePath[kDeviceCount] = { kPath0, kPath1 };

// The GameCube's sector size, so @p size means the same prefix length everywhere.
constexpr std::size_t kAllocUnit = 8192;
constexpr std::size_t kSaveMax   = PS2_SAVE_MAX_BYTES;
static_assert(kSaveMax >= kAllocUnit && kSaveMax % kAllocUnit == 0,
    "PS2_SAVE_MAX_BYTES must be a non-zero multiple of 8192");

// Bytes per mcRead/mcWrite, so one tick moves a bounded amount.
constexpr u32 kChunk = 8192;

// mcGetInfo counts free space in 1 KiB clusters.
constexpr u32 kClusterBytes = 1024;
// A new directory's five 512-byte entries, plus a possible root cluster.
constexpr u32 kDirClusters = 4;

constexpr std::size_t RoundUp(const std::size_t n) {
    return ((n + kAllocUnit - 1) / kAllocUnit) * kAllocUnit;
}

constexpr u32 Clusters(const std::size_t bytes) {
    return static_cast<u32>((bytes + kClusterBytes - 1) / kClusterBytes);
}

// ---- The generated icon ---------------------------------------------------

// A flat square, both faces so no culling rule hides it, over a 128x128
// uncompressed texture. Symmetric, so the UV and Y conventions cannot flip it.
namespace icn {
constexpr int         kTexSide   = 128;
constexpr std::size_t kVerts     = 12;
constexpr std::size_t kVertBytes = 8 + 8 + 4 + 4;     // position, normal, uv, rgba
constexpr std::size_t kSize      = 20 + kVerts * kVertBytes + 20 + 16 + 8 + kTexSide * kTexSide * 2;

constexpr u16 Rgb5551(const u8 r, const u8 g, const u8 b) {
    return static_cast<u16>(0x8000 | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3));
}

constexpr std::array<u8, kSize> Build() {
    std::array<u8, kSize> out { };
    std::size_t at = 0;
    auto put16 = [&](const u16 v) { out[at++] = static_cast<u8>(v); out[at++] = static_cast<u8>(v >> 8); };
    auto put32 = [&](const u32 v) { put16(static_cast<u16>(v)); put16(static_cast<u16>(v >> 16)); };
    auto putF  = [&](const float f) { put32(std::bit_cast<u32>(f)); };

    put32(0x00010000);   // magic
    put32(1);            // animation shapes
    put32(0x07);         // uncompressed texture
    putF(1.0f);
    put32(kVerts);

    // 4096 is 1.0; the icon stands on y = 0 and rises into negative y.
    constexpr s16 L = -5120, R = 5120, T = -10240, B = 0, S = 4096;
    struct Corner { s16 x, y, u, v; };
    constexpr Corner tl { L, T, 0, 0 }, tr { R, T, S, 0 }, bl { L, B, 0, S }, br { R, B, S, S };
    const Corner order[kVerts] = { tl, tr, bl,  tr, br, bl,     // front
                                   tl, bl, tr,  tr, bl, br };   // back
    for (std::size_t i = 0; i < kVerts; ++i) {
        const Corner& c = order[i];
        const s16 nz = i < 6 ? -S : S;
        put16(static_cast<u16>(c.x)); put16(static_cast<u16>(c.y)); put16(0); put16(0);
        put16(0); put16(0); put16(static_cast<u16>(nz)); put16(0);
        put16(static_cast<u16>(c.u)); put16(static_cast<u16>(c.v));
        put32(0x80808080);
    }

    // One static frame.
    put32(1); put32(1); putF(1.0f); put32(0); put32(1);
    put32(0); put32(1); put32(1); put32(0);
    putF(0.0f); putF(1.0f);

    const u16 edge = Rgb5551(0xF0, 0xF0, 0xF0);
    const u16 fill = Rgb5551(0x20, 0x30, 0x90);
    for (int y = 0; y < kTexSide; ++y) {
        for (int x = 0; x < kTexSide; ++x) {
            const int d = x < y ? x : y;
            const int e = (kTexSide - 1 - x) < (kTexSide - 1 - y) ? kTexSide - 1 - x : kTexSide - 1 - y;
            put16((d < 8 || e < 8) ? edge : fill);
        }
    }
    return out;
}
} // namespace icn

alignas(64) constexpr std::array<u8, icn::kSize> kIcon = icn::Build();

// Everything a fresh save occupies, so Create refuses before writing anything.
constexpr u32 NeedClusters(const std::size_t size) {
    return Clusters(RoundUp(size)) + Clusters(sizeof(mcIcon)) + Clusters(kIcon.size()) + kDirClusters;
}

// ---- State ----------------------------------------------------------------

enum class Op : u8 { None, Saving, Loading, Creating, Deleting, Finding, GettingMeta, SettingMeta, Surveying };

enum class Phase : u8 { Info, Stat, MkDir, Open, SeekEnd, SeekStart, Xfer, Flush, Close, Unlink };

// One open-transfer-close against the card.
struct Job {
    const char* name;
    int         mode;
    const u8*   src;
    u8*         dst;
    u32         len;
    bool        checkLen;   ///< An existing save: refuse one shorter than the prefix.
};

constexpr const char* kUnlinkOrder[] = { kDataName, kIconName, kSysName, kDir };
constexpr u8 kUnlinkCount = sizeof kUnlinkOrder / sizeof kUnlinkOrder[0];

alignas(64) u8 staging[kSaveMax];
alignas(64) mcIcon meta;
alignas(64) sceMcTblGetDir statTbl;
void* metaOut = nullptr;

// libmc writes these when the command finishes, so they outlive the call.
int infoType   = 0;
int infoFree   = 0;
int infoFormat = 0;

Op          op       = Op::None;
Phase       phase    = Phase::Info;
u8          port     = 0;
bool        portFixed = false;
bool        inFlight = false;
int         fd       = -1;
std::size_t pending  = 0;
u8*         dest     = nullptr;

Job  jobs[3]  = { };
u8   jobCount = 0;
u8   jobIndex = 0;
u32  moved    = 0;
u32  chunk    = 0;

bool         holding    = false;   ///< Closing the file before reporting heldErr.
save::eError heldErr    = save::found;
bool         createdAny = false;   ///< Create has touched the card; a failure cleans up.
bool         cleaning   = false;
u8           unlinkIndex = 0;

save::eError lastErr = save::found;

save::eError sweepErr  = save::no_device;
bool         sweepSeen = false;

bool haveLocation = false;
u8   locationPort = 0;

save::eError deviceErr[kDeviceCount]   = { save::no_device, save::no_device };
bool         deviceKnown[kDeviceCount] = { };

std::size_t surveySize   = 0;
u8          surveyMask   = 0;
u8          surveyAccess = 0;

u8          freeMask       = 0;
std::size_t freeMaskSize   = 0;
u8          freeMaskAccess = 0;
bool        freeMaskValid  = false;

// SIO2MAN is already resident: input_init loads it during irq::init. The X
// set pairs with XSIO2MAN, which input_init falls back to the same way.
bool EnsureInit() {
    static bool tried = false;
    static bool ok    = false;
    if (tried) return ok;
    tried = true;
    const bool plain = SifLoadModule("rom0:MCMAN", 0, nullptr) >= 0 &&
                       SifLoadModule("rom0:MCSERV", 0, nullptr) >= 0;
    const bool x     = plain || (SifLoadModule("rom0:XMCMAN", 0, nullptr) >= 0 &&
                                 SifLoadModule("rom0:XMCSERV", 0, nullptr) >= 0);
    ok = x && mcInit(plain ? MC_TYPE_MC : MC_TYPE_XMC) >= 0;
    return ok;
}

constexpr u8 Rank(const save::eError err) {
    switch (err) {
        case save::no_device: return 0;
        case save::busy:      return 1;
        default:              return 2;
    }
}

save::eError MapResult(const int r) {
    switch (r) {
        case sceMcResSucceed:         return save::found;
        case sceMcResNoFormat:        return save::no_device;
        case sceMcResFullDevice:      return save::full;
        case sceMcResNoEntry:         return save::missing;
        case sceMcResDeniedPermit:
        case sceMcResDeniedPS1Permit: return save::denied;
        default:                      return r <= -10 ? save::no_device : save::failed;
    }
}

// 0 is the same card, -1 a newly inserted formatted one, -2 unformatted.
// Anything but a formatted PS2 card is not somewhere to save.
save::eError NoteInfo(const u8 p, const int r, const int type) {
    if (r == sceMcResChangedCard) {
        if (haveLocation && locationPort == p) haveLocation = false;
        freeMaskValid = false;
    }
    const bool usable = (r == sceMcResSucceed || r == sceMcResChangedCard) && type == sceMcTypePS2;
    const save::eError err = usable ? save::found : save::no_device;
    if (!deviceKnown[p] || deviceErr[p] != err) freeMaskValid = false;
    deviceErr[p]   = err;
    deviceKnown[p] = true;
    return err;
}

// Blocking: one mcGetInfo round trip, only ever made while nothing is in flight.
save::eError RefreshDevice(const u8 p) {
    if (!EnsureInit()) return save::no_device;
    if (mcGetInfo(p, 0, &infoType, &infoFree, &infoFormat) != 0) return save::no_device;
    int r = 0;
    mcSync(MC_WAIT, nullptr, &r);
    return NoteInfo(p, r, infoType);
}

save::eError CachedDevice(const u8 p) {
    return deviceKnown[p] ? deviceErr[p] : save::busy;
}

void Reset() {
    op          = Op::None;
    phase       = Phase::Info;
    fd          = -1;
    pending     = 0;
    dest        = nullptr;
    metaOut     = nullptr;
    portFixed   = false;
    jobCount    = 0;
    jobIndex    = 0;
    holding     = false;
    createdAny  = false;
    cleaning    = false;
    unlinkIndex = 0;
}

// Drains what libmc is doing rather than abandoning it: it takes one command at
// a time, so the next sequence would otherwise be refused.
void Abort() {
    int r = 0;
    if (inFlight) { mcSync(MC_WAIT, nullptr, &r); inFlight = false; }
    if (fd >= 0 && mcClose(fd) == 0) mcSync(MC_WAIT, nullptr, &r);
    Reset();
}

bool Finish(const save::eError err) {
    if (op == Op::Finding && err != save::found) haveLocation = false;
    lastErr = err;
    Reset();
    return true;
}

bool Issue(const int ret) {
    inFlight = (ret == 0);
    return inFlight;
}

bool Poll(int& result) {
    const int r = mcSync(MC_NOWAIT, nullptr, &result);
    if (r == 0) return false;
    inFlight = false;
    if (r < 0) result = -100;   // nothing was registered: report failed
    return true;
}

void RememberLocation() {
    haveLocation = true;
    locationPort = port;
}

void NoteOutcome(const save::eError err) {
    if (!sweepSeen || Rank(err) > Rank(sweepErr)) {
        sweepErr  = err;
        sweepSeen = true;
    }
}

bool IssueInfo() {
    phase = Phase::Info;
    if (Issue(mcGetInfo(port, 0, &infoType, &infoFree, &infoFormat))) return false;
    return Finish(save::failed);
}

bool NextPort(const save::eError err) {
    NoteOutcome(err);
    if (!portFixed && port + 1 < kDeviceCount) {
        ++port;
        return IssueInfo();
    }
    return Finish(sweepErr);
}

bool IssueUnlink() {
    phase = Phase::Unlink;
    if (Issue(mcDelete(port, 0, kUnlinkOrder[unlinkIndex]))) return false;
    return cleaning ? Finish(heldErr) : Finish(save::failed);
}

bool StartCleanup(const save::eError err) {
    heldErr     = err;
    cleaning    = true;
    unlinkIndex = 0;
    return IssueUnlink();
}

bool Fail(const save::eError err) {
    return (op == Op::Creating && createdAny) ? StartCleanup(err) : Finish(err);
}

bool CloseWith(const save::eError err) {
    heldErr = err;
    holding = true;
    phase   = Phase::Close;
    if (Issue(mcClose(fd))) return false;
    fd = -1;
    return Fail(err);
}

bool StartJob(const u8 i) {
    jobIndex = i;
    moved    = 0;
    phase    = Phase::Open;
    if (Issue(mcOpen(port, 0, jobs[i].name, jobs[i].mode))) return false;
    return Fail(save::failed);
}

bool XferNext() {
    const Job& j = jobs[jobIndex];
    if (moved == j.len) {
        if (j.src) {
            phase = Phase::Flush;
            if (Issue(mcFlush(fd))) return false;
            return CloseWith(save::failed);
        }
        phase = Phase::Close;
        if (Issue(mcClose(fd))) return false;
        return Fail(save::failed);
    }
    const u32 left = j.len - moved;
    chunk = left < kChunk ? left : kChunk;
    phase = Phase::Xfer;
    const int ret = j.src ? mcWrite(fd, j.src + moved, static_cast<int>(chunk))
                          : mcRead(fd, j.dst + moved, static_cast<int>(chunk));
    if (Issue(ret)) return false;
    return CloseWith(save::failed);
}

bool Complete() {
    switch (op) {
        case Op::Loading:
            std::memcpy(dest, staging, pending);
            RememberLocation();
            break;
        case Op::Saving:
        case Op::Creating:
            RememberLocation();
            freeMaskValid = false;
            break;
        case Op::GettingMeta:
            std::memcpy(metaOut, &meta, sizeof meta);
            break;
        default:
            break;
    }
    return Finish(save::found);
}

// ---- The free-space sweep -------------------------------------------------

void SurveyPublish() {
    freeMask       = surveyMask;
    freeMaskSize   = surveySize;
    freeMaskAccess = surveyAccess;
    freeMaskValid  = true;
    Reset();
}

void SurveyNext() {
    if (++port >= kDeviceCount) { SurveyPublish(); return; }
    phase = Phase::Info;
    if (!Issue(mcGetInfo(port, 0, &infoType, &infoFree, &infoFormat))) SurveyPublish();
}

void SurveyStep(const int result) {
    if (phase == Phase::Info) {
        if (NoteInfo(port, result, infoType) != save::found) { SurveyNext(); return; }
        if (static_cast<u32>(infoFree) >= NeedClusters(surveySize)) {
            surveyMask = static_cast<u8>(surveyMask | (1u << port));
            SurveyNext();
            return;
        }
        // Overwriting this game's own save consumes nothing.
        phase = Phase::Stat;
        if (!Issue(mcGetDir(port, 0, kDataName, 0, 1, &statTbl))) SurveyNext();
        return;
    }
    if (result > 0 && statTbl.FileSizeByte >= RoundUp(surveySize)) {
        surveyMask = static_cast<u8>(surveyMask | (1u << port));
    }
    SurveyNext();
}

void SurveyBegin(const std::size_t size, const u8 accessible) {
    op           = Op::Surveying;
    port         = 0;
    surveySize   = size;
    surveyMask   = 0;
    surveyAccess = accessible;
    phase        = Phase::Info;
    if (!Issue(mcGetInfo(port, 0, &infoType, &infoFree, &infoFormat))) SurveyPublish();
}

// ---- The sequence ---------------------------------------------------------

bool Step(const int result) {
    switch (phase) {
        case Phase::Info: {
            const save::eError err = NoteInfo(port, result, infoType);
            if (err != save::found) return NextPort(err);
            phase = Phase::Stat;
            if (Issue(mcGetDir(port, 0, kDataName, 0, 1, &statTbl))) return false;
            return Finish(save::failed);
        }

        case Phase::Stat: {
            if (result < 0 && result != sceMcResNoEntry) return NextPort(MapResult(result));
            const bool exists = result > 0;

            if (op == Op::Creating) {
                if (exists) return Finish(save::exists);
                if (static_cast<u32>(infoFree) < NeedClusters(pending)) return Finish(save::full);
                phase = Phase::MkDir;
                if (Issue(mcMkDir(port, 0, kDir))) return false;
                return Finish(save::failed);
            }
            if (!exists) return NextPort(save::missing);
            if (op == Op::Finding) {
                RememberLocation();
                return Finish(save::found);
            }
            if (op == Op::Deleting) {
                unlinkIndex = 0;
                return IssueUnlink();
            }
            return StartJob(0);
        }

        // A directory already there is fine, and its error code is not
        // documented, so only a full or missing card stops here: open decides.
        case Phase::MkDir:
            if (result < 0) {
                const save::eError err = MapResult(result);
                if (err == save::full || err == save::no_device) return Finish(err);
            }
            createdAny = true;
            return StartJob(0);

        case Phase::Open:
            if (result < 0) return Fail(MapResult(result));
            fd = result;
            if (!jobs[jobIndex].checkLen) return XferNext();
            phase = Phase::SeekEnd;
            if (Issue(mcSeek(fd, 0, SEEK_END))) return false;
            return CloseWith(save::failed);

        case Phase::SeekEnd: {
            if (result < 0) return CloseWith(MapResult(result));
            const std::size_t len = static_cast<std::size_t>(result);
            if (len < kAllocUnit || pending > len) return CloseWith(save::full);
            phase = Phase::SeekStart;
            if (Issue(mcSeek(fd, 0, SEEK_SET))) return false;
            return CloseWith(save::failed);
        }

        case Phase::SeekStart:
            if (result != 0) return CloseWith(result < 0 ? MapResult(result) : save::failed);
            return XferNext();

        case Phase::Xfer:
            if (result != static_cast<int>(chunk)) {
                const bool writing = jobs[jobIndex].src != nullptr;
                return CloseWith(result < 0 ? MapResult(result) : (writing ? save::full : save::failed));
            }
            moved += chunk;
            return XferNext();

        case Phase::Flush:
            if (result < 0) return CloseWith(MapResult(result));
            phase = Phase::Close;
            if (Issue(mcClose(fd))) return false;
            fd = -1;
            return Fail(save::failed);

        case Phase::Close:
            fd = -1;
            if (holding) { holding = false; return Fail(heldErr); }
            if (result < 0) return Fail(MapResult(result));
            if (jobIndex + 1 < jobCount) return StartJob(static_cast<u8>(jobIndex + 1));
            return Complete();

        // Delete reports on the data file; the rest, and every cleanup step, is
        // best effort.
        case Phase::Unlink:
            if (!cleaning && unlinkIndex == 0 && result < 0) {
                if (result == sceMcResNoEntry) return NextPort(save::missing);
                return Finish(MapResult(result));
            }
            if (++unlinkIndex < kUnlinkCount) return IssueUnlink();
            if (cleaning) return Finish(heldErr);
            haveLocation  = false;
            freeMaskValid = false;
            return Finish(save::found);
    }
    return Finish(save::failed);
}

void DefaultMeta() {
    static constexpr iconIVECTOR kBg[4] = {
        { 0x20, 0x30, 0x90, 0 }, { 0x10, 0x10, 0x40, 0 },
        { 0x10, 0x10, 0x40, 0 }, { 0x20, 0x30, 0x90, 0 },
    };
    static constexpr iconFVECTOR kDir3[3] = {
        { 0.5f, 0.5f, 0.5f, 0.0f }, { 0.0f, -0.4f, -0.1f, 0.0f }, { -0.5f, -0.5f, 0.5f, 0.0f },
    };
    static constexpr iconFVECTOR kCol[3] = {
        { 0.3f, 0.3f, 0.3f, 0.0f }, { 0.4f, 0.4f, 0.4f, 0.0f }, { 0.5f, 0.5f, 0.5f, 0.0f },
    };
    static constexpr iconFVECTOR kAmbient = { 0.5f, 0.5f, 0.5f, 0.0f };

    std::memset(&meta, 0, sizeof meta);
    strcpy_sjis(reinterpret_cast<short*>(meta.title), PS2_SAVE_TITLE);
    // The break falls after the whole title, so it is all on line one.
    meta.nlOffset = static_cast<unsigned short>(2 * (sizeof(PS2_SAVE_TITLE) - 1));
    meta.type     = MCICON_TYPE_SAVED_DATA;
    meta.trans    = 0x60;
    std::memcpy(meta.bgCol, kBg, sizeof kBg);
    std::memcpy(meta.lightDir, kDir3, sizeof kDir3);
    std::memcpy(meta.lightCol, kCol, sizeof kCol);
    std::memcpy(meta.lightAmbient, kAmbient, sizeof kAmbient);
}

// The header and icon names are ours to keep right: either wrong and the
// browser shows the save as corrupted.
void FixMeta() {
    std::memcpy(meta.head, "PS2D", 4);
    if (meta.view[0] == '\0') {
        std::memcpy(meta.view, kIconFile, sizeof kIconFile);
        std::memcpy(meta.copy, kIconFile, sizeof kIconFile);
        std::memcpy(meta.del,  kIconFile, sizeof kIconFile);
    }
}

u8 ParseDevice(const char* const path) {
    for (u8 p = 0; p < kDeviceCount; ++p) {
        if (std::strcmp(path, kDevicePath[p]) == 0) return p;
    }
    return kDeviceCount;
}

bool Begin(const Op want, const u8* const src, u8* const tar, const std::size_t size, const char* const path) {
    const bool moves = want == Op::Saving || want == Op::Loading || want == Op::Creating;
    if (moves && (size == 0 || size > kSaveMax)) return Finish(save::too_large);
    if (!EnsureInit()) return Finish(save::no_device);

    port      = 0;
    portFixed = false;
    if (path) {
        port = ParseDevice(path);
        if (port >= kDeviceCount) return Finish(save::bad_path);
        portFixed = true;
    } else if (want != Op::Finding && haveLocation) {
        port      = locationPort;
        portFixed = true;
    }

    const u32 unit = static_cast<u32>(RoundUp(size));
    switch (want) {
        case Op::Saving:
        case Op::Creating:
            if (!src) return Finish(save::failed);
            // Copied now: the game may keep changing its state while this runs.
            std::memset(staging, 0, unit);
            std::memcpy(staging, src, size);
            jobs[0] = { kDataName, kWrOnly | (want == Op::Creating ? kCreat : 0),
                        staging, nullptr, unit, want == Op::Saving };
            jobCount = 1;
            if (want == Op::Creating) {
                DefaultMeta();
                FixMeta();
                jobs[1] = { kSysName,  kWrOnly | kCreat, reinterpret_cast<const u8*>(&meta),
                            nullptr, sizeof meta, false };
                jobs[2] = { kIconName, kWrOnly | kCreat, kIcon.data(), nullptr,
                            static_cast<u32>(kIcon.size()), false };
                jobCount = 3;
            }
            break;
        case Op::Loading:
            if (!tar) return Finish(save::failed);
            dest     = tar;
            jobs[0]  = { kDataName, kRdOnly, nullptr, staging, static_cast<u32>(size), true };
            jobCount = 1;
            break;
        case Op::GettingMeta:
            if (!tar) return Finish(save::failed);
            metaOut  = tar;
            jobs[0]  = { kSysName, kRdOnly, nullptr, reinterpret_cast<u8*>(&meta), sizeof meta, false };
            jobCount = 1;
            break;
        case Op::SettingMeta:
            if (!src) return Finish(save::failed);
            std::memcpy(&meta, src, sizeof meta);
            FixMeta();
            jobs[0]  = { kSysName, kWrOnly | kCreat, reinterpret_cast<const u8*>(&meta),
                         nullptr, sizeof meta, false };
            jobCount = 1;
            break;
        default:
            break;
    }

    op        = want;
    pending   = size;
    sweepErr  = save::no_device;
    sweepSeen = false;
    return IssueInfo();
}

bool Tick(const Op want, const u8* const src, u8* const tar, const std::size_t size, const char* const path) {
    if (op == Op::None) return Begin(want, src, tar, size, path);
    if (op != want) return false;
    if (pending != size) { Abort(); lastErr = save::failed; return true; }

    int result = 0;
    if (!Poll(result)) return false;
    return Step(result);
}

// A sweep is only a cache refresh for a menu, so a real operation abandons it.
bool Busy(const Op want) {
    if (op == Op::Surveying && want != Op::Surveying) Abort();
    return op != Op::None && op != want;
}

const char* PathOf(const save::Response* const response) {
    return (response && response->path && response->path[0]) ? response->path : nullptr;
}

save::Response Report(const bool done) {
    return { .done = done,
             .err  = done ? lastErr : save::found,
             .path = (done && haveLocation) ? kDevicePath[locationPort] : nullptr };
}

constexpr save::Response kBusy = { .done = false, .err = save::busy, .path = nullptr };

} // namespace

namespace save {

Response Save(const void* src, const std::size_t size) {
    if (Busy(Op::Saving)) return kBusy;
    return Report(Tick(Op::Saving, static_cast<const u8*>(src), nullptr, size, nullptr));
}

Response Load(void* tar, const std::size_t size) {
    if (Busy(Op::Loading)) return kBusy;
    return Report(Tick(Op::Loading, nullptr, static_cast<u8*>(tar), size, nullptr));
}

Response Load(void* tar, const std::size_t size, const Response* response) {
    if (Busy(Op::Loading)) return kBusy;
    return Report(Tick(Op::Loading, nullptr, static_cast<u8*>(tar), size, PathOf(response)));
}

Response CreateSave(const void* src, const std::size_t size, const Response* response) {
    if (Busy(Op::Creating)) return kBusy;
    const char* const named = PathOf(response);
    return Report(Tick(Op::Creating, static_cast<const u8*>(src), nullptr, size, named ? named : kPath0));
}

Response GetSaveLocation() {
    if (Busy(Op::Finding)) return kBusy;
    return Report(Tick(Op::Finding, nullptr, nullptr, 0, nullptr));
}

Response Delete() {
    if (Busy(Op::Deleting)) return kBusy;
    return Report(Tick(Op::Deleting, nullptr, nullptr, 0, nullptr));
}

/// @p tar is an mcIcon: the save's icon.sys.
Response GetMetaData(void* tar) {
    if (Busy(Op::GettingMeta)) return kBusy;
    return Report(Tick(Op::GettingMeta, nullptr, static_cast<u8*>(tar), 0, nullptr));
}

/// @p src is an mcIcon. Its head is forced to "PS2D", and empty icon names are
/// pointed at the generated icon.
Response SetMetaData(const void* src) {
    if (Busy(Op::SettingMeta)) return kBusy;
    return Report(Tick(Op::SettingMeta, static_cast<const u8*>(src), nullptr, 0, nullptr));
}

// Idle, this blocks for one mcGetInfo per port; mid-sequence it answers from cache.
u8 AccessibleDevices() {
    const bool idle = (op == Op::None);
    u8 mask = 0;
    for (u8 p = 0; p < kDeviceCount; ++p) {
        const eError err = idle ? RefreshDevice(p) : CachedDevice(p);
        if (err == found) mask = static_cast<u8>(mask | (1u << p));
    }
    return mask;
}

Response GetDeviceStatus(const u8 index) {
    if (index >= kDeviceCount) return { .done = true, .err = no_device, .path = nullptr };
    if (op == Op::Surveying) Abort();

    const eError err = (op == Op::None) ? RefreshDevice(index) : CachedDevice(index);
    if (err == busy) return kBusy;
    return { .done = true, .err = err, .path = err == found ? kDevicePath[index] : nullptr };
}

// One libmc command of the sweep per call; the answer is the last finished one.
u8 FreeDevices(const std::size_t size) {
    if (size == 0 || size > kSaveMax) return 0;

    const u8   accessible = AccessibleDevices();
    const bool fresh      = freeMaskValid && freeMaskSize == size && freeMaskAccess == accessible;

    if (op == Op::Surveying) {
        if (surveySize == size && surveyAccess == accessible) {
            int result = 0;
            if (Poll(result)) SurveyStep(result);
            return fresh ? freeMask : 0;
        }
        Abort();
    }

    if (op != Op::None) return fresh ? freeMask : 0;
    if (fresh) return freeMask;

    if (accessible == 0) {
        freeMask       = 0;
        freeMaskSize   = size;
        freeMaskAccess = 0;
        freeMaskValid  = true;
        return 0;
    }

    SurveyBegin(size, accessible);
    return 0;
}

} // namespace save
