#pragma once
#include "../../actor.hpp"
#include "../../types.hpp"

// Player state: position, velocity and the animation it drives.
#if !defined(TARGET_GBA) && !defined(TARGET_NDS) && !defined(TARGET_CTR)
#  define PLAYER2_SUPPORTED
#endif

namespace demo::level {



// NTSC values; PAL, 30fps and 25fps derive from them by unit.
constexpr i8  kMaxWalkBase      = 12;    // 1.5 px/frame
constexpr i8  kMaxWalkPAL       { PalSpeed(kMaxWalkBase) };
constexpr i8  kMaxWalk30FPS     { Fps30Speed(kMaxWalkBase) };
constexpr i8  kMaxWalk25FPS     { Fps30Speed(kMaxWalkPAL) };
constexpr i8  kMaxRunBase       = 20;    // 2.5 px/frame
constexpr i8  kMaxRunPAL        { PalSpeed(kMaxRunBase) };
constexpr i8  kMaxRun30FPS      { Fps30Speed(kMaxRunBase) };
constexpr i8  kMaxRun25FPS      { Fps30Speed(kMaxRunPAL) };
constexpr i16 kWalkAccelBase    = 76;
constexpr i16 kWalkAccelPAL     { PalAccel(kWalkAccelBase) };
constexpr i16 kWalkAccel30FPS   { Fps30Accel(kWalkAccelBase) };
constexpr i16 kWalkAccel25FPS   { Fps30Accel(kWalkAccelPAL) };
constexpr i16 kRunAccelBase     = 112;
constexpr i16 kRunAccelPAL      { PalAccel(kRunAccelBase) };
constexpr i16 kRunAccel30FPS    { Fps30Accel(kRunAccelBase) };
constexpr i16 kRunAccel25FPS    { Fps30Accel(kRunAccelPAL) };
constexpr i16 kFrictionBase     = 84;    // coast-down when grounded with no input
constexpr i16 kFrictionPAL      { PalAccel(kFrictionBase) };
constexpr i16 kFriction30FPS    { Fps30Accel(kFrictionBase) };
constexpr i16 kFriction25FPS    { Fps30Accel(kFrictionPAL) };
constexpr i16 kSkidBase         = 250;   // turnaround deceleration when grounded
constexpr i16 kSkidPAL          { PalAccel(kSkidBase) };
constexpr i16 kSkid30FPS        { Fps30Accel(kSkidBase) };
constexpr i16 kSkid25FPS        { Fps30Accel(kSkidPAL) };
constexpr i16 kAirTurnBase      = 171;   // turnaround deceleration when airborne
constexpr i16 kAirTurnPAL       { PalAccel(kAirTurnBase) };
constexpr i16 kAirTurn30FPS     { Fps30Accel(kAirTurnBase) };
constexpr i16 kAirTurn25FPS     { Fps30Accel(kAirTurnPAL) };
constexpr i16 kAirAccelBase     = 76;    // limited control while airborne, no friction
constexpr i16 kAirAccelPAL      { PalAccel(kAirAccelBase) };
constexpr i16 kAirAccel30FPS    { Fps30Accel(kAirAccelBase) };
constexpr i16 kAirAccel25FPS    { Fps30Accel(kAirAccelPAL) };
constexpr u8  kRunRetainBase    = 10;    // frame-count duration, not a rate
constexpr u8  kRunRetainPAL     { PalFrames(kRunRetainBase) };
constexpr u8  kRunRetain30FPS   { Fps30Frames(kRunRetainBase) };
constexpr u8  kRunRetain25FPS   { Fps30Frames(kRunRetainPAL) };

constexpr i8  kClimbSpeedBase   = 11;    // 1.375 px/frame up or down a climbable
constexpr i8  kClimbSpeedPAL    { PalSpeed(kClimbSpeedBase) };
constexpr i8  kClimbSpeed30FPS  { Fps30Speed(kClimbSpeedBase) };
constexpr i8  kClimbSpeed25FPS  { Fps30Speed(kClimbSpeedPAL) };

constexpr u8  kClimbLetGoBase   = 14;    // frames held outward at a climbable's edge to let go
constexpr u8  kClimbLetGoPAL    { PalFrames(kClimbLetGoBase) };
constexpr u8  kClimbLetGo30FPS  { Fps30Frames(kClimbLetGoBase) };
constexpr u8  kClimbLetGo25FPS  { Fps30Frames(kClimbLetGoPAL) };

constexpr i8  kSwimKickBase     = 14;    // A in water
constexpr i8  kSwimKickPAL      { PalSpeed(kSwimKickBase) };
constexpr i8  kSwimKick30FPS    { Fps30Speed(kSwimKickBase) };
constexpr i8  kSwimKick25FPS    { Fps30Speed(kSwimKickPAL) };
constexpr i8  kSwimHopBase      = 8;     // down + A in water: a tiny hop
constexpr i8  kSwimHopPAL       { PalSpeed(kSwimHopBase) };
constexpr i8  kSwimHop30FPS     { Fps30Speed(kSwimHopBase) };
constexpr i8  kSwimHop25FPS     { Fps30Speed(kSwimHopPAL) };
constexpr i8  kSwimLeapBase     = 32;    // up + A in water: a big leap, enough to clear a bank
constexpr i8  kSwimLeapPAL      { PalSpeed(kSwimLeapBase) };
constexpr i8  kSwimLeap30FPS    { Fps30Speed(kSwimLeapBase) };
constexpr i8  kSwimLeap25FPS    { Fps30Speed(kSwimLeapPAL) };
constexpr i16 kSwimGravityBase  = 48;    // very light, rising or sinking
constexpr i16 kSwimGravityPAL   { PalAccel(kSwimGravityBase) };
constexpr i16 kSwimGravity30FPS { Fps30Accel(kSwimGravityBase) };
constexpr i16 kSwimGravity25FPS { Fps30Accel(kSwimGravityPAL) };
constexpr i8  kSwimMaxFallBase  = 10;    // 1.25 px/frame sinking
constexpr i8  kSwimMaxFallPAL   { PalSpeed(kSwimMaxFallBase) };
constexpr i8  kSwimMaxFall30FPS { Fps30Speed(kSwimMaxFallBase) };
constexpr i8  kSwimMaxFall25FPS { Fps30Speed(kSwimMaxFallPAL) };

constexpr i8  kJumpInitBase     = 33;    // launch speed off the ground
constexpr i8  kJumpInitPAL      { PalSpeed(kJumpInitBase) };
constexpr i8  kJumpInit30FPS    { Fps30Speed(kJumpInitBase) };
constexpr i8  kJumpInit25FPS    { Fps30Speed(kJumpInitPAL) };
constexpr i8  kRunJumpInitBase  = 37;    // taller launch at running speed
constexpr i8  kRunJumpInitPAL   { PalSpeed(kRunJumpInitBase) };
constexpr i8  kRunJumpInit30FPS { Fps30Speed(kRunJumpInitBase) };
constexpr i8  kRunJumpInit25FPS { Fps30Speed(kRunJumpInitPAL) };
constexpr i16 kRiseGravityBase  = 256;   // ascending with A held -> floaty
constexpr i16 kRiseGravityPAL   { PalAccel(kRiseGravityBase) };
constexpr i16 kRiseGravity30FPS { Fps30Accel(kRiseGravityBase) };
constexpr i16 kRiseGravity25FPS { Fps30Accel(kRiseGravityPAL) };
constexpr i16 kFallGravityBase  = 581;   // descending or A released -> heavier
constexpr i16 kFallGravityPAL   { PalAccel(kFallGravityBase) };
constexpr i16 kFallGravity30FPS { Fps30Accel(kFallGravityBase) };
constexpr i16 kFallGravity25FPS { Fps30Accel(kFallGravityPAL) };
constexpr i8  kMaxFallBase      = 36;    // 4.5 px/frame terminal
constexpr i8  kMaxFallPAL       { PalSpeed(kMaxFallBase) };
constexpr i8  kMaxFall30FPS     { Fps30Speed(kMaxFallBase) };
constexpr i8  kMaxFall25FPS     { Fps30Speed(kMaxFallPAL) };

AI constexpr i8  MaxWalk()     { return ByRegion(kMaxWalkBase, kMaxWalkPAL, kMaxWalk30FPS, kMaxWalk25FPS); }
AI constexpr i8  MaxRun()      { return ByRegion(kMaxRunBase, kMaxRunPAL, kMaxRun30FPS, kMaxRun25FPS); }
AI constexpr i16 WalkAccel()   { return ByRegion(kWalkAccelBase, kWalkAccelPAL, kWalkAccel30FPS, kWalkAccel25FPS); }
AI constexpr i16 RunAccel()    { return ByRegion(kRunAccelBase, kRunAccelPAL, kRunAccel30FPS, kRunAccel25FPS); }
AI constexpr i16 Friction()    { return ByRegion(kFrictionBase, kFrictionPAL, kFriction30FPS, kFriction25FPS); }
AI constexpr i16 Skid()        { return ByRegion(kSkidBase, kSkidPAL, kSkid30FPS, kSkid25FPS); }
AI constexpr i16 AirTurn()     { return ByRegion(kAirTurnBase, kAirTurnPAL, kAirTurn30FPS, kAirTurn25FPS); }
AI constexpr i16 AirAccel()    { return ByRegion(kAirAccelBase, kAirAccelPAL, kAirAccel30FPS, kAirAccel25FPS); }
AI constexpr u8  RunRetain()   { return ByRegion(kRunRetainBase, kRunRetainPAL, kRunRetain30FPS, kRunRetain25FPS); }
AI constexpr i8  ClimbSpeed()  { return ByRegion(kClimbSpeedBase, kClimbSpeedPAL, kClimbSpeed30FPS, kClimbSpeed25FPS); }
AI constexpr u8  ClimbLetGo()  { return ByRegion(kClimbLetGoBase, kClimbLetGoPAL, kClimbLetGo30FPS, kClimbLetGo25FPS); }
AI constexpr i8  SwimKick()    { return ByRegion(kSwimKickBase, kSwimKickPAL, kSwimKick30FPS, kSwimKick25FPS); }
AI constexpr i8  SwimHop()     { return ByRegion(kSwimHopBase, kSwimHopPAL, kSwimHop30FPS, kSwimHop25FPS); }
AI constexpr i8  SwimLeap()    { return ByRegion(kSwimLeapBase, kSwimLeapPAL, kSwimLeap30FPS, kSwimLeap25FPS); }
AI constexpr i16 SwimGravity() { return ByRegion(kSwimGravityBase, kSwimGravityPAL, kSwimGravity30FPS, kSwimGravity25FPS); }
AI constexpr i8  SwimMaxFall() { return ByRegion(kSwimMaxFallBase, kSwimMaxFallPAL, kSwimMaxFall30FPS, kSwimMaxFall25FPS); }
AI constexpr i8  JumpInit()    { return ByRegion(kJumpInitBase, kJumpInitPAL, kJumpInit30FPS, kJumpInit25FPS); }
AI constexpr i8  RunJumpInit() { return ByRegion(kRunJumpInitBase, kRunJumpInitPAL, kRunJumpInit30FPS, kRunJumpInit25FPS); }
AI constexpr i16 RiseGravity() { return ByRegion(kRiseGravityBase, kRiseGravityPAL, kRiseGravity30FPS, kRiseGravity25FPS); }
AI constexpr i16 FallGravity() { return ByRegion(kFallGravityBase, kFallGravityPAL, kFallGravity30FPS, kFallGravity25FPS); }
AI constexpr i8  MaxFall()     { return ByRegion(kMaxFallBase, kMaxFallPAL, kMaxFall30FPS, kMaxFall25FPS); }


#ifndef NDEBUG
inline bool debugAirJump;   // the pause menu's TOGGLE AIR JUMP: A jumps from anywhere
inline bool debugNoclip;     // the pause menu's TOGGLE NOCLIP: tiles never block the player
#endif

struct Player {
    Actor actor;
    i16 xForce;    // horizontal acceleration remainder (1/256-subpixel/frame)
    i16 yForce;    // gravity remainder (1/256-subpixel/frame)
    u8  runTimer;
    u8  climbHold;   // frames held outward at a climbable's edge
    void Start();
    void Update();
};

}   // namespace demo::level
