#pragma once

#include <SFML/Graphics/Color.hpp>

struct Player;

// ── Camera ─────────────────────────────────────────────────────────
// Target always snaps to the centre of the room the player stands in;
// cx/cy lerp towards tx/ty.
struct Camera {
    float cx = 0.f;
    float cy = 0.f;
    float tx = 0.f;
    float ty = 0.f;
};

// Room-border collision: every room has a WALL_THICK rim, interrupted by
// a centred DOOR_WIDTH gap on each side that has a neighbouring room.
// Room interiors are fully walkable; outside the world is solid.
bool isWallAt(float px, float py);

// Floor colour of the 5×5-room super-block (district) containing this room.
sf::Color roomFloorColor(int br, int bc);

// Lock the camera target onto the centre of the player's current room.
void updateCameraTarget(Camera& cam, const Player& p);
