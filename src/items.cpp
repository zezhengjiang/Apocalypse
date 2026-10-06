#include "items.hpp"
#include "district.hpp"

#include <algorithm>
#include <cstdint>

namespace {

// splitmix-style avalanche — stable across platforms/builds (uint32 math).
std::uint32_t hash32(std::uint32_t x) {
    x += 0x9E3779B9u;
    x = (x ^ (x >> 16)) * 0x85EBCA6Bu;
    x = (x ^ (x >> 13)) * 0xC2B2AE35u;
    return x ^ (x >> 16);
}

} // namespace

namespace {

// ── THE item table — one row per ItemType, in enum order ─────────────────
// constexpr so the coverage static_assert below compiles against it; the
// category/effect/weapon columns are self-documenting and stay consistent
// with the headers' claims via the asserts after the table. Adding an item:
// append a row here + a name in game_assets.cpp's kItemTexNames[] (the
// static_assert there checks the pairing) — never reorder.
//   zh / en: bilingual display names (rule 4)
//   category: Consumable = usable with E, Material = crafting input only,
//             Weapon = equips by being the selected hotbar slot (step C)
//   hunger/sat/thirst/heal: Consumable effects (0 for the other kinds)
//   damage/range/cooldown/durability: Weapon stats, 0 elsewhere
constexpr ItemDef kItemDefs[] = {
    //  zh      en            category      colour                 hunger sat   thirst tsat  heal   dmg   rng    cd     dur
    {"面包",  "Bread",       ItemCategory::Consumable, sf::Color(198, 158,  66), 5.f,   6.0f,   0.f, 0.f,  0.f,  0.f,  0.f,  0.f,   0},
    {"罐头",  "Canned Food", ItemCategory::Consumable, sf::Color(150, 152, 158), 8.f,  12.8f,   0.f, 0.f,  0.f,  0.f,  0.f,  0.f,   0},
    {"净水",  "Water",       ItemCategory::Consumable, sf::Color( 66, 132, 230), 0.f,   0.f,   6.f, 9.6f, 0.f,  0.f,  0.f,  0.f,   0},
    {"医疗包","Medkit",      ItemCategory::Consumable, sf::Color(224,  64,  56), 0.f,   0.f,   0.f, 0.f, 10.f,  0.f,  0.f,  0.f,   0},
};
static_assert(sizeof(kItemDefs) / sizeof(*kItemDefs) ==
                  static_cast<std::size_t>(ItemType::Count),
              "kItemDefs must cover every ItemType, in enum order");
// The four legacy rows are consumables with IDENTICAL effects to the
// pre-refactor hard-coded table (step A: byte-for-byte behavior parity —
// save round-trip and drop distribution must not move).
static_assert(kItemDefs[0].category == ItemCategory::Consumable &&
                  kItemDefs[0].hungerRestore == 5.f && kItemDefs[0].hungerSaturation == 6.0f &&
                  kItemDefs[1].category == ItemCategory::Consumable &&
                  kItemDefs[1].hungerRestore == 8.f && kItemDefs[1].hungerSaturation == 12.8f &&
                  kItemDefs[2].category == ItemCategory::Consumable &&
                  kItemDefs[2].thirstRestore == 6.f && kItemDefs[2].thirstSaturation == 9.6f &&
                  kItemDefs[3].category == ItemCategory::Consumable &&
                  kItemDefs[3].heal == 10.f,
              "legacy consumable rows must keep their pre-refactor numbers");

} // namespace

const ItemDef& itemDef(ItemType t) {
    return kItemDefs[static_cast<int>(t)];
}

bool Inventory::add(ItemType t) {
    // 1) merge into an existing partial stack of the same type
    for (auto& s : slots)
        if (s.count > 0 && s.type == t && s.count < STACK_MAX) {
            ++s.count;
            return true;
        }
    // 2) otherwise the first empty slot
    for (auto& s : slots)
        if (s.count == 0) {
            s = {t, 1};
            return true;
        }
    return false;
}

