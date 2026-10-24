#include "player.hpp"

#include "world.hpp"

#include <algorithm>
#include <cmath>

void updateMovement(Player& p, int dirC, int dirR, float dt,
                    float halfW, float drawH, float speedFactor,
                    const std::function<bool(float, float, float, float)>&
                        blocked,
                    bool useRoomWalls) {
    if (dirC == 0 && dirR == 0) return;

    const float step = MOVE_SPEED * speedFactor * dt;
    // FIX: collision box = exactly the drawn sprite rect. The sprite
    // origin sits at the content TOP-centre, so the box runs
    // [x±halfW] × [y, y+drawH]. The old margin (SPRITE_PX*0.4)
    // described the pre-fix 72×72 stretched box and let the visible
    // sprite clip into walls.
    const float topY = p.y;
    const float botY = p.y + drawH;

    if (dirC != 0) {
        const float nx    = p.x + dirC * step;
        const float testX = (dirC > 0) ? nx + halfW : nx - halfW;
        const bool roomWall = useRoomWalls &&
            (isWallAt(testX, topY) || isWallAt(testX, botY));
        if (!roomWall &&
            !(blocked && blocked(nx - halfW, topY, nx + halfW, botY)))
            p.x = nx;
    }
    if (dirR != 0) {
        const float ny    = p.y + dirR * step;
        const float testY = (dirR > 0) ? ny + drawH : ny;
        const bool roomWallY = useRoomWalls &&
            (isWallAt(p.x - halfW, testY) || isWallAt(p.x + halfW, testY));
        if (!roomWallY &&
            !(blocked && blocked(p.x - halfW, ny, p.x + halfW, ny + drawH)))
            p.y = ny;
    }

    p.x = std::clamp(p.x, 0.f, WORLD_PX - 0.01f);
    p.y = std::clamp(p.y, 0.f, WORLD_PX - 0.01f);
}

void updateAnimation(Player& p, float dt) {
    // FIX: this originally ran in the DRAW block, gated only by
    // player.moving — not by game state — so the walk cycle kept advancing
    // every frame behind the pause overlay ("frozen" game that animated).
    // It now runs only from the state==Game update, so Pause truly freezes.
    if (p.moving) {
        if (p.lastDirC > 0)       p.dir = Dir::Right;
        else if (p.lastDirC < 0)  p.dir = Dir::Left;
        else if (p.lastDirR > 0)  p.dir = Dir::Down;
        else if (p.lastDirR < 0)  p.dir = Dir::Up;

        p.animTimer += dt;
        if (p.animTimer >= FRAME_DURATION) {
            p.animTimer -= FRAME_DURATION;
            p.stepToggle = !p.stepToggle;
            p.frame = p.stepToggle ? Frame::StepLeft : Frame::StepRight;
        }
    } else {
        p.frame = Frame::Idle;
        p.animTimer = 0.f;
    }
}
