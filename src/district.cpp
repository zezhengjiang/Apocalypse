#include "district.hpp"

#include <algorithm>

namespace {

// 5 muted earth tones — one per (blockRow + blockCol) % 5 stripe.
// Kept dark: the sprites and the HUD must stay the brightest thing on screen.
constexpr sf::Color kPalette[5] = {
    sf::Color(48, 44, 38),   // 0 ash / 灰烬
    sf::Color(92, 58, 42),   // 1 rust / 锈红
    sf::Color(78, 72, 56),   // 2 dust / 尘土
    sf::Color(104, 76, 40),  // 3 dirt / 泥褐
    sf::Color(58, 66, 48),   // 4 mold / 苔霉
};

// The 25 districts, indexed [blockRow][blockCol]. Row 0 = north.
// Tags: 4 Safe (spawn 避难中心, 荒废农田, 霓虹夜市, 末日圣所) and
// 4 Hazard (灰烬墓园, 疫病隔离带, 焚烧坑, 黑水河岸) — the rest Normal.
// Note 避难中心(2,2) borders 焚烧坑(2,3): the shelter always has danger
// next door, and the starting district (spawn = 12,12) is a Safe one.
//
// ── The rows ARE the loot-flavour table (items: step B) ───────────────────
// (tag, flavor) — the flavour picks WHICH weight table a room's items roll
// for (items.cpp); the tag keeps every job it had: Safe heals / no zombies
// / never drops a medkit, Hazard +1 item. General = the legacy 35/30/25/10
// table, bit-for-bit the old roll — "districts that didn't change keep their
// exact loot" is visible right here. One explicit field per row on purpose:
// a new district must think about its junk.
constexpr District kDistricts[5][5] = {
    { // ── north ──
        {"灰烬墓园",     "Ashen Cemetery",   DistrictTag::Hazard, LootFlavor::General},
        {"锈铁工厂",     "Rustworks",        DistrictTag::Normal, LootFlavor::Industrial},
        {"尘暴荒原",     "Dustplain",        DistrictTag::Normal, LootFlavor::Wild},
        {"枯泥沼泽",     "Deadmire",         DistrictTag::Normal, LootFlavor::Wild},
        {"苔侵林地",     "Moldwood",         DistrictTag::Normal, LootFlavor::Wild},
    },
    { // ── upper middle ──
        {"断壁街区",     "Ruinblock",        DistrictTag::Normal, LootFlavor::Mall},
        {"塌方矿区",     "Caved Mines",      DistrictTag::Normal, LootFlavor::Industrial},
        {"干涸水库",     "Dry Reservoir",    DistrictTag::Normal, LootFlavor::Wild},
        {"旧城环路",     "Old Ring Road",    DistrictTag::Normal, LootFlavor::Mall},
        {"疫病隔离带",   "Quarantine Zone",  DistrictTag::Hazard, LootFlavor::General},
    },
    { // ── centre ──
        {"铁路枢纽",     "Rail Hub",         DistrictTag::Normal, LootFlavor::Industrial},
        {"废弃商场",     "Deadmall",          DistrictTag::Normal, LootFlavor::Mall},
        {"避难中心",     "Shelter Center",    DistrictTag::Safe,   LootFlavor::Shelter},
        {"焚烧坑",       "Burn Pits",         DistrictTag::Hazard, LootFlavor::General},
        {"荒废农田",     "Fallow Fields",     DistrictTag::Safe,   LootFlavor::Shelter},
    },
    { // ── lower middle ──
        {"港口仓库",     "Dock Warehouses",   DistrictTag::Normal, LootFlavor::Industrial},
        {"霓虹夜市",     "Neon Nightmarket",  DistrictTag::Safe,   LootFlavor::Mall},
        {"市政废厅",     "Ruined Civic Hall", DistrictTag::Normal, LootFlavor::General},
        {"地下管网",     "Underworks",        DistrictTag::Normal, LootFlavor::Industrial},
        {"黑水河岸",     "Blackwater Bank",   DistrictTag::Hazard, LootFlavor::Wild},
    },
    { // ── south ──
        {"空军坟场",     "Aircraft Graveyard",DistrictTag::Normal, LootFlavor::Industrial},
        {"油罐荒原",     "Tanker Flats",      DistrictTag::Normal, LootFlavor::Industrial},
        {"砂石采场",     "Quarry",            DistrictTag::Normal, LootFlavor::Industrial},
        {"蚀骨海岸",     "Corroded Coast",    DistrictTag::Normal, LootFlavor::Wild},
        {"末日圣所",     "Last Sanctuary",    DistrictTag::Safe,   LootFlavor::Shelter},
    },
};

} // namespace

const District& district(int blockRow, int blockCol) {
    blockRow = std::clamp(blockRow, 0, 4);
    blockCol = std::clamp(blockCol, 0, 4);
    return kDistricts[blockRow][blockCol];
}

sf::Color districtFloorColor(int blockRow, int blockCol) {
    if (blockRow < 0 || blockRow > 4 || blockCol < 0 || blockCol > 4)
        return sf::Color(30, 30, 30); // outside the world
    return kPalette[(blockRow + blockCol) % 5];
}
