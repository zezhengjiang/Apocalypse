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
constexpr District kDistricts[5][5] = {
    { // ── north ──
        {"灰烬墓园",     "Ashen Cemetery",  DistrictTag::Hazard},
        {"锈铁工厂",     "Rustworks"},
        {"尘暴荒原",     "Dustplain"},
        {"枯泥沼泽",     "Deadmire"},
        {"苔侵林地",     "Moldwood"},
    },
    { // ── upper middle ──
        {"断壁街区",     "Ruinblock"},
        {"塌方矿区",     "Caved Mines"},
        {"干涸水库",     "Dry Reservoir"},
        {"旧城环路",     "Old Ring Road"},
        {"疫病隔离带",   "Quarantine Zone", DistrictTag::Hazard},
    },
    { // ── centre ──
        {"铁路枢纽",     "Rail Hub"},
        {"废弃商场",     "Deadmall"},
        {"避难中心",     "Shelter Center",  DistrictTag::Safe},
        {"焚烧坑",       "Burn Pits",       DistrictTag::Hazard},
        {"荒废农田",     "Fallow Fields",   DistrictTag::Safe},
    },
    { // ── lower middle ──
        {"港口仓库",     "Dock Warehouses"},
        {"霓虹夜市",     "Neon Nightmarket", DistrictTag::Safe},
        {"市政废厅",     "Ruined Civic Hall"},
        {"地下管网",     "Underworks"},
        {"黑水河岸",     "Blackwater Bank",  DistrictTag::Hazard},
    },
    { // ── south ──
        {"空军坟场",     "Aircraft Graveyard"},
        {"油罐荒原",     "Tanker Flats"},
        {"砂石采场",     "Quarry"},
        {"蚀骨海岸",     "Corroded Coast"},
        {"末日圣所",     "Last Sanctuary",   DistrictTag::Safe},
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
