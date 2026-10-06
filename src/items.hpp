#pragma once

#include "survival.hpp" // Survival (use effects)

#include <SFML/Graphics/Color.hpp>

#include <array>
#include <cstdint>
#include <vector>

// ── Items & inventory ────────────────────────────────────────────────
// Minimal survival loop: items spawn on the floor of every room, are
// auto-picked-up by walking over them, stack into a 9-slot hotbar and are
// consumed with E (select with 1..9). Food/water values mirror Minecraft
// wiki figures (bread 5/6, steak 8/12.8); water/medkit are our own.
enum class ItemType { Bread = 0, CannedFood, Water, Medkit, Count };

struct ItemDef {
    const char* nameZh;
    const char* nameEn;
    sf::Color   color;
    float hungerRestore;    // MC food points
    float hungerSaturation; // MC saturation gained
    float thirstRestore;
    float thirstSaturation;
    float heal;             // HP restored (medkit)
};

const ItemDef& itemDef(ItemType t);

constexpr int   HOTBAR_SLOTS = 9;
constexpr int   STACK_MAX    = 64; // MC stack size
constexpr float  ITEM_BOX     = 26.f; // drawn size in world px (square)
constexpr float  ITEM_PICKUP_TOL = 6.f; // pickup slightly reaches out

struct ItemStack {
    ItemType type = ItemType::Bread;
    int      count = 0; // 0 ⇒ empty slot
};

struct Inventory {
    std::array<ItemStack, HOTBAR_SLOTS> slots{};
    int selected = 0; // hotbar cursor, 0..8

    // Stack into an existing partial pile of the same type, else the first
    // free slot. Returns false when the inventory can't take it (full) —
    // the caller must then leave the item on the ground.
    bool add(ItemType t);
};

struct GroundItem {
    ItemType type = ItemType::Bread;
    float x = 0.f; // world px, top-left of the drawn box
    float y = 0.f;
};

// Deterministic world loot: the same rooms always hold the same items,
// across runs and platforms. Room (12,12) — the spawn room — always
// carries a starter kit so the loop is playable from second zero.
void generateGroundItems(std::vector<GroundItem>& out);

// Consume one from the selected stack and apply its effect. MC rule: an
// item whose meter is already FULL cannot be used (nothing changes, no
// count is spent — same as "can't eat at full hunger" in vanilla).
// Returns false if nothing was consumed (empty slot, or already full).
bool useSelected(Inventory& inv, Survival& s);

// Axis-aligned overlap of the player box and a ground item's box.
bool pickupOverlap(float px, float py, float halfW, float drawH,
                   const GroundItem& it);
