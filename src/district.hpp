#pragma once

#include <SFML/Graphics/Color.hpp>

// ── Districts / 区域 ────────────────────────────────────────────────
// The 25×25 rooms are grouped into 5×5 super-blocks of 5×5 rooms each.
// Every super-block is one district: a named place with its own identity,
// used by the floor colour, the HUD area banner AND (via `tag`) gameplay:
//   Safe    — rest and regenerate health while you stand there
//   Hazard  — sprint exhaustion ×2, but rooms hold extra loot
//   Normal  — no modifier
enum class DistrictTag { Normal, Safe, Hazard };

struct District {
    const char* nameZh;
    const char* nameEn;
    DistrictTag tag = DistrictTag::Normal;
};

// Block coords 0..4 (out-of-range values are clamped).
const District& district(int blockRow, int blockCol);

// Floor colour of that district's 5×5-room super-block.
sf::Color districtFloorColor(int blockRow, int blockCol);

// Convenience: district under a room coordinate (0..24).
inline const District& districtAtRoom(int roomRow, int roomCol) {
    return district(roomRow / 5, roomCol / 5);
}
