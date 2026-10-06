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

// ── Loot flavour (which weight table generateGroundItems rolls from) ──
// A district's IDENTITY, not a modifier: the tag answers "what does
// standing here do to you" (heal / sprint cost / spawns), the flavour
// answers "what kind of junk was left behind". The design table lives WITH
// the 25 rows in district.cpp (one explicit field per row — the designer
// edits name/tag/flavour in the same glance); items.cpp only owns the
// per-flavour weight tables.
//   General    — the legacy 4-item table, bit-for-bit (food/water/meds);
//                also the catch-all fallback
//   Industrial — factories / mines / rails / docks: metal parts, planks
//   Mall       — shops & streets: cloth, food, drink
//   Shelter    — the havens: water, food, alcohol (bandage stock); the Safe
//                tag's "never a medkit" override still applies on top
//   Wild       — wasteland/ruin salvage: planks, cloth, alcohol, scrap
enum class LootFlavor { General, Industrial, Mall, Shelter, Wild };

struct District {
    const char* nameZh;
    const char* nameEn;
    DistrictTag tag = DistrictTag::Normal;
    LootFlavor  flavor = LootFlavor::General; // loot table selector (see above)
};

// Block coords 0..4 (out-of-range values are clamped).
const District& district(int blockRow, int blockCol);

// Floor colour of that district's 5×5-room super-block.
sf::Color districtFloorColor(int blockRow, int blockCol);

// Convenience: district under a room coordinate (0..24).
inline const District& districtAtRoom(int roomRow, int roomCol) {
    return district(roomRow / 5, roomCol / 5);
}
