#pragma once

#include "config.hpp"

#include <functional>

// ── Player ─────────────────────────────────────────────────────────
struct Player {
    float x = 12.5f * ROOM_PX; // map centre: room (12,12)
    float y = 12.5f * ROOM_PX;
    bool  moving = false;
    int   lastDirC = 0;
    int   lastDirR = 1; // default facing down

    // Animation state
    Dir   dir       = Dir::Down;
    Frame frame     = Frame::Idle;
    float animTimer = 0.f;
    bool  stepToggle = false; // alternates between StepLeft/StepRight
};

// Apply one frame of input-driven movement with room-border collision.
// dirC/dirR are axis inputs (-1/0/+1); the caller guarantees at most one
// axis is honoured. The collision box equals the drawn sprite rect:
// [x ± halfW] × [y, y + drawH] (sprite origin = content top-centre).
// speedFactor scales MOVE_SPEED: 1.f = walk, MC_SPRINT_FACTOR (1.3) =
// Minecraft sprint. The caller decides whether sprint is allowed
// (survival gate: canSprint()), not updateMovement itself.
// `blocked(l, t, r, b)` is consulted AFTER the wall test passes, for things
// that are solid but are not walls: chests, survivors. It receives the box the
// player WOULD occupy on that axis ([l,r] x [t,b]) and returns true to refuse
// the move. Empty = no entity collision (the old behaviour, and what the
// collision harness relies on).
// `useRoomWalls` false turns OFF the procedural room-grid walls: an interior
// is its own map and supplies its walls through `blocked` instead (otherwise
// the room grid would put invisible walls across the inside of a building).
void updateMovement(Player& p, int dirC, int dirR, float dt,
                    float halfW, float drawH, float speedFactor = 1.f,
                    const std::function<bool(float, float, float, float)>&
                        blocked = {},
                    bool useRoomWalls = true);

// Advance the walk cycle while moving, snap back to idle when stopped.
// Callers must gate this on GameState::Game — otherwise the paused frame
// keeps animating behind the pause overlay.
void updateAnimation(Player& p, float dt);
