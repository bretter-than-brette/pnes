#include "player.hpp"

#include "../../technology.hpp"
#include "../../graphics/metatiles.hpp"
#include "collision_map.hpp"
#include "levels.hpp"
#include "../level.hpp"
#include "../../banks.hpp"   // ACTORS
#include "../../actor/animator.hpp"
#include "../../types.hpp"
#include "../../../ui/impl/sounds.hpp"
#include "../../graphics/charmaps.hpp"
#include <pnes/extras/bcd.hpp>
#include <pnes/logger.hpp>
#include <pnes/input.hpp>

using namespace demo;

namespace demo::level {

// Player physics and the collision queries it drives. Runs three times per
// frame against collision_map's occupancy planes.
ACTORS static u8 PlayerPort(const Player* p)     { return p == &player1 ? port1     : port2;     }
ACTORS static u8 PlayerLastPort(const Player* p) { return p == &player1 ? lastPort1 : lastPort2; }

NI ACTORS static void PlayerFollowCamera(Player* p) {
    Actor*       self = &p->actor;
    cexpr(TARGET_NES) auto lead = static_cast<const Actor*>(&player1.actor);
    cexpr(PNES_FIXED_VIEWPORT) auto   maxX = static_cast<i16>(video::viewport_px() - 16);

    const i16 delta = static_cast<i16>(self->worldSpace.x - lead->worldSpace.x);
    i16       sx    = static_cast<i16>(lead->screen.x) + static_cast<i16>(delta >> 3);

    if (sx < 0 || sx > maxX) {
        sx = sx < 0 ? 0 : maxX;
        self->worldSpace.x = static_cast<u16>(lead->worldSpace.x
            + static_cast<u16>(static_cast<i16>(sx - static_cast<i16>(lead->screen.x)) << 3));
    }

    self->screen.x = static_cast<oam::oam_t>(sx);
}


ACTORS static u16 ActorTX(const Actor* self) { return self->worldSpace.x >> 3; }
ACTORS static u16 ActorPY(const Actor* self) { return self->worldSpace.y >> 3; }   // world px, HUD band included

// World Y wraps at a power of two past the tallest level and a band above
// it; that band, past the level's bottom, reads as negative.
constexpr u16 kAboveBandPx = 256;
constexpr u16 WorldYPx() {
    u16 p = 256;
    while (p < kHudPx + kMaxLevelHeight * 16 + kAboveBandPx) p = static_cast<u16>(p * 2);
    return p;
}
constexpr u16 kWorldYPx   = WorldYPx();
static_assert(kWorldYPx <= 8192, "world Y is 1/8 px in a u16");
constexpr u16 kWorldYMask = static_cast<u16>(kWorldYPx * 8 - 1);
// Void out: the sprite's top crossing the level's bottom edge while falling.
AI static u16 VoidPx() { return static_cast<u16>(kHudPx + levelHeight * 16); }

constexpr auto kPlayerBox = Actor::ActorTypeMetadata[static_cast<size_t>(Actor::eActorType::Player)];

// Side slack: walls and rising heads may sink this far in; EdgePush shoves them back out.
constexpr u8 kSlack = 2;

// Every tile collision query the player makes; noclip answers them all "clear".
AI static bool PlayerBlocked(const u16 px, const u16 py, const vec2<u8> dimensions, const u8 want = kHitSolid) {
#ifndef NDEBUG
    if (debugNoclip) return false;
#endif
    return level::Blocked(px, py, dimensions, want);
}

// Only cells the hitbox newly enters count, so a wedged player can fall or walk out.
// Feet entering a row from above also land on platforms.
ACTORS static bool EntersSolidRow(const u16 tx, const u16 py, const i8 dy) {
    const u16 top = static_cast<u16>(py + kPlayerBox.collisionInsetY);
    const u16 e0  = dy > 0 ? static_cast<u16>(top + kPlayerBox.collisionShape.y - 1) : top;
    const u16 e1  = static_cast<u16>(e0 + dy);
    if (!((e0 ^ e1) >> 4)) return false;
    const u16 left = static_cast<u16>(tx + kPlayerBox.collisionInsetX);
    if (dy > 0) return PlayerBlocked(left, e1, {kPlayerBox.collisionShape.x, 1}, kHitLanding);   // landing: full width
    return PlayerBlocked(static_cast<u16>(left + kSlack), e1,
                         {static_cast<u8>(kPlayerBox.collisionShape.x - 2 * kSlack), 1});
}

ACTORS static bool EntersSolidCol(const u16 tx, const u16 py, const i8 dx) {
    const u16 left = static_cast<u16>(tx + kPlayerBox.collisionInsetX);
    const u16 e0   = dx > 0 ? static_cast<u16>(left + kPlayerBox.collisionShape.x - 1 - kSlack)
                            : static_cast<u16>(left + kSlack);
    const u16 e1   = static_cast<u16>(e0 + dx);
    if (!((e0 ^ e1) >> 4)) return false;
    return PlayerBlocked(e1, static_cast<u16>(py + kPlayerBox.collisionInsetY), {1, kPlayerBox.collisionShape.y});
}

COLD static void PushCoinVRAM(const CoinPick& pick) {
    const u8 slot = RingSlotOf(pick.row);
    if (slot == kNotResident) return;   // not in the ring: it streams in already collected
    const u8  m  = pick.reveal;
    const u16 tx = static_cast<u16>(pick.col + ringColOff) << 1;   // NES: NtAddr wraps the ring
    for (u8 copy = 0; copy < 2; ++copy) {
        if (copy && !HasCopy(slot)) break;
        const u16 ty = static_cast<u16>((slot << 1) + (copy ? PageRows() : 0));
#ifdef TARGET_NES
        const u16 top    = NtAddr(tx, ty);
        const u16 bottom = top + 32;
#else
        const u16 top    = ppu::CartesianToAddress({tx, ty});
        const u16 bottom = ppu::CartesianToAddress({tx, static_cast<u16>(ty + 1)});
#endif
        // Quadrant arrays as streaming reads them: BL is top-right, UR bottom-left.
        CoinVRAMPush(top,    Metatiles_UL[m], Metatiles_BL[m]);
        CoinVRAMPush(bottom, Metatiles_UR[m], Metatiles_BR[m]);
        CoinAttrPush(AttrAt(pick.col, slot, copy));
    }
}

// One coin a frame across both players: a second waits a frame, halving the burst.
static bool coinTaken;
static u8 coins;   // the HUD's count, 00-99, wrapping

NI COLD static void CountCoin() {
    if (++coins > 99) coins = 0;
    u8 digits[bcd_tiles<u8> + 1];
    bcd<charmap_generic>(coins, digits);
    HudCoinsPush(digits[0], digits[1]);
}

// A coin a frame at most: cold.
NI COLD static void TakeCoin() {
    PushCoinVRAM(coinPick);
    CountCoin();
}

ACTORS static void CollectCoinsFor(const u8 who) {
    if (coinTaken) return;
    if (CollectCoinsInCells(who)) {
        coinTaken = true;
        InColdBank(TakeCoin);
#ifdef TARGET_NES   // NES-only effect for now: off-NES tables have no coin sample yet
        ui::impl::PostSfx(sfx::coin);
#endif
    }
}

// The player's collision box as cells, for EdgePush and coins alike.
AI static void PlayerCells(const Actor* self) {
    CellsFor(static_cast<u16>(ActorTX(self) + kPlayerBox.collisionInsetX),
             static_cast<u16>(ActorPY(self) + kPlayerBox.collisionInsetY), kPlayerBox.collisionShape);
}

NI ACTORS static void ShiftX(Player* p, const i16 dx, const int rawX) {
    Actor* self = &p->actor;
    cexpr(PNES_FIXED_VIEWPORT) auto playerMaxXPos = (video::viewport_px() - 16);
    if (p == &player1) {
        cexpr(PNES_FIXED_VIEWPORT) auto playerScrollPos = (video::viewport_px() >> 1);
        const u16 maxCam = maxCameraX;   // level-constant, hoisted -- see levels.hpp
        i16       sx     = static_cast<i16>(self->screen.x) + dx;
        const i16 excess = sx - static_cast<i16>(playerScrollPos);

        i16 scroll = 0;
        if (excess > 0) {
            const u16 room = cameraX < maxCam ? maxCam - cameraX : 0;
            scroll = static_cast<u16>(excess) <= room ? excess : static_cast<i16>(room);
        } else if (excess < 0) {
            const u16 want = static_cast<u16>(-excess);
            scroll = want <= cameraX ? excess : -static_cast<i16>(cameraX);
        }

        if (scroll) {
            cameraX = static_cast<u16>(static_cast<i16>(cameraX) + scroll);
            sx     -= scroll;
        }

        if (sx < 0) sx = 0;
        else if (sx > static_cast<i16>(playerMaxXPos)) sx = static_cast<i16>(playerMaxXPos);
        self->screen.x = static_cast<oam::oam_t>(sx);
        self->worldSpace.x = static_cast<u16>(((cameraX + self->screen.x) << 3) | (static_cast<u16>(rawX) & 7));
    } else {
        self->worldSpace.x = static_cast<u16>(rawX);
        PlayerFollowCamera(p);
    }
}

NI ACTORS static void ProcessMovement(Player* p, const vec2<i8> &moveForce, const u16 tx,
                                   const bool blockedBelow) {
    Actor* self = &p->actor;
    {
        const int rawY = static_cast<int>(self->worldSpace.y) + moveForce.y;
        // Whole px crossed, in 8 bits: |v| < 128, so the sub-px sum fits an i8.
        if (const i8 dy = static_cast<i8>(static_cast<i8>((self->worldSpace.y & 7) + moveForce.y) >> 3)) {
            const u16 py = ActorPY(self);
            if (const bool hit = dy == 1 ? blockedBelow : EntersSolidRow(tx, py, dy); !hit) {
                self->worldSpace.y = static_cast<u16>(rawY) & kWorldYMask;
                // Falling never wraps here: the wrap is a band past the void line.
                if (dy > 0 && py < VoidPx() && static_cast<u16>(py + dy) >= VoidPx()) playerDied = true;   // void out
            } else {
                // Land or bonk flush against the block; a leftover gap keeps us airborne and eats jumps.
                const u16 edge = static_cast<u16>(py + kPlayerBox.collisionInsetY + (dy > 0 ? kPlayerBox.collisionShape.y - 1 : 0));
                const i16 snap = dy > 0 ? static_cast<i16>(15 - (edge & 15)) : static_cast<i16>(-(edge & 15));
                self->worldSpace.y = static_cast<u16>((py + snap) << 3) & kWorldYMask;
                self->moveForce.y  = 0;
            }
        } else {
            self->worldSpace.y = static_cast<u16>(rawY) & kWorldYMask;
        }
    }

    if (!moveForce.x) return;

    const int rawX = static_cast<int>(self->worldSpace.x) + moveForce.x;
    const i8  dx   = static_cast<i8>(static_cast<i8>((self->worldSpace.x & 7) + moveForce.x) >> 3);
    if (!dx) {
        if (rawX >= 0) self->worldSpace.x = static_cast<u16>(rawX);
        return;
    }

    if (rawX < 0 || (dx < 0 && tx == 0)) { self->moveForce.x = 0; return; }
    if (EntersSolidCol(tx, ActorPY(self), static_cast<i8>(dx))) {
        self->moveForce.x = 0;
        return;
    }

    ShiftX(p, dx, rawX);
}

// Any side overlap pushes the player toward the clear side, at most kSlack px a frame.
NI ACTORS static bool SideSolid(const Actor* self, const u8 dx) {
    return PlayerBlocked(static_cast<u16>(ActorTX(self) + (kPlayerBox.collisionInsetX + dx)),
                         static_cast<u16>(ActorPY(self) + kPlayerBox.collisionInsetY),
                         {1, kPlayerBox.collisionShape.y});
}

// The box overlaps a solid: returns true when crushed (solid at both sides, or
// buried in one block with ground below), else pushes out. Rare, so kept apart.
NI ACTORS static bool EdgePushOut(Player* p) {
    Actor* self = &p->actor;
    constexpr u8 w = kPlayerBox.collisionShape.x;
    const u16 tx = ActorTX(self);
    const u16 py = ActorPY(self);
    const u8 lo = static_cast<u8>(static_cast<u8>(tx) + kPlayerBox.collisionInsetX) & 15;
    const bool left  = SideSolid(self, 0);
    const bool right = SideSolid(self, w - 1);
    i8 push;
    if (left && right) {
        if (lo + (w - 1) >= 16) return true;                   // two blocks: sandwiched
        return EntersSolidRow(tx, py, 1);                      // one block: fall out, or crushed on ground
    }
    if (left) {
        const u8 depth = static_cast<u8>(16 - lo);
        push = static_cast<i8>(depth < kSlack ? depth : kSlack);
    } else {
        const u8 depth = static_cast<u8>(((lo + w - 1) & 15) + 1);
        if (tx < kSlack) return true;                          // no room at the world's left edge
        push = static_cast<i8>(-(depth < kSlack ? depth : kSlack));
    }
    if ((self->moveForce.x < 0) != (push < 0)) self->moveForce.x = 0;   // stop driving into it
    ShiftX(p, push, static_cast<int>(self->worldSpace.x & ~7) + push * 8);
    return false;
}

// cells: the player's, now. The usual case is one lookup, clear.
AI static bool EdgePush(Player* p) {
#ifndef NDEBUG
    if (debugNoclip) return false;
#endif
    return CellsSolid() && EdgePushOut(p);
}

AI static bool CanJump(const bool grounded) {
#ifndef NDEBUG
    if (debugAirJump) return true;
#endif
    return grounded;
}

// Climbing: hung on one side of a climbable column, the sprite kClimbInset px
// off its edge; the box pokes kSlack into the next column, which ClimbTo keeps
// clear of solids. The grip is the box's top row.
constexpr u8 kClimbInset = 4;

AI static u16 GripPY(const Actor* self) { return static_cast<u16>(ActorPY(self) + kPlayerBox.collisionInsetY); }

// Noclip doesn't apply: climbables never block.
NI ACTORS static bool ClimbableAt(const u16 col, const u16 gripPy) {
    return level::Blocked(static_cast<u16>(col << 4), gripPy, {1, 1}, kHitClimb);
}

// Hangs the player on col's left or right side, facing it; false if a solid's in the way.
NI ACTORS static bool ClimbTo(Player* p, const u16 col, const bool right) {
    Actor* self = &p->actor;
    const u16 x0 = static_cast<u16>(col << 4);
    const u16 x  = right ? static_cast<u16>(x0 + kClimbInset) : (x0 >= kClimbInset ? static_cast<u16>(x0 - kClimbInset) : 0);
    if (PlayerBlocked(static_cast<u16>(x + kPlayerBox.collisionInsetX), GripPY(self), kPlayerBox.collisionShape)) return false;
    self->horizontalFacingDir = right;   // the right side faces left
    ShiftX(p, static_cast<i16>(x - ActorTX(self)), static_cast<int>(x << 3));
    return true;
}

NI ACTORS static void ClimbState(Player* p, const Actor::eActorState state) {
    p->actor.actorState = state;
    p->actor.moveForce  = vec2<i8>{0, 0};
    p->xForce   = 0;
    p->yForce   = 0;
    p->runTimer = 0;
    p->climbHold = 0;
}

// Up grabs the climbable at the grip, on the side the player's centre is.
// Held up only catches while falling, so a jump off doesn't re-grab at once.
NI ACTORS static bool TryGrab(Player* p, const u8 port, const u8 lastPort, const u16 tx, const bool grounded) {
    if (!(port & input::UP)) return false;
    if ((lastPort & input::UP) && (grounded || p->actor.moveForce.y <= 0)) return false;
    const u16 cx = static_cast<u16>(tx + 8);
    if (!ClimbableAt(cx >> 4, GripPY(&p->actor))) return false;
    if (!ClimbTo(p, cx >> 4, (cx & 15) >= 8)) return false;
    ClimbState(p, Actor::Climbing);
    return true;
}

// One climbing frame: jump off, flip sides or swing with left/right, climb with up/down.
NI ACTORS static void Climb(Player* p, const u8 port, const u8 lastPort, const u16 tx, const bool blockedBelow) {
    Actor* self = &p->actor;
    const u8 pressed = static_cast<u8>(port & ~lastPort);
    if (p == &player1) ringSpareBelow = (port & (input::UP | input::DOWN)) == input::DOWN;

    if (pressed & input::A) {
        ClimbState(p, Actor::Normal);
        self->moveForce.y = static_cast<i8>(-JumpInit());
#ifdef TARGET_NES   // NES-only effect for now: off-NES tables have no jump sample yet
        ui::impl::PostSfx(sfx::jump);
#endif
        return;
    }

    const u16  cx    = static_cast<u16>(tx + 8);
    const u16  col   = cx >> 4;
    const bool right = (cx & 15) >= 8;
    // Taps flip sides or swing across; held outward at an edge, the player lets go.
    const bool l = port & input::LEFT, r = port & input::RIGHT;
    u8 hold = 0;
    if (l != r) {
        const bool tap = pressed & (r ? input::RIGHT : input::LEFT);
        const u16 next = r ? static_cast<u16>(col + 1) : static_cast<u16>(col - 1);
        if (r != right) {
            if (tap) { ClimbTo(p, col, r); return; }                         // flip sides
        } else if ((r || col) && ClimbableAt(next, GripPY(self))) {
            if (tap) { ClimbTo(p, next, !r); return; }                       // swing across
        } else if ((hold = static_cast<u8>(p->climbHold + 1)) >= ClimbLetGo()) {
            ClimbState(p, Actor::Normal);                                    // off the edge
            return;
        }
    }
    p->climbHold = hold;

    const bool up = port & input::UP, down = port & input::DOWN;
    if (up == down) return;
    if (down && blockedBelow) { ClimbState(p, Actor::Normal); return; }     // feet down: stand
    const u16 y0 = self->worldSpace.y;
    ProcessMovement(p, {0, static_cast<i8>(up ? -ClimbSpeed() : ClimbSpeed())}, tx, blockedBelow);
    self->moveForce.y = 0;
    if (ClimbableAt(col, GripPY(self))) return;
    if (up) self->worldSpace.y = y0;        // the top: stopped
    else    ClimbState(p, Actor::Normal);   // below the bottom: fall off
}

// Swimming: the box's centre is in water. Noclip doesn't apply: water never blocks.
NI ACTORS static bool InWater(const Actor* self) {
    return level::Blocked(static_cast<u16>(ActorTX(self) + kPlayerBox.collisionInsetX + kPlayerBox.collisionShape.x / 2),
                          static_cast<u16>(ActorPY(self) + kPlayerBox.collisionInsetY + kPlayerBox.collisionShape.y / 2),
                          {1, 1}, kHitWater);
}

// A swim stroke: down + A hops, up + A leaps.
AI static i8 SwimStroke(const u8 port) {
    const u8 v = static_cast<u8>(port & (input::UP | input::DOWN));
    return v == input::UP ? SwimLeap() : (v == input::DOWN ? SwimHop() : SwimKick());
}

// cells: the player's, now. Noclip ignores hurt too.
AI static bool Hurt() {
#ifndef NDEBUG
    if (debugNoclip) return false;
#endif
    return CellsHit(kHitHurt);
}

// Every frame's end: edge push, coins, animation.
NI ACTORS static void PlayerSettle(Player* p, const bool grounded) {
    Actor* self = &p->actor;
    profile_begin(PlayerCoins);
    PlayerCells(self);
    const u16 wx = self->worldSpace.x;
    if (EdgePush(p)) playerDied = true;
    if (self->worldSpace.x != wx) PlayerCells(self);   // pushed out: new cells
    if (Hurt()) playerDied = true;   // hurt kills, for now
    CollectCoinsFor(p == &player1 ? 0 : 1);

    profile_end(PlayerCoins);
    profile_begin(PlayerAnimation);
    demo::actor::NextFrame(self, grounded);
    self->Update();
    profile_end(PlayerAnimation);
}

ACTORS void Player::Update() {
    Actor* self = &actor;

    profile_begin(PlayerCamera);
    if (this != &player1) PlayerFollowCamera(this);

    const u16 tx  = ActorTX(self);
    profile_end(PlayerCamera);
    profile_begin(PlayerPhysics);
    const bool blockedBelow = EntersSolidRow(tx, ActorPY(self), 1);
    // Rising, a foot over a ledge's corner (head slack) must not land us on it.
    bool grounded = blockedBelow && self->moveForce.y >= 0;

    const u8   port     = PlayerPort(this);
    const u8   lastPort = PlayerLastPort(this);
    if (self->actorState == Actor::Climbing) {
        Climb(this, port, lastPort, tx, blockedBelow);
        profile_end(PlayerPhysics);
        PlayerSettle(this, true);
        return;
    }
    const bool left     = port & input::LEFT;
    const bool right    = port & input::RIGHT;
    const i8   dir      = (right && !left) ? 1 : ((left && !right) ? -1 : 0);
    const bool swimming = InWater(self);
    const bool footing  = grounded || swimming;   // water drags like the ground

    // Facing turns only on footing, and not on the jump frame (SMB1 fast accel).
    const bool jumping = (CanJump(grounded) || swimming) && (port & ~lastPort & input::A);
    if (!jumping && TryGrab(this, port, lastPort, tx, grounded)) {
        profile_end(PlayerPhysics);
        PlayerSettle(this, true);
        return;
    }
    if (footing && !jumping && dir != 0) self->horizontalFacingDir = dir < 0;

    const i8 vx0 = self->moveForce.x;
    i8       vx  = vx0;

    if ((port & input::B) && grounded && !swimming && dir != 0 && (vx == 0 || (vx > 0) == (dir > 0)))
        runTimer = RunRetain();
    else if (runTimer)
        runTimer--;
    const i8 maxSpeed = runTimer ? MaxRun() : MaxWalk();

    if (dir != 0) {
        const auto dirForce = [dir](i16 k) -> i16 { return dir > 0 ? k : static_cast<i16>(-k); };
        const bool sameDir = vx == 0 || (vx > 0) == (dir > 0);
        if (!sameDir)
            xForce += dirForce(footing ? Skid() : AirTurn());
        else if (Abs(vx) < maxSpeed) {
            i16 accel = footing ? (runTimer ? RunAccel() : WalkAccel()) : AirAccel();
            // Accelerating away from where we face doubles it: SMB1's fast accel.
            if (self->horizontalFacingDir != (dir < 0)) accel = static_cast<i16>(accel * 2);
            xForce += dirForce(accel);
        }
        else if (Abs(vx) > maxSpeed && footing)
            xForce += dir > 0 ? -Friction() : Friction();
    } else if (footing && vx != 0) {
        xForce += vx > 0 ? -Friction() : Friction();
    }

    while (xForce >= 256)  { xForce -= 256; if (vx < MaxRun())  vx++; }
    while (xForce <= -256) { xForce += 256; if (vx > -MaxRun()) vx--; }

    if (dir == 0 && footing && vx0 != 0 && (vx0 > 0) != (vx > 0)) {
        vx = 0;
        xForce = 0;
    }
    self->moveForce.x = vx;

    if (jumping) {
        self->moveForce.y = static_cast<i8>(-(swimming ? SwimStroke(port)
                                            : (Abs(vx) > MaxWalk() ? RunJumpInit() : JumpInit())));
        yForce = 0;
        grounded = false;
#ifdef TARGET_NES   // NES-only effect for now: off-NES tables have no jump sample yet
        ui::impl::PostSfx(sfx::jump);
#endif
    }
    if (grounded) {
        self->moveForce.y = 0;
        yForce = 0;
    }

    const bool rising = self->moveForce.y < 0;
    yForce += swimming ? SwimGravity() : (rising && (port & input::A)) ? RiseGravity() : FallGravity();
    i8 vy = self->moveForce.y;
    {
        const i8 ticks = static_cast<i8>(static_cast<u16>(yForce) >> 8);
        yForce &= 0xFF;
        const i8 newVy  = static_cast<i8>(static_cast<i16>(vy) + ticks);
        const i8 maxVy  = swimming ? SwimMaxFall() : MaxFall();   // a dive stops dead at the surface
        vy = newVy > maxVy ? maxVy : newVy;
    }
    self->moveForce.y = vy;

    // The ring's spare row: above while grounded (a jump launches fast), below
    // once falling, or once the rise left (A held: vy^2/16 px) cannot reach the row above.
    if (this == &player1) {
        // Grounded vy reads +gravity, so grounded is tested first. Rise: v(v+1)/16 px,
        // from a table: margin <= 15, so any v >= 16 already reaches the row above.
        static constexpr u8 kRisePx[16] = { 0, 0, 0, 0, 1, 1, 2, 3, 4, 5, 6, 8, 9, 11, 13, 15 };
        const u8 margin = static_cast<u8>(cameraY & 15);   // view top's depth into its row
        const u8 v      = static_cast<u8>(-vy);
        // The table is land gravity's: in water, any rise wants the row above.
        ringSpareBelow = !grounded && (vy >= 0 || (!swimming && v < 16 && kRisePx[v] < margin));
    }

    profile_end(PlayerPhysics);
    profile_begin(PlayerMovement);
    ProcessMovement(this, self->moveForce, tx, blockedBelow);

    profile_end(PlayerMovement);
    PlayerSettle(this, grounded && !swimming);   // swimming: always the jump frame
}

COLD void Player::Start() {
    actor.actorType = Actor::eActorType::Player;
    actor.gravity   = 0;
    actor.moveForce = vec2<i8>{0, 0};
    xForce   = 0;
    yForce   = 0;
    runTimer = 0;
    actor.actorState = Actor::Normal;
    actor.Start();
}

// World py with the wrap band read as above the top; a void-out keeps it below.
NI ACTORS static i16 SignedPY(const Actor* self) {
    const i16 py = static_cast<i16>(ActorPY(self));
    return py >= static_cast<i16>(VoidPx()) && !playerDied ? static_cast<i16>(py - kWorldYPx) : py;
}

#ifdef PLAYER2_SUPPORTED
// Player 2 out of the playfield this long (3s) counts as a death: the level restarts.
constexpr u8 kLostFramesBase  = 3 * 60;
constexpr u8 kLostFramesPAL   { PalFrames(kLostFramesBase) };
constexpr u8 kLostFrames30FPS { Fps30Frames(kLostFramesBase) };
constexpr u8 kLostFrames25FPS { Fps30Frames(kLostFramesPAL) };
AI static constexpr u8 LostFrames() { return ByRegion(kLostFramesBase, kLostFramesPAL, kLostFrames30FPS, kLostFrames25FPS); }
static u8 p2LostFrames;

// Whether the actor's collision box is wholly above or below the playfield.
ACTORS static bool OutOfView(const Actor* self) {
    const i16 top = static_cast<i16>(SignedPY(self) + kPlayerBox.collisionInsetY - kHudPx - static_cast<i16>(cameraY));
    return top + kPlayerBox.collisionShape.y <= 0 || top >= static_cast<i16>(PlayfieldPx());
}
#endif

// World Y keeps the HUD band above the level; the screen does only where the HUD sits over the playfield.
NI ACTORS static oam::oam_t ScreenY(const Actor* self) {
    const i16 y = static_cast<i16>(SignedPY(self) - static_cast<i16>(cameraY) - static_cast<i16>(kHudPx - kPlayfieldTop));
    return y < 0 || y >= static_cast<i16>(kPlayfieldTop + PlayfieldPx())
         ? ParkedSpriteY() : static_cast<oam::oam_t>(y);
}

// The camera Y that centres player 1 in the playfield, as far as the level allows.
ACTORS static u16 CameraYTarget() {
    const i16 top = SignedPY(&player1.actor) - static_cast<i16>(kHudPx);
    const i16 cy  = static_cast<i16>(top + 8 - static_cast<i16>(PlayfieldPx() >> 1));
    const i16 max = static_cast<i16>(MaxCameraY());
    return static_cast<u16>(cy < 0 ? 0 : (cy > max ? max : cy));
}

// The camera X that puts level x at ShiftX's scroll point, as far as the level allows.
COLD static u16 CameraXFor(const u16 x) {
    cexpr(PNES_FIXED_VIEWPORT) u16 centre = static_cast<u16>(video::viewport_px() >> 1);   // ShiftX's scroll point
    const u16 cam = x > centre ? static_cast<u16>(x - centre) : 0;
    return cam > maxCameraX ? maxCameraX : cam;
}

// Keeps player 1 centred in the playfield once the level allows it.
NI ACTORS static void UpdateCameraY() {
    cameraY = CameraYTarget();

    player1.actor.screen.y = ScreenY(&player1.actor);
#ifdef PLAYER2_SUPPORTED
    if (multiplayer) player2.actor.screen.y = ScreenY(&player2.actor);
#endif
}

// Placement and the intro ease live in COLD, ACTORS being full; they reach
// ACTORS-only helpers through these (and ScreensInActors), never directly.
NI ACTORS static void PlacedInActors() {
#ifdef PLAYER2_SUPPORTED
    PlayerFollowCamera(&player2);   // its screen x; pulled on-screen if the spawns are far apart
    p2LostFrames = 0;
#endif
    UpdateCameraY();
}

// Players to the level's spawns; the camera centres on player 1 as far as the level allows.
NI COLD void PlacePlayers() {
    coins = 0;   // title draws the HUD's 00
    const u16 x      = levelSpawn[0].x;
    const u16 cam    = CameraXFor(x);
    cameraX = cam;

    cexpr(PNES_FIXED_VIEWPORT) u16 maxSx = static_cast<u16>(video::viewport_px() - 16);
    const u16 sx    = static_cast<u16>(x - cam);
    player1.actor.screen.x     = static_cast<oam::oam_t>(sx < maxSx ? sx : maxSx);
    player1.actor.worldSpace.x = static_cast<u16>((cam + player1.actor.screen.x) << 3);
    player1.actor.worldSpace.y = static_cast<u16>((levelSpawn[0].y + kHudPx) << 3);
#ifdef PLAYER2_SUPPORTED
    player2.actor.worldSpace.x = static_cast<u16>(levelSpawn[1].x << 3);
    player2.actor.worldSpace.y = static_cast<u16>((levelSpawn[1].y + kHudPx) << 3);
#endif
    mmc3::CallInBlock<actor_tag>(PlacedInActors);
}

ACTORS void UpdateActors() {
#ifdef TARGET_NES
    if (introEase) {   // warm entry: play holds while the camera settles
        InColdBank(EaseCamera);
        return;
    }
#endif
    coinTaken = false;
    player1.Update();
#ifdef PLAYER2_SUPPORTED
    if (multiplayer) {
        player2.Update();
    }
#endif
    UpdateCameraY();
#ifdef PLAYER2_SUPPORTED
    if (multiplayer) {   // after the camera: this frame's view
        p2LostFrames = OutOfView(&player2.actor) ? static_cast<u8>(p2LostFrames + 1) : 0;
        if (p2LostFrames >= LostFrames()) playerDied = true;
    }
#endif
}

#ifdef TARGET_NES
NI ACTORS static void ScreensInActors() {
    player1.actor.screen.y = ScreenY(&player1.actor);
#ifdef PLAYER2_SUPPORTED
    PlayerFollowCamera(&player2);
    player2.actor.screen.y = ScreenY(&player2.actor);
#endif
}

// Moves the camera, the players' world places kept: their screen places follow.
NI COLD void SetCamera(const u16 x, const u16 y) {
    cameraX = x;
    cameraY = y;
    cexpr(PNES_FIXED_VIEWPORT) i16 maxSx = static_cast<i16>(video::viewport_px() - 16);
    const i16 sx = static_cast<i16>((player1.actor.worldSpace.x >> 3) - x);
    player1.actor.screen.x = static_cast<oam::oam_t>(sx < 0 ? 0 : (sx > maxSx ? maxSx : sx));
    mmc3::CallInBlock<actor_tag>(ScreensInActors);
}

// The title's preview: the spawns, the camera on a metatile pair and a row,
// which UL holds whole. Play eases it onto player 1 (EaseCamera).
NI COLD void PreviewPlacePlayers() {
    PlacePlayers();
    SetCamera(static_cast<u16>(cameraX & ~31u), static_cast<u16>(cameraY & ~15u));
}

// Warm entry: the camera starts where the title framed it and glides onto player 1.
bool introEase;
constexpr u8 kEaseStep = 2;   // px a frame, each axis

AI static u16 Toward(const u16 v, const u16 to) {
    if (v < to) return to - v > kEaseStep ? static_cast<u16>(v + kEaseStep) : to;
    return v - to > kEaseStep ? static_cast<u16>(v - kEaseStep) : to;
}

NI COLD void EaseCamera() {
    const u16 tx = CameraXFor(player1.actor.worldSpace.x >> 3);
    const u16 ty = mmc3::CallInBlock<actor_tag>(CameraYTarget);
    SetCamera(Toward(cameraX, tx), Toward(cameraY, ty));
    introEase = cameraX != tx || cameraY != ty;
}
#endif

}   // namespace demo::level
