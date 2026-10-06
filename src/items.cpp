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

const ItemDef& itemDef(ItemType t) {
    static const ItemDef defs[] = {
        //  zh      en            colour                 hunger sat    thirst tsat  heal
        {"面包",  "Bread",       sf::Color(198, 158,  66), 5.f,   6.0f,   0.f,  0.f,    0.f}, // wiki: bread
        {"罐头",  "Canned Food", sf::Color(150, 152, 158), 8.f,  12.8f,   0.f,  0.f,    0.f}, // wiki: steak
        {"净水",  "Water",       sf::Color( 66, 132, 230), 0.f,   0.f,   6.f,  9.6f,   0.f},
        {"医疗包","Medkit",      sf::Color(224,  64,  56), 0.f,   0.f,   0.f,  0.f,   10.f},
    };
    return defs[static_cast<int>(t)];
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
