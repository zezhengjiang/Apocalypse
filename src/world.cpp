#include "world.hpp"

#include "config.hpp"
#include "district.hpp"
#include "player.hpp"

#include <algorithm>
#include <cmath>

bool isWallAt(float px, float py) {
    if (px < 0.f || py < 0.f || px >= WORLD_PX || py >= WORLD_PX)
        return true;

    int rc = static_cast<int>(std::floor(px / ROOM_PX));
    int rr = static_cast<int>(std::floor(py / ROOM_PX));
    float lx = px - static_cast<float>(rc) * ROOM_PX;
    float ly = py - static_cast<float>(rr) * ROOM_PX;

    // Horizontal span of the top/bottom door gap (320..480).
    float d0 = (ROOM_PX - DOOR_WIDTH) * 0.5f;
    float d1 = d0 + DOOR_WIDTH;
    bool doorX = (lx >= d0 && lx <= d1);
    bool doorY = (ly >= d0 && ly <= d1);

    if (ly < WALL_THICK             && !(rr > 0             && doorX)) return true;
    if (ly >= ROOM_PX - WALL_THICK  && !(rr < ROOMS_N - 1  && doorX)) return true;
    if (lx < WALL_THICK             && !(rc > 0             && doorY)) return true;
    if (lx >= ROOM_PX - WALL_THICK  && !(rc < ROOMS_N - 1  && doorY)) return true;
    return false;
}

sf::Color roomFloorColor(int br, int bc) {
    if (br < 0 || br >= ROOMS_N || bc < 0 || bc >= ROOMS_N)
        return sf::Color(30, 30, 30);
    // One colour per 5×5-room super-block; the palette lives with the
    // district table so name and colour can never drift apart.
    return districtFloorColor(br / 5, bc / 5);
}

void updateCameraTarget(Camera& cam, const Player& p) {
    int rc = static_cast<int>(std::floor(p.x / ROOM_PX));
    int rr = static_cast<int>(std::floor(p.y / ROOM_PX));
    rc = std::clamp(rc, 0, ROOMS_N - 1); // world = 25×25 rooms
    rr = std::clamp(rr, 0, ROOMS_N - 1);
    cam.tx = (rc + 0.5f) * ROOM_PX;
    cam.ty = (rr + 0.5f) * ROOM_PX;
}