bool useSelected(Inventory& inv, Survival& s) {
    if (inv.selected < 0 || inv.selected >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = inv.slots[inv.selected];
    if (st.count <= 0)
        return false;

    const ItemDef& d = itemDef(st.type);

    // MC rule: check EVERY target meter first — an item that can't apply
    // anything (all its meters full) is not consumed at all.
    const bool foodFull  = d.hungerRestore > 0.f && s.hunger.level >= MC_FOOD_MAX;
    const bool waterFull = d.thirstRestore > 0.f && s.thirst.level >= MC_FOOD_MAX;
    const bool hpFull    = d.heal > 0.f && s.health >= MC_HP_MAX;
    if (foodFull || waterFull || hpFull)
        return false;

    if (d.hungerRestore > 0.f) {
        s.hunger.level = std::min(MC_FOOD_MAX, s.hunger.level + d.hungerRestore);
        s.hunger.saturation =
            std::min(s.hunger.level, s.hunger.saturation + d.hungerSaturation);
    }
    if (d.thirstRestore > 0.f) {
        s.thirst.level = std::min(MC_FOOD_MAX, s.thirst.level + d.thirstRestore);
        s.thirst.saturation =
            std::min(s.thirst.level, s.thirst.saturation + d.thirstSaturation);
    }
    if (d.heal > 0.f)
        s.health = std::min(MC_HP_MAX, s.health + d.heal);

    --st.count;
    return true;
}

bool pickupOverlap(float px, float py, float halfW, float drawH,
                   const GroundItem& it) {
    const float l = px - halfW, t = py, r = px + halfW, b = py + drawH;
    const float il = it.x - ITEM_PICKUP_TOL, it2 = it.y - ITEM_PICKUP_TOL;
    const float ir = it.x + ITEM_BOX + ITEM_PICKUP_TOL;
    const float ib = it.y + ITEM_BOX + ITEM_PICKUP_TOL;
    return l < ir && r > il && t < ib && b > it2;
}

void generateGroundItems(std::vector<GroundItem>& out) {
    out.clear();
    out.reserve(96);

    constexpr int N = ROOMS_N;
    for (int r = 0; r < N; ++r) {
        for (int c = 0; c < N; ++c) {
            if (r == 12 && c == 12)
                continue; // spawn room gets the starter kit below instead

            const std::uint32_t h = hash32(static_cast<std::uint32_t>(r * 131 + c + 0x5EED));
            // Hazard districts (灰烬墓园 etc.) hold +1 item — high risk, high
            // reward: the dangerous blocks are worth sprinting through. Safe
            // districts keep the NORMAL count but never roll a medkit (rest
            // is their reward), while a 0-roll there is guaranteed 1 item so
            // a shelter is never an empty room. Determinism untouched: both
            // depend only on the room coords.
            const DistrictTag tag =
                district(r / 5, c / 5).tag; // clamped for r,c in 0..24
            int n = static_cast<int>((h >> 3) % 3u); // 0..2 items/room
            if (tag == DistrictTag::Hazard) ++n;
            if (tag == DistrictTag::Safe && n == 0) n = 1;
            for (int i = 0; i < n; ++i) {
                const std::uint32_t h1 = hash32(h + static_cast<std::uint32_t>(i) * 7919u);
                const std::uint32_t h2 = hash32(h1);
                const int roll = static_cast<int>((h1 >> 8) % 100u);
                ItemType t;
                if (roll < 35)      t = ItemType::Bread;
                else if (roll < 65) t = ItemType::CannedFood;
                else if (roll < 90) t = ItemType::Water;
                else                t = ItemType::Medkit;
                if (tag == DistrictTag::Safe && t == ItemType::Medkit)
                    t = ItemType::Water; // safe rooms: sustenance, not field kits

                // Inside the walkable interior: room spans 800 px, walls eat
                // 16 px each side → keep loot in [100, 700).
                out.push_back({t,
                               static_cast<float>(c) * ROOM_PX + 100.f + static_cast<float>(h1 % 600u),
                               static_cast<float>(r) * ROOM_PX + 100.f + static_cast<float>(h2 % 600u)});
            }
        }
    }

    // Starter kit in the spawn room (12,12), placed just above the player.
    constexpr float C = 12.5f * ROOM_PX; // room centre = player spawn
    out.push_back({ItemType::Bread,     C - 120.f, C - 150.f});
    out.push_back({ItemType::Bread,     C -  60.f, C - 150.f});
    out.push_back({ItemType::Bread,     C +   0.f, C - 150.f});
    out.push_back({ItemType::CannedFood,C +  60.f, C - 150.f});
    out.push_back({ItemType::Water,     C -  60.f, C - 220.f});
    out.push_back({ItemType::Medkit,    C +  60.f, C - 220.f});
}
