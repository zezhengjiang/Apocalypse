#include "items.hpp"
#include "district.hpp"

#include <algorithm>
#include <cmath>  // atan2/sqrt/floor/lround — airdropBearing's compass math
#include <cstdint>
#include <string> // std::to_string — airdropLabel's distance number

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
    // ── step B materials: no effects, no weapon stats — crafting inputs ──
    {"布",    "Cloth",       ItemCategory::Material,    sf::Color(206, 200, 178), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,  0.f,  0.f,   0},
    {"木板",  "Plank",       ItemCategory::Material,    sf::Color(166, 124,  70), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,  0.f,  0.f,   0},
    {"金属零件","Metal Parts",ItemCategory::Material,    sf::Color(146, 152, 162), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,  0.f,  0.f,   0},
    {"酒精",  "Alcohol",     ItemCategory::Material,    sf::Color(214, 216, 232), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,  0.f,  0.f,   0},
    // ── step C weapons — crafted only (never drop), stack cap 1 ───────────
    // Empty hand = PLAYER_ATTACK_* (7 dmg / 110 px / 0.6 s / ∞) — every row
    // below must feel like an UPGRADE over it or crafting is pointless, and
    // none may exceed the night-sprint escape margin (its effective dps
    // stays well under a zombie's bite at equal hp). TUNABLE (hand feel):
    //   Bat     — the "why not" upgrade: +1 dmg over fists, same reach and
    //             cadence, LONG uses (40): the safe first craft.
    //   IronPipe— the workhorse: +3 dmg, +10 px reach (hits before it can
    //             be hit), slower swing, LONGEST durability (70).
    //   Knife   — the fast one: highest dps (13 @ 0.45 s) but SHORT reach
    //             (95, shorter than fists' 110 — you must get close) and
    //             middling durability (55): a duelist's tool, not a crutch.
    {"木棍",  "Bat",         ItemCategory::Weapon,      sf::Color(150, 112,  64), 0.f,   0.f,   0.f, 0.f,  0.f,  8.f,  110.f, 0.60f, 40},
    {"铁管",  "Iron Pipe",   ItemCategory::Weapon,      sf::Color(130, 136, 146), 0.f,   0.f,   0.f, 0.f,  0.f, 10.f,  120.f, 0.65f, 70},
    {"小刀",  "Knife",       ItemCategory::Weapon,      sf::Color(176, 182, 192), 0.f,   0.f,   0.f, 0.f,  0.f, 13.f,   95.f, 0.45f, 55},
    // ── step D crafted results — produced ONLY by kRecipes (no world drops) ──
    {"绷带",  "Bandage",     ItemCategory::Consumable,  sf::Color(236, 232, 222), 0.f,   0.f,   0.f, 0.f,  6.f,  0.f,   0.f,  0.f,   0},
    // Torch: still Material (E refuses — the hand-off is the craft panel's),
    // but durability = TORCH_START_DUR makes it a LIFETIME item (save v7's
    // slot `dur` rules): burns while held at night, stacks do NOT share fuel
    // — one torch at a time, full fuel when a fresh one reaches the front.
    // "Placeholder effect" now means "glow, not heat": the lantern, task 3e.
    {"火把",  "Torch",       ItemCategory::Material,    sf::Color(240, 170,  60), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   TORCH_START_DUR},
    // ── Content batch: the herb line — MATERIAL by design (E refuses; its
    // whole job is inputs), POUltice the mid-heal between bread and medkit.
    {"草药",  "Herb",        ItemCategory::Material,    sf::Color(110, 176,  96), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   0},
    {"药膏",  "Poultice",    ItemCategory::Consumable,  sf::Color(168, 214, 150), 0.f,   0.f,   0.f, 0.f,  4.f,  0.f,   0.f,  0.f,   0},
    // ── Content batch 2: the rope → spear line ──────────────────────────
    // ROPE gives the craft loop its first two-step chain: Cloth ×2 → Rope,
    // then Rope + Plank → Spear. Until now every recipe took raw loot, so
    // cloth was only ever a bandage input.
    //   Rope       — Material, no effects: inputs only.
    //   Spear      — the REACH pick: 145 px (fists 110, pipe 120) at 9 dmg
    //                and 0.80 s — it out-ranges every enemy, but hits softer
    //                AND slower than the pipe it costs more than. A coward's
    //                weapon, deliberately: you pay for the reach twice.
    //   Antiseptic — the herb line's alcohol answer: heals 7, between bandage
    //                (6) and medkit (10), consuming the loot-only herb.
    {"绳索",  "Rope",        ItemCategory::Material,    sf::Color(196, 174, 124), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   0},
    {"长矛",  "Spear",       ItemCategory::Weapon,      sf::Color(170, 148, 108), 0.f,   0.f,   0.f, 0.f,  0.f,  9.f, 145.f, 0.80f, 45},
    {"消毒剂","Antiseptic",  ItemCategory::Consumable,  sf::Color(120, 200, 190), 0.f,   0.f,   0.f, 0.f,  7.f,  0.f,   0.f,  0.f,   0},
    // ── Combat prep: the placed bear trap (v17, append-only) ─────────────
    // Placeable, not consumable: E outdoors sets it at your feet (see
    // placeTrap), and it winds up on the floor as an armed ground item that
    // pickup deliberately ignores. No combat stats of its own — the numbers
    // live in config (TRAP_DAMAGE / TRAP_STUN_SEC), because the trap acts on
    // the ENEMY, not through the item table.
    {"捕兽夹", "BearTrap",    ItemCategory::Placeable,   sf::Color(120, 116, 112), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   0},
    // ── Combat prep: the placed campfire (v18, append-only) ───────────────
    // Placeable, durability = fuel in the same `dur` field the torch uses
    // (CAMPFIRE_START_DUR), so the burn spends the STACK's life the way
    // burnDur spends a torch's and the save row carries it unchanged (v14+).
    // Kraft: Plank ×1 + Cloth ×1 — the wood pays for the flame.
    {"篝火",    "Campfire",    ItemCategory::Placeable,   sf::Color(240, 170,  60), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   CAMPFIRE_START_DUR},
    // ── Combat prep: the thrown patch (v19, append-only) ───────────────────
    // Throwable, not Placeable: E spends it the moment it leaves your hand
    // (no ground row from the DEPLOY — the burst patch IS the ground row the
    // throw lands, and pickup can never vacuum a burning patch back). The
    // 0 durability marks "no lifetime of its own": the live budget rides the
    // patch's `dur` (MOLOTOV_START_DUR) once it exists, so the loader's
    // dur-in-[1,max] gate applies only where fuel is real.
    {"燃烧瓶", "Molotov",     ItemCategory::Throwable,    sf::Color(226, 121,  58), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   0},
    // ── Combat prep: the thrown rattle (v20, append-only) ───────────────────
    // Throwable like the molotov: E spends it the moment it leaves your hand
    // and NOTHING lands on the floor — the effect is the ringing itself
    // (enemy divert fields, runtime-only), so there is no ground row for
    // pickup to vacuum back and no lifetime of its own: 0 durability, the
    // same "no lifetime" mark an unthrown molotov carries.
    {"响罐",   "Rattle",      ItemCategory::Throwable,    sf::Color(222, 184,  92), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   0},
    // ── The librarian's promise: a salvaged HARDCOVER — Material like
    // Torch/Herb (E refuses, no craft consumes it): its ONE verb is the
    // librarian trade, and its whole life is the loop below (find in a
    // Shelter → hand over → bread). Never sold, never crafted: a book has
    // to be FOUND or the librarian's line means nothing.
    {"书",    "Book",        ItemCategory::Material,      sf::Color(108,  96, 156), 0.f,   0.f,   0.f, 0.f,  0.f,  0.f,   0.f,  0.f,   0},
};
static_assert(kItemDefs[static_cast<int>(ItemType::Poultice)].heal <
                  kItemDefs[static_cast<int>(ItemType::Bandage)].heal,
              "poultice must heal LESS than bandage (its whole identity: 2 herbs / no alcohol)");
static_assert(kItemDefs[static_cast<int>(ItemType::Poultice)].heal <
                  kItemDefs[static_cast<int>(ItemType::Medkit)].heal,
              "poultice must heal less than the medkit (field kit stays the big one)");
static_assert(kItemDefs[static_cast<int>(ItemType::Bat)].damage >
                  PLAYER_ATTACK_DMG,
              "Bat must beat the empty hand (7) or the craft is a trap");
static_assert(kItemDefs[static_cast<int>(ItemType::IronPipe)].range >
                  ATTACK_RANGE,
              "Iron Pipe must out-reach the empty hand (110) or nobody will reach it");
static_assert(kItemDefs[static_cast<int>(ItemType::Knife)].damage /
                      kItemDefs[static_cast<int>(ItemType::Knife)].cooldown >
                  kItemDefs[static_cast<int>(ItemType::Bat)].damage /
                      kItemDefs[static_cast<int>(ItemType::Bat)].cooldown,
              "Knife must own the dps slot (its whole identity)");
static_assert(sizeof(kItemDefs) / sizeof(*kItemDefs) ==
                  static_cast<std::size_t>(ItemType::Count),
              "kItemDefs must cover every ItemType, in enum order");
// ── Content batch 2 balance: the Spear's identity is REACH, not power ──
// It costs a rope (two cloth) on top of the plank, so it must be worth the
// extra step — but only by out-ranging, never by out-hitting: a weapon that
// beat the pipe on damage, range AND the knife on dps would retire both.
static_assert(kItemDefs[static_cast<int>(ItemType::Spear)].range >
                  kItemDefs[static_cast<int>(ItemType::IronPipe)].range,
              "Spear must own the reach slot (its whole identity)");
static_assert(kItemDefs[static_cast<int>(ItemType::Spear)].damage <
                  kItemDefs[static_cast<int>(ItemType::IronPipe)].damage,
              "Spear pays for the reach with damage; it must not dominate the pipe");
static_assert(kItemDefs[static_cast<int>(ItemType::Spear)].damage /
                      kItemDefs[static_cast<int>(ItemType::Spear)].cooldown <
                  kItemDefs[static_cast<int>(ItemType::Knife)].damage /
                      kItemDefs[static_cast<int>(ItemType::Knife)].cooldown,
              "Spear must not steal the dps slot from the Knife");
// Antiseptic sits between the bandage and the medkit — the herb line's
// answer to alcohol, never a replacement for the field kit.
static_assert(kItemDefs[static_cast<int>(ItemType::Antiseptic)].heal >
                  kItemDefs[static_cast<int>(ItemType::Bandage)].heal,
              "Antiseptic must beat a bandage or the extra herb is a trap");
static_assert(kItemDefs[static_cast<int>(ItemType::Antiseptic)].heal <
                  kItemDefs[static_cast<int>(ItemType::Medkit)].heal,
              "Antiseptic must stay under the medkit (field kit stays the big one)");
// Placeables: two rows, one category. Every Placeable consumer (placeTrap,
// pickup, the hotbar chip, the campfire burn) dispatches on itemDef().category
// or the exact ItemType, so if the count drifts again they must all be
// revisited together with a decision about which row each one means.
static_assert(kItemDefs[static_cast<int>(ItemType::BearTrap)].category ==
                  ItemCategory::Placeable,
              "BearTrap is a placeable; category drives E and pickup");
static_assert(kItemDefs[static_cast<int>(ItemType::Campfire)].category ==
                  ItemCategory::Placeable,
              "Campfire is a placeable; category drives E and pickup");
static_assert(kItemDefs[static_cast<int>(ItemType::Molotov)].category ==
                  ItemCategory::Throwable,
              "Molotov is a throwable; category drives E and pickup");
static_assert(kItemDefs[static_cast<int>(ItemType::Rattle)].category ==
                  ItemCategory::Throwable,
              "Rattle is a throwable; category drives E and pickup");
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

// ── The recipe table (step D) — fixed shapes, no free placement ───────────
// inputs (type, count)×2 — a count of 0 = "no second ingredient" (the Bat
// recipe) — and one output. Every input is obtainable from ≥2 flavours
// (cloth: Mall/Shelter/Wild; planks: Industrial/Mall/Wild; metal:
// Industrial/Mall/Wild; alcohol: Shelter/Mall/Wild), so no recipe needs one
// lucky district. Balance vs material drop rates: the Bat is the cheap
// FIRST craft (pure planks, teaches the loop), Bandage closes the survival
// loop (Safe-zone stock → field heal that doesn't eat a medkit slot), Knife
// is the cheap speed gate, Iron Pipe the priciest Industrial payoff —
// Torch is the spec's placeholder output (empty effect, Material so E
// refuses it).
constexpr Recipe kRecipes[] = {
    {{{ItemType::Cloth, 2}, {ItemType::Alcohol, 1}}, ItemType::Bandage, 1},
    {{{ItemType::Plank, 1}, {ItemType::Cloth, 1}}, ItemType::Torch, 1},
    {{{ItemType::Plank, 2}, {ItemType::MetalParts, 2}}, ItemType::IronPipe, 1},
    {{{ItemType::Plank, 2}, {ItemType::Medkit, 0}}, ItemType::Bat, 1}, // 1 input
    {{{ItemType::MetalParts, 1}, {ItemType::Cloth, 1}}, ItemType::Knife, 1},
    // ── Content batch (7th/8th — the sliding window from the fix batch
    // makes this the first case where >CL_ROWS recipes can ALL be craftable):
    //   the STABILISER: cheaper-but-weaker field heal (herbs, no alcohol);
    //   the STABILISER-COMBAT path: fresh herbs → bandage without looting
    //   shelter alcohol — Wild zones become a medkit farm you must clear.
    {{{ItemType::Herb, 2}, {ItemType::Medkit, 0}}, ItemType::Poultice, 1},
    {{{ItemType::Herb, 1}, {ItemType::Cloth, 1}}, ItemType::Bandage, 1},
    // ── Content batch 2: the rope → spear chain ────────────────────────
    //   Rope is the first recipe whose INPUT is another craft (Cloth ×2),
    //   so the loop finally has depth: loot → rope → spear. It also gives
    //   cloth a non-bandage sink, which matters once the bandage path is
    //   covered by herbs.
    //   Spear spends that rope for reach (145 px, more than anything else);
    //   Antiseptic is herb + alcohol — the two loot-only lines meeting, and
    //   the only heal that consumes a herb without needing a medkit.
    {{{ItemType::Cloth, 2}, {ItemType::Cloth, 0}}, ItemType::Rope, 1}, // 1 input
    {{{ItemType::Rope, 1}, {ItemType::Plank, 1}}, ItemType::Spear, 1},
    {{{ItemType::Alcohol, 1}, {ItemType::Herb, 1}}, ItemType::Antiseptic, 1},
    // ── Combat prep: the bear trap ─────────────────────────────────────
    // Night materials, night payoff: two Metal Parts (repair's currency) and
    // one Plank buy a one-shot control tool. It competes with repairing a
    // weapon and with the Iron Pipe craft, so placing one is a real spend.
    {{{ItemType::MetalParts, 2}, {ItemType::Plank, 1}}, ItemType::BearTrap, 1},
    // ── Combat prep: the campfire ───────────────────────────────────────
    // The wood-to-flame craft: one Plank plus the Cloth to wrap the kindling.
    // Same spend decision as the trap — planks are repair/pipe/trap fuel —
    // so lighting one at dusk costs you something you could have built.
    {{{ItemType::Plank, 1}, {ItemType::Cloth, 1}}, ItemType::Campfire, 1},
    // ── Combat prep: the molotov ───────────────────────────────────────
    // The bandage's own inputs (Alcohol + Cloth) turned to the opposite
    // use: the same still that dresses a wound now burns one. Arguing with
    // the world instead of looting around it is the whole economy.
    {{{ItemType::Alcohol, 1}, {ItemType::Cloth, 1}}, ItemType::Molotov, 1},
    // ── Combat prep: the rattle ─────────────────────────────────────────
    // The two cheapest night materials — one Metal Parts (the repair
    // currency, so every ring competes with a fixed weapon) and one Cloth
    // (the bandage/rope currency) — spent on the ONE tool that wins
    // without a fight. It does no damage and the heavy bodies laugh at it,
    // so it is a crossing, not a shortcut: still worth carrying, because
    // nothing else moves a pack off your back.
    {{{ItemType::MetalParts, 1}, {ItemType::Cloth, 1}}, ItemType::Rattle, 1},
};


} // namespace

const ItemDef& itemDef(ItemType t) {
    return kItemDefs[static_cast<int>(t)];
}

bool itemStopsBleeding(ItemType t) {
    // The three dressings that close a wound. Poultice heals but is not a
    // closure; food/drink/materials/weapons obviously never are.
    return t == ItemType::Bandage || t == ItemType::Antiseptic ||
           t == ItemType::Medkit;
}

bool itemPlaceable(ItemType t) {
    return itemDef(t).category == ItemCategory::Placeable;
}

bool itemThrowable(ItemType t) {
    return itemDef(t).category == ItemCategory::Throwable;
}

bool boxTouchesCircle(float l, float t, float r, float b,
                      float cx, float cy, float radius) {
    // Squared distance from the centre to the nearest point of the box:
    // each axis contributes max(0, edge − centre) so a centre INSIDE the
    // box reports 0. Identical maths to the burn test it replaced — the
    // drawn radius stays the damaging (and the avoided) radius.
    const float gx = std::max(0.f, std::max(l - cx, cx - r));
    const float gy = std::max(0.f, std::max(t - cy, cy - b));
    return gx * gx + gy * gy <= radius * radius;
}

bool firePatchCircle(const GroundItem& g, float& cx, float& cy, float& radius) {
    // Live patch only: a molotov on the floor with fuel left. A spent one
    // (durability 0) is inert scenery and never burns, never blocks.
    if (g.type != ItemType::Molotov || g.durability <= 0)
        return false;
    cx = g.x + ITEM_BOX * 0.5f;
    cy = g.y + ITEM_BOX * 0.5f;
    radius = MOLOTOV_PATCH_RADIUS;
    return true;
}

bool Inventory::add(ItemType t, int durability) {
    const ItemDef& d = itemDef(t);
    if (durability < 0)
        durability = d.durability;
    if (d.durability > 0 &&
        (durability < 1 || durability > d.durability))
        return false;
    if (d.durability == 0)
        durability = 0;

    if (d.category == ItemCategory::Weapon) {
        // Step C: weapons never merge — durability lives on the instance, so
        // a second Bat is a SECOND slot at full durability, never +1 on the
        // first (stack cap for weapons is 1, by construction here).
        for (auto& s : slots)
            if (s.count == 0) {
                s = {t, 1, durability};
                return true;
            }
        return false; // no free slot (hotbar full)
    }
    // 1) merge into an existing partial pile of the same type
    const bool wornLifetimeItem = d.durability > 0 && durability < d.durability;
    for (auto& s : slots)
        if (!wornLifetimeItem && s.count > 0 && s.type == t &&
            s.count < STACK_MAX) {
            ++s.count;
            return true;
        }
    // 2) otherwise the first empty slot
    for (auto& s : slots)
        if (s.count == 0) {
            s = {t, 1, durability};
            return true;
        }
    return false;
}

bool Inventory::consumeDurability(int slot, int hits) {
    if (slot < 0 || slot >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = slots[slot];
    if (st.count <= 0)
        return false;
    if (itemDef(st.type).category != ItemCategory::Weapon || hits <= 0)
        return false; // materials/consumables and whiffed swings: no-op
    st.durability -= hits * WEAPON_DURABILITY_PER_HIT;
    if (st.durability > 0)
        return false; // still usable
    st = ItemStack{}; // broke: the stack is GONE (count 0) — caller shows
                      // the toast + the hotbar slot frees up this frame
    return true;
}

bool useSelected(Inventory& inv, Survival& s) {
    if (inv.selected < 0 || inv.selected >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = inv.slots[inv.selected];
    if (st.count <= 0)
        return false;

    const ItemDef& d = itemDef(st.type);

    // ── Step B: only Consumables can be eaten/drunk/used with E. Materials
    //    (crafting inputs) and weapons (SPACE's business, step C) return
    //    false with NOTHING spent — the E handler's existing else-branch
    //    then plays the generic Fail toast ("无法使用 / Can't use that"), so
    //    a material is never consumed by pressing E and needs no new code
    //    path upstream. Early-out also keeps every meter below consumable-
    //    only by construction. ──
    if (d.category != ItemCategory::Consumable)
        return false;

    // MC rule: check EVERY target meter first — an item that can't apply
    // anything (all its meters full) is not consumed at all. A wound
    // dressing is the exception: with HP already full it still has the wound
    // to close, so that item stays usable while bleeding.
    const bool curesBleed = itemStopsBleeding(st.type) && s.bleedStacks > 0;
    const bool foodFull  = d.hungerRestore > 0.f && s.hunger.level >= MC_FOOD_MAX;
    const bool waterFull = d.thirstRestore > 0.f && s.thirst.level >= MC_FOOD_MAX;
    const bool hpFull    = d.heal > 0.f && s.health >= MC_HP_MAX && !curesBleed;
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

    // A dressing closes the wound as part of its use (poultice does not — see
    // itemStopsBleeding). stopBleeding is called after the heal so a bandage
    // that fills the last missing HP still cures the bleed in one press.
    if (curesBleed)
        stopBleeding(s);

    --st.count;
    return true;
}

// ── Workshop repair ─────────────────────────────────────────────────────
// One Metal Parts restores the SELECTED weapon to its table maximum. The
// check order is the UX contract: nothing selected → Nothing; a torch or a
// consumable → NotWeapon; an undamaged weapon → AlreadyFull (and no parts
// are spent); only then does the parts scan decide. Repairing is never a way
// to turn materials into a weapon — the weapon must already exist.
RepairResult repairSelectedWeapon(Inventory& inv) {
    if (inv.selected < 0 || inv.selected >= HOTBAR_SLOTS)
        return RepairResult::Nothing;
    ItemStack& st = inv.slots[static_cast<std::size_t>(inv.selected)];
    if (st.count <= 0)
        return RepairResult::Nothing;

    const ItemDef& d = itemDef(st.type);
    if (d.category != ItemCategory::Weapon)
        return RepairResult::NotWeapon; // torch fuel is not a repair job
    if (d.durability <= 0 || st.durability >= d.durability)
        return RepairResult::AlreadyFull;

    int parts = -1;
    for (int i = 0; i < INV_SLOTS; ++i)
        if (inv.slots[static_cast<std::size_t>(i)].count > 0 &&
            inv.slots[static_cast<std::size_t>(i)].type == ItemType::MetalParts) {
            parts = i;
            break;
        }
    if (parts < 0)
        return RepairResult::NoParts;

    --inv.slots[static_cast<std::size_t>(parts)].count; // 0 marks it empty
    st.durability = d.durability;
    return RepairResult::Ok;
}

// The bench sits on the open floor in front of the workshop's main bench in
// every authored layout (see buildInteriorWalls): clear of every chest spot,
// the exit lane and the walls — the content test pins those three facts.
bool buildingWorkbenchSpot(int kind, int layout, float& x, float& y) {
    if (kind != BK_WORKSHOP)
        return false;
    if (layout == 2) {
        x = 240.f; // in the elbow of the L-shaped bench run
        y = 330.f;
    } else if (layout == 1) {
        x = 400.f; // below the top workbench
        y = 212.f;
    } else {
        x = 340.f; // below the central bench
        y = 384.f;
    }
    return true;
}

// ── Shop barter: the unattended counter ────────────────────────────────
namespace {

struct ShopDeal {
    ItemType pay;       // material the player leaves
    int      basePrice; // price at an INTACT shop
    ItemType get;       // supply the player takes
};

// Four conversions, all ending in a CONSUMABLE: the shops never sell
// weapons, torches or raw materials, so they cannot skip the craft loop.
// Prices sit ABOVE the equivalent craft where one exists (bandage:
// 2 Cloth + 1 Alcohol -> 4 Cloth; antiseptic: 1 Herb + 1 Alcohol -> 3
// Herb), so crafting stays the efficient path and the counter is the
// no-alcohol path. Metal -> medkit and plank -> food have no recipe, which
// is what makes those two worth a detour.
constexpr ShopDeal kShopDeals[] = {
    {ItemType::Cloth,      4, ItemType::Bandage},
    {ItemType::MetalParts, 4, ItemType::Medkit},
    {ItemType::Herb,       3, ItemType::Antiseptic},
    {ItemType::Plank,      4, ItemType::CannedFood},
};

// The wandering trader's four deals. DIFFERENTIATED from the counter on
// purpose (two vendors selling the same four supplies would be one vendor
// with extra steps): the outputs here are disjoint from kShopDeals' four —
// poultice/molotov/bread/water vs bandage/medkit/antiseptic/canned-food —
// and every pay type is a hoardable material, which is exactly what the
// trader's own dialogue tells you to stockpile ("布和木板多囤些").
// Prices follow the counter's rule 2 law: ABOVE the equivalent craft where
// one exists (poultice: 2 Herb -> 3 Herb; molotov: 1 Alcohol + 1 Cloth ->
// 2 Alcohol — you keep your cloth but pay for the convenience), and the two
// no-recipe supplies (bread, water — loot only, like the counter's medkit
// and canned food) are priced as a detour, not a shortcut.
constexpr ShopDeal kTraderDeals[] = {
    {ItemType::Herb,       3, ItemType::Poultice},
    {ItemType::Alcohol,    2, ItemType::Molotov},
    {ItemType::Plank,      3, ItemType::Bread},
    {ItemType::Cloth,      4, ItemType::Water},
};

} // namespace

ShopTrade shopTradeOffer(const Building& b) {
    ShopTrade t;
    if (b.kind != BK_SHOP)
        return t;
    const int cond = (b.condition >= 0 && b.condition < BCOND_COUNT)
                         ? b.condition
                         : BCOND_INTACT;
    if (cond == BCOND_BURNT)
        return t; // the fire took the counter with it

    // Position + plan pick the deal, exactly like the building's other
    // generated fields; two shops in different rooms are different offers.
    const std::uint32_t h = hash32(static_cast<std::uint32_t>(
        static_cast<int>(b.x) * 31 + static_cast<int>(b.y) * 17 +
        b.layout * 131 + 0x5A17u));
    const ShopDeal& d =
        kShopDeals[h % (sizeof(kShopDeals) / sizeof(*kShopDeals))];

    int price = d.basePrice;
    if (cond == BCOND_STOCKED)
        price = std::max(1, price - 1); // still stocked: better rate
    else if (cond == BCOND_RANSACKED)
        price += 1;                     // picked over: worse rate

    t.valid = true;
    t.pay = d.pay;
    t.payCount = price;
    t.get = d.get;
    t.getCount = 1;
    return t;
}

ShopTradeResult tradeAtShop(Inventory& inv, const ShopTrade& t) {
    if (!t.valid || t.payCount <= 0 || t.getCount <= 0 || t.pay == t.get)
        return ShopTradeResult::InvalidOffer;
    // Reuse the crafting core: one material in, one output out. It already
    // fits BEFORE it consumes, so a full bag can never half-trade, and
    // canCraftRecipe owns the "enough materials" verdict.
    Recipe r{};
    r.in[0] = {t.pay, t.payCount};
    r.in[1] = {t.pay, 0}; // count 0 = no second ingredient
    r.out = t.get;
    r.outCount = t.getCount;
    if (!canCraftRecipe(inv, r))
        return ShopTradeResult::NoMaterials;
    return craftRecipe(inv, r) ? ShopTradeResult::Ok
                              : ShopTradeResult::NoSpace;
}

ShopTrade npcTradeOffer(const NPC& n) {
    ShopTrade t;
    if (n.id != NPC_TRADER)
        return t; // everyone else just talks — no offer to show or execute

    // Position picks the deal, exactly like the shop counter's building
    // hash: the trader stands still, so the room they were generated into
    // IS their stock. Deterministic, no save field, unlimited visits just
    // convert the same materials the same way.
    const std::uint32_t h = hash32(static_cast<std::uint32_t>(
        static_cast<int>(n.x) * 31 + static_cast<int>(n.y) * 17 + 0x7ADEu));
    const ShopDeal& d =
        kTraderDeals[h % (sizeof(kTraderDeals) / sizeof(*kTraderDeals))];

    t.valid = true;
    t.pay = d.pay;
    t.payCount = d.basePrice;
    t.get = d.get;
    t.getCount = 1;
    return t;
}

// The librarian's trade, quoted from the line that promised it: ONE intact
// book for TWO bread (pay → get: the book leaves your bag). Expressed as a
// plain ShopTrade on purpose — execution, receipt copy and refusal paths
// then CANNOT drift from the counter's, because they are the counter's.
ShopTrade librarianTradeOffer(const NPC& n) {
    ShopTrade t;
    if (n.id != NPC_LIBRARIAN)
        return t; // the others never promised anything
    t.valid = true;
    t.pay = ItemType::Book;
    t.payCount = 1;
    t.get = ItemType::Bread;
    t.getCount = 2;
    return t;
}

// The counter stands on open floor in front of the shop's real shelf/island
// (see buildInteriorWalls): clear of every chest spot, the exit lane and the
// walls in all three plans — the content test pins those facts.
bool buildingShopCounterSpot(int kind, int condition, int layout,
                             float& x, float& y) {
    if (kind != BK_SHOP)
        return false;
    if (condition == BCOND_BURNT)
        return false; // the fire took the counter
    if (layout == 2) {
        x = 400.f; // in front of the central island
        y = 440.f;
    } else if (layout == 1) {
        x = 280.f; // between the front shelf walls
        y = 620.f;
    } else {
        x = 620.f; // beside the front aisle
        y = 520.f;
    }
    return true;
}

// ── Warehouse salvage press ────────────────────────────────────────────
bool salvageYield(ItemType type, ItemType& material, int& count) {
    switch (type) {
        case ItemType::Bat:
        case ItemType::Spear:
            material = ItemType::Plank; // wooden frame
            count = 1;
            return true;
        case ItemType::IronPipe:
        case ItemType::Knife:
            material = ItemType::MetalParts; // metal frame
            count = 1;
            return true;
        default:
            return false; // consumables, torches and raw materials
    }
}

SalvageResult salvageSelectedWeapon(Inventory& inv, ItemType& material,
                                    int& count) {
    if (inv.selected < 0 || inv.selected >= HOTBAR_SLOTS)
        return SalvageResult::Nothing;
    ItemStack& st = inv.slots[static_cast<std::size_t>(inv.selected)];
    if (st.count <= 0)
        return SalvageResult::Nothing;
    if (!salvageYield(st.type, material, count))
        return SalvageResult::NotWeapon;

    st = ItemStack{}; // the emptied slot is the output's guaranteed home
    (void)inv.add(material, 0);
    return SalvageResult::Ok;
}

// The press stands on open floor clear of the warehouse's crate stacks,
// loot spots and exit lane in all three plans — the content test pins it.
bool buildingSalvageSpot(int kind, int layout, float& x, float& y) {
    if (kind != BK_WAREHOUSE)
        return false;
    if (layout == 2) {
        x = 400.f; // central aisle, above the lower crate row
        y = 420.f;
    } else if (layout == 1) {
        x = 400.f; // central pallet aisle
        y = 470.f;
    } else {
        x = 400.f; // between the loose crate stacks
        y = 300.f;
    }
    return true;
}

// The altar station sits on the open floor in front of the stone altar, in
// every chapel plan — clear of the pews, the altar block, every chest spot
// and the exit lane (the content test pins all four).
bool buildingChapelAltarSpot(int kind, int layout, float& x, float& y) {
    if (kind != BK_CHAPEL)
        return false;
    if (layout == 2) {
        x = 280.f; // left of the transept altar, off the chest line
        y = 150.f;
    } else if (layout == 1) {
        x = 120.f; // in front of the side altar
        y = 150.f;
    } else {
        x = 400.f; // centred before the main altar
        y = 150.f;
    }
    return true;
}

// The triage cot sits on open floor in every clinic plan, away from the exam
// walls, the chest spots and the exit corridor (the content test pins all
// four). The cot is where a wound is closed for meters when the bag has no
// dressings left.
bool buildingClinicTriageSpot(int kind, int layout, float& x, float& y) {
    if (kind != BK_CLINIC)
        return false;
    if (layout == 2) {
        x = 300.f; // in the open ward, below the left partition
        y = 300.f;
    } else if (layout == 1) {
        x = 400.f; // on the central treatment spine
        y = 480.f;
    } else {
        x = 400.f; // between the two supply counters
        y = 460.f;
    }
    return true;
}

int recipeCount() {
    return static_cast<int>(sizeof(kRecipes) / sizeof(*kRecipes));
}

const Recipe& recipeAt(int idx) {
    return kRecipes[idx]; // panel/tests only ever ask for visible rows
}

bool canCraftRecipe(const Inventory& inv, const Recipe& r) {
    // Per ingredient: count==0 marks the absent slot. A full hotbar does
    // NOT make a recipe un-craftable here — the panel should still offer it
    // and let craftRecipe's output-fit check explain the failure (its toast
    // covers the "背包已满 / Inventory full" case); this predicate is the
    // ingredients-only view the panel lists BY.
    for (const RecipeInput& in : r.in) {
        if (in.count <= 0)
            continue;
        int have = 0;
        for (const ItemStack& st : inv.slots)
            if (st.count > 0 && st.type == in.type)
                have += st.count;
        if (have < in.count)
            return false;
    }
    return true;
}

bool craftRecipe(Inventory& inv, const Recipe& r) {
    if (!canCraftRecipe(inv, r))
        return false; // stale selection / materials spent elsewhere

    const ItemDef& od = itemDef(r.out);
    const int need = std::max(1, r.outCount);
    // Weapons never merge (durability lives on the instance, add()'s rule)
    // — a crafted second pipe is a second SLOT, never count 2 on the first.
    const bool mergeable = od.category != ItemCategory::Weapon;

    // ── 1. FIT CHECK BEFORE ANY CONSUMPTION: find where the output lands
    //    (merge into the item's own partial stack if legal, else the first
    //    free slot). No home ⇒ return false with every input intact — a
    //    full inventory can never half-craft. The slot found here is recorded
    //    BEFORE the inputs are eaten: consuming can only EMPTy slots, never
    //    fill one, so `place` stays valid (and no recipe crafts an item it
    //    also consumes — output types are disjoint from inputs in the
    //    table, so the merge target can't shrink under us).
    //
    //    THE WHOLE BAG IS ONE BOARD (hotbar ++ backpack): canCraftRecipe()
    //    counts ingredients across all INV_SLOTS, so the consume and fit
    //    passes MUST use the same set. They used to stop at HOTBAR_SLOTS:
    //    a recipe whose materials sat in the backpack showed up in the panel,
    //    then burned the matching hotbar ingredients and returned false with
    //    nothing produced. One scan scope, no half-craft, no silent loss.
    int place = -1;
    if (mergeable) {
        for (int i = 0; i < INV_SLOTS; ++i) {
            const ItemStack& st = inv.slots[i];
            if (st.count > 0 && st.type == r.out && st.count + need <= STACK_MAX) {
                place = i;
                break;
            }
        }
    }
    if (place < 0) {
        for (int i = 0; i < INV_SLOTS; ++i)
            if (inv.slots[i].count == 0) {
                place = i;
                break;
            }
    }
    if (place < 0)
        return false; // no home (bag full) — inputs untouched

    // ── 2. CONSUME. canCraftRecipe already proved sufficiency; the loop
    //    counts down so two inputs of the SAME type can't double-spend.
    //    Same INV_SLOTS scope as the predicate and the fit scan above. ──
    for (const RecipeInput& in : r.in) {
        if (in.count <= 0)
            continue;
        int left = in.count;
        for (int i = 0; i < INV_SLOTS && left > 0; ++i) {
            ItemStack& st = inv.slots[i];
            if (st.count <= 0 || st.type != in.type)
                continue;
            const int take = std::min(st.count, left);
            st.count -= take;
            left -= take;
        }
        if (left > 0)
            return false; // unreachable (proven above) — belt and braces
    }

    // ── 3. PRODUCE into the reserved home. Re-validate the merge case (it
    //    can only be `our type, non-empty` — consumption never fills) and
    //    fall back to an empty slot otherwise: consuming an input may have
    //    FREED a slot, so a first-free re-scan can only succeed where the
    //    fit check already allowed it. ──
    if (mergeable && inv.slots[place].count > 0 && inv.slots[place].type == r.out)
        inv.slots[place].count += need;
    else
        inv.slots[place] = ItemStack{r.out, need, od.durability}; // full life on craft
    return true;
}
int recipeVisibleCount(const Inventory& inv) {
    int n = 0;
    for (int i = 0; i < recipeCount(); ++i)
        if (canCraftRecipe(inv, recipeAt(i)))
            ++n;
    return n;
}

int recipeVisibleNth(const Inventory& inv, int nth) {
    if (nth < 0)
        return -1;
    int seen = 0;
    for (int i = 0; i < recipeCount(); ++i) {
        if (!canCraftRecipe(inv, recipeAt(i)))
            continue;
        if (seen == nth)
            return i;
        ++seen;
    }
    return -1;
}

bool torchHeld(const Inventory& inv) {
    // The selected slot holds at least one torch — count 0 (emptied by a
    // burn-out the same frame) reads as "not held", so the lantern target
    // drops the moment the last stick is gone.
    return inv.selected >= 0 && inv.selected < HOTBAR_SLOTS &&
           inv.slots[inv.selected].count > 0 &&
           inv.slots[inv.selected].type == ItemType::Torch;
}

bool burnGate(float darkness, bool held) {
    // Strict > at the floor: TORCH_BURN_DARK_MIN is the OFF side (day is
    // exactly 0 → daylight can never spend fuel, asserted edge-exact).
    return held && darkness > TORCH_BURN_DARK_MIN;
}

bool pickupOverlap(float px, float py, float halfW, float drawH,
                   const GroundItem& it) {
    const float l = px - halfW, t = py, r = px + halfW, b = py + drawH;
    const float il = it.x - ITEM_PICKUP_TOL, it2 = it.y - ITEM_PICKUP_TOL;
    const float ir = it.x + ITEM_BOX + ITEM_PICKUP_TOL;
    const float ib = it.y + ITEM_BOX + ITEM_PICKUP_TOL;
    return l < ir && r > il && t < ib && b > it2;
}

int groundPickupIndex(const std::vector<GroundItem>& items, float px, float py,
                      float halfW, float drawH) {
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        if (itemPlaceable(items[static_cast<std::size_t>(i)].type) ||
            itemThrowable(items[static_cast<std::size_t>(i)].type))
            continue; // armed trap / burning patch: scenery, never loot
        if (pickupOverlap(px, py, halfW, drawH,
                          items[static_cast<std::size_t>(i)]))
            return i;
    }
    return -1;
}

// Same square, same tolerance, for an NPC (see items.hpp): the reach rule
// must be identical to loot or the interaction hint would lie.
bool pickupOverlap(float px, float py, float halfW, float drawH,
                   const NPC& npc) {
    const float l = px - halfW, t = py, r = px + halfW, b = py + drawH;
    const float il = npc.x - ITEM_PICKUP_TOL, it2 = npc.y - ITEM_PICKUP_TOL;
    const float ir = npc.x + ITEM_BOX + ITEM_PICKUP_TOL;
    const float ib = npc.y + ITEM_BOX + ITEM_PICKUP_TOL;
    return l < ir && r > il && t < ib && b > it2;
}

// ── Loot tables by district flavour (step B) ───────────────────────────
// One table per LootFlavor (district.cpp defines WHICH each of the 25 rows
// is); weights are per-100 rolls on the SAME single `roll` the room already
// draws, so determinism is untouched — only the type map changed. Design:
//   General    = EXACTLY the pre-step-B table (35/30/25/10) — districts
//                flagged General roll the identical item they always did;
//   Industrial = factories/mines/rails/docks → metal + planks first;
//   Mall       = shops/streets → cloth + food/drink;
//   Shelter    = the Safe havens' shelves: water/food + alcohol (bandage
//                stock) — the Safe "never a medkit" override still applies
//                on top (see generateGroundItems);
//   Wild       = wasteland salvage: planks/cloth/alcohol + scrap metal.
// Weapons never drop from the world (crafted only, step C/D).
struct LootRow { ItemType type; int weight; };
constexpr LootRow kLootGeneral[] = {
    {ItemType::Bread, 35}, {ItemType::CannedFood, 30},
    {ItemType::Water, 25}, {ItemType::Medkit, 10},
}; // 100
constexpr LootRow kLootIndustrial[] = {
    {ItemType::MetalParts, 30}, {ItemType::Plank, 24}, {ItemType::Bread, 14},
    {ItemType::CannedFood, 12}, {ItemType::Water, 8}, {ItemType::Cloth, 6},
    {ItemType::Alcohol, 6},
}; // 100
constexpr LootRow kLootMall[] = {
    {ItemType::Cloth, 24}, {ItemType::Bread, 22}, {ItemType::CannedFood, 18},
    {ItemType::Water, 14}, {ItemType::Plank, 10}, {ItemType::Alcohol, 7},
    {ItemType::MetalParts, 5},
}; // 100
constexpr LootRow kLootShelter[] = {
    // +Herb 6 (content batch): the havens stock field-dressing raws, paid
    // by Water 26→24, Bread 24→20, Alcohol 16→18, Cloth 14→12 (Canned holds
    // 20). +Book 5 (the librarian's promise): ONLY the havens carry books —
    // the safe shelves are where a paper archive would have been rescued
    // from, which makes the librarian's trade a trip to the shelters, not
    // a corner-shop buy. Paid by Bread 20→17 and Water 24→22; seven rows
    // sum to 100 exactly. General/Mall/Industrial/Wild are byte-frozen
    // (the legacy 4-type guarantee sits on General alone).
    {ItemType::Water, 22}, {ItemType::Bread, 17}, {ItemType::CannedFood, 20},
    {ItemType::Alcohol, 18}, {ItemType::Cloth, 12}, {ItemType::Herb, 6},
    {ItemType::Book, 5},
}; // 100
constexpr LootRow kLootWild[] = {
    // +Herb 20 (content batch): wasteland thickets ARE the herb patch —
    // clearing Wild zones is the poultice/bandage farm. Paid by Plank
    // 28→24, Cloth 24→20, Alcohol 20→16, Metal 14→6; Bread holds at 14 —
    // six rows sum to 100 exactly; every OTHER table is byte-frozen.
    {ItemType::Plank, 24}, {ItemType::Cloth, 20}, {ItemType::Herb, 20},
    {ItemType::Alcohol, 16}, {ItemType::Bread, 14}, {ItemType::MetalParts, 6},
}; // 100
static_assert(kLootGeneral[1].weight == 30 && kLootGeneral[3].weight == 10,
              "the General table must keep the legacy 35/30/25/10 cuts");

// Every table must total EXACTLY 100 (the roll is %100 — a wrong total
// would silently re-weight or leave rolls unreachable). Pinned AFTER the
// content batch touched Wild/Shelter, so future edits fail at compile time.
static_assert(kLootGeneral[0].weight + kLootGeneral[1].weight +
                      kLootGeneral[2].weight + kLootGeneral[3].weight == 100 &&
                  kLootWild[0].weight + kLootWild[1].weight +
                      kLootWild[2].weight + kLootWild[3].weight +
                      kLootWild[4].weight + kLootWild[5].weight == 100 &&
                  kLootShelter[0].weight + kLootShelter[1].weight +
                      kLootShelter[2].weight + kLootShelter[3].weight +
                      kLootShelter[4].weight + kLootShelter[5].weight +
                      kLootShelter[6].weight == 100,
              "loot tables must sum to exactly 100 (roll = %100)");

// Cumulative pick: `roll` in [0,100) walked against the table's weights.
template <std::size_t N>
ItemType rollLoot(const LootRow (&table)[N], int roll) {
    int cum = 0;
    for (std::size_t i = 0; i < N; ++i) {
        cum += table[i].weight;
        if (roll < cum)
            return table[i].type;
    }
    return table[N - 1].type; // unreachable while the table sums to 100
}

// The flavour's table. `roll` must be the room's (h1 >> 8) % 100.
// static: file-local like the kLoot*/rollLoot cluster it belongs to —
// -Wmissing-declarations flagged the accidental external linkage.
static ItemType lootTypeFor(LootFlavor f, int roll) {
    switch (f) {
        case LootFlavor::Industrial: return rollLoot(kLootIndustrial, roll);
        case LootFlavor::Mall:       return rollLoot(kLootMall, roll);
        case LootFlavor::Shelter:    return rollLoot(kLootShelter, roll);
        case LootFlavor::Wild:       return rollLoot(kLootWild, roll);
        case LootFlavor::General:    break;
    }
    // General: the cumulative form of the ORIGINAL branch chain — roll<35 →
    // Bread, <65 → CannedFood, <90 → Water, else Medkit. Same `roll`, same
    // cuts, byte-for-byte the old distribution.
    if (roll < 35) return ItemType::Bread;
    if (roll < 65) return ItemType::CannedFood;
    if (roll < 90) return ItemType::Water;
    return ItemType::Medkit;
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
            const District& dist = district(r / 5, c / 5); // clamped 0..24
            const DistrictTag tag = dist.tag;
            const LootFlavor flavor = dist.flavor;
            int n = static_cast<int>((h >> 3) % 3u); // 0..2 items/room
            if (tag == DistrictTag::Hazard) ++n;
            if (tag == DistrictTag::Safe && n == 0) n = 1;
            for (int i = 0; i < n; ++i) {
                const std::uint32_t h1 = hash32(h + static_cast<std::uint32_t>(i) * 7919u);
                const std::uint32_t h2 = hash32(h1);
                const int roll = static_cast<int>((h1 >> 8) % 100u);
                ItemType t = lootTypeFor(flavor, roll); // flavour table, same roll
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

// ═════════════════════════════════════════════════════════════════════════
// NPCs — survivors placed in the world.
// NPCs do not fight or drop loot: they are world-building — except the
// GUARD, who PACES a lane around his home because his line promises a
// patrol (npcPatrolPos below keeps that promise; every other survivor
// stands fast on their generation spot). Each has a
// name and up to four lines; talking again advances the line and wraps at
// the end, so a shelter keeps having something to say without a quest system.
//
// FIVE types, picked deterministically per safe room: a settler, a trader, a
// medic, a guard and a librarian. Each one hands out the piece of the world
// they would actually know (survival, trade, medicine, law, the past), which
// is how the lore reaches the player without a cutscene.
namespace {

constexpr NPCDialogue kNPCDialogue[] = {
    {"老定居者", "Old Settler",
      {"天黑之后外面不安全，别熬夜赶路。",
       "末日圣所？有人在广播里提过，没人回来证实。",
       "我在这片待了三年，进污染区的人多半没出来。",
       "水和食物永远别嫌多。"},
      {"It isn't safe out there after dark. Don't travel at night.",
       "Last Sanctuary? Somebody said it on the radio. Nobody came back "
       "to confirm it.",
       "Three years here. Most who walk into a hazard zone don't walk out.",
       "You can never carry too much water or food."},
      4},
    {"流浪商人", "Wandering Trader",
      {"有好东西就拿来换，我这儿什么都有点。",
       "武器保命，药品更保命。绷带别随便扔。",
       "污染区的货值钱，但拿命去换不划算。",
       "布和木板多囤些，永远用得上。"},
      {"Bring me something good to trade. I've got a bit of everything.",
       "A weapon saves your life; medicine saves it twice. Don't throw "
       "bandages away.",
       "Hazard-zone loot is worth a fortune, and not worth your life.",
       "Stockpile cloth and planks. You will always need them."},
      4},
    // Rule 1 (batch 12): line 1 is a wound-care AD, so it must name the
    // cure that EXISTS. Raw herbs are a Material (E refuses them) and the
    // pure-herb poultice never closes a wound — only the crafted bandage
    // does — so "herbs stop it" promised a path the game then refused.
    // The content battery pins the wording; the E2E pin proves the path.
    {"流浪医生", "Wandering Medic",
      {"受伤了？草药绷带能止血，但深伤还得靠医疗包。",
       "酒精消毒、草药敷伤，两样都别缺。",
       "夜里更容易受伤，别硬撑，回安全区。",
       "饿着跑不动，跑不动就活不长。"},
      {"Hurt? Herb bandages stop the bleeding, "
       "but a deep wound needs a medkit.",
       "Alcohol to clean it, herbs to dress it. Keep both.",
       "More people get hurt at night. Don't tough it out — get to a "
       "safe zone.",
       "Starving means you can't run. Can't run, don't last."},
      4},
    {"幸存者守卫", "Survivor Guard",
      {"这里是安全区，别带着家伙闹事。",
       "污染区那边有东西在动，别轻易进去。",
       "我每天巡逻，不让感染者混进来。",
       "需要帮忙？我大概帮不上什么大忙。"},
      {"This is a safe zone. Don't start trouble with that thing in "
       "your hand.",
       "Something moves in the hazard zones. Don't wander in casually.",
       "I walk the perimeter every day. No infected gets in.",
       "Need help? I probably can't offer much."},
      4},
    {"旧图书馆员", "Former Librarian",
      {"这里曾经有几十万本书，现在只剩纸浆。",
       "末日圣所那边据说还有个完整的图书馆。",
       "知识就是力量；现在，知识就是活着。",
       "找到完好的书就带给我，我拿食物换。"},
      {"This place held hundreds of thousands of books. Now it's pulp.",
       "They say the Last Sanctuary still has a whole library.",
       "Knowledge is power. These days it's survival.",
       "Bring me an intact book and I'll trade you food for it."},
      4},
};

constexpr int kNPCDialogueCount =
    static_cast<int>(sizeof(kNPCDialogue) / sizeof(kNPCDialogue[0]));

} // namespace

int npcDialogueCount() {
    return kNPCDialogueCount;
}

const NPCDialogue& npcDialogue(int id) {
    if (id < 0)
        id = 0;
    if (id >= kNPCDialogueCount)
        id = kNPCDialogueCount - 1;
    return kNPCDialogue[id];
}

void generateNPCs(std::vector<NPC>& out) {
    out.clear();
    out.reserve(24);

    // Safe districts only: havens are where people gather. Hazard zones are
    // there to kill you, Normal ones are empty streets — an NPC standing in
    // either would read as a bug, and the spawn room stays clear so the
    // player's first screen is not blocked by a stranger.
    for (int r = 0; r < ROOMS_N; ++r) {
        for (int c = 0; c < ROOMS_N; ++c) {
            if (r == 12 && c == 12)
                continue;
            if (district(r / 5, c / 5).tag != DistrictTag::Safe)
                continue;

            const std::uint32_t h =
                hash32(static_cast<std::uint32_t>(r * 131 + c + 0x9D1E));
            if ((h % 100u) >= 40u)
                continue; // ~40% of safe rooms hold someone

            // x/y start ON the home spot: the first updateNPCPatrol frame
            // walks a guard onto his lane from there, and everyone else
            // keeps these exact numbers forever (homeX/homeY are what the
            // building-avoidance band anchors on, so a pacing guard can
            // never be walked into a wall either).
            const float hx = static_cast<float>(c) * ROOM_PX + 100.f +
                             static_cast<float>(h % 600u);
            const float hy = static_cast<float>(r) * ROOM_PX + 100.f +
                             static_cast<float>((h >> 16) % 600u);
            out.push_back({static_cast<int>((h / 100u) % kNPCDialogueCount),
                           hx, hy, hx, hy, 0, false});
        }
    }
}

// ── The guard's patrol lane ───────────────────────────────────────────────
// Half-width: only the guard's dialogue claims a patrol ("I walk the
// perimeter every day"), so only he gets a lane — everyone else's amp is 0
// and npcPatrolPos then pins them to their home spot.
float npcPatrolAmp(const NPC& n) {
    return n.id == NPC_GUARD ? NPC_PATROL_PX : 0.f;
}

// The lane spot at clock phase `phase` — PURE (no state, no time source),
// so the same phase always paints the same px: a test, a save/load and the
// run loop can all compare against it directly. The lane is a triangle
// wave: home ± amp, turning at the ends, one out-and-back per
// NPC_PATROL_CYCLES of a day. A stable per-home hash offsets each guard's
// phase, so a district of guards never paces in lockstep (which would read
// as a bug, not a patrol).
sf::Vector2f npcPatrolPos(const NPC& n, float phase) {
    const float amp = npcPatrolAmp(n);
    if (amp <= 0.f)
        return {n.homeX, n.homeY};
    const float off =
        static_cast<float>(hash32(static_cast<std::uint32_t>(
                                      static_cast<int>(n.homeX)) ^
                                  0x9A7Du) %
                           1000u) /
        1000.f;
    const float u =
        (phase + off) * static_cast<float>(NPC_PATROL_CYCLES);
    const float f = u - std::floor(u);            // 0..1 inside one lap
    const float tri = 1.f - 2.f * std::fabs(2.f * f - 1.f); // -1..1, ends at ±1
    return {n.homeX + amp * tri, n.homeY};
}

// ═════════════════════════════════════════════════════════════════════════
// Chests — the world's loot, in containers.
// Same rolls, same tables, same determinism as the old floor spawns: what
// changed is only the DELIVERY. A room that used to scatter N items now
// holds one chest with those N items inside, so the economy is untouched
// and the floor stops reading as debris.

int chestFreeSlot(const Chest& chest) {
    for (int i = 0; i < CHEST_SLOTS; ++i)
        if (chest.slots[static_cast<std::size_t>(i)].count == 0)
            return i;
    return -1;
}

bool chestAdd(Chest& chest, ItemType t, int count) {
    if (count <= 0)
        return false;
    const ItemDef& d = itemDef(t);
    // Weapons never merge (durability lives on the instance) — the same rule
    // Inventory::add follows, so two bats are two cells.
    if (d.category != ItemCategory::Weapon) {
        for (ItemStack& st : chest.slots) {
            if (st.count > 0 && st.type == t && st.count < STACK_MAX) {
                const int room = STACK_MAX - st.count;
                if (count <= room) {
                    st.count += count;
                    return true;
                }
            }
        }
    }
    if (count > 1)
        return false; // callers pass 1; refuse rather than split silently
    const int i = chestFreeSlot(chest);
    if (i < 0)
        return false;
    chest.slots[static_cast<std::size_t>(i)] = {t, 1, d.durability};
    return true;
}

void generateChests(std::vector<Chest>& out) {
    out.clear();
    out.reserve(64);

    for (int r = 0; r < ROOMS_N; ++r) {
        for (int c = 0; c < ROOMS_N; ++c) {
            if (r == 12 && c == 12)
                continue; // spawn room gets its own chest below

            const std::uint32_t h =
                hash32(static_cast<std::uint32_t>(r * 131 + c + 0x5EED));
            const District& dist = district(r / 5, c / 5);
            const DistrictTag tag = dist.tag;
            const LootFlavor flavor = dist.flavor;

            int n = static_cast<int>((h >> 3) % 3u); // 0..2 items/room
            if (tag == DistrictTag::Hazard)
                ++n;
            if (tag == DistrictTag::Safe && n == 0)
                n = 1;
            if (n <= 0)
                continue; // nothing in this room: no empty chest clutter

            Chest chest;
            chest.x = static_cast<float>(c) * ROOM_PX + 100.f +
                      static_cast<float>(h % 600u);
            chest.y = static_cast<float>(r) * ROOM_PX + 100.f +
                      static_cast<float>((h >> 16) % 600u);
            for (int i = 0; i < n; ++i) {
                const std::uint32_t h1 =
                    hash32(h + static_cast<std::uint32_t>(i) * 7919u);
                const int roll = static_cast<int>((h1 >> 8) % 100u);
                ItemType t = lootTypeFor(flavor, roll);
                if (tag == DistrictTag::Safe && t == ItemType::Medkit)
                    t = ItemType::Water; // havens stock sustenance, not kits
                chestAdd(chest, t, 1);
            }
            out.push_back(std::move(chest));
        }
    }

    // Spawn room: ONE chest holding the old starter kit, right where the kit
    // used to lie (just above the player), so the first thing a new run does
    // is open something — the container teaches itself.
    {
        constexpr float C = 12.5f * ROOM_PX;
        Chest kit;
        kit.x = C - 60.f;
        kit.y = C - 150.f;
        for (ItemType t : {ItemType::Bread, ItemType::Bread, ItemType::Bread,
                           ItemType::CannedFood, ItemType::Water,
                           ItemType::Medkit})
            chestAdd(kit, t, 1);
        out.push_back(std::move(kit));
    }
}

// ── The daily airdrop crate ─────────────────────────────────────────────
// The contract lives in items.hpp (position proof, 06:00→06:00 lifetime);
// this is the mechanics: a PURE day→room hash (no state, no save field —
// the loader finds the crate by position), a prune that keeps the world at
// exactly one crate, and contents that refill ONLY when a crate is created.

sf::Vector2f airdropPos(int day) {
    // Day alone picks the room: same day → same room on every platform and
    // build (uint32 math), which is exactly what position-based lookup and
    // pruning need. The multiplier/XOR just decorrelate day from room.
    const std::uint32_t h =
        hash32(static_cast<std::uint32_t>(day) * 0x9E3779B9u ^ 0x517CC1B7u);
    const int r = static_cast<int>(h % static_cast<std::uint32_t>(ROOMS_N));
    const int c = static_cast<int>((h >> 8) % static_cast<std::uint32_t>(ROOMS_N));
    return {static_cast<float>(c) * ROOM_PX + AIRDROP_LOCAL_X,
            static_cast<float>(r) * ROOM_PX + AIRDROP_LOCAL_Y};
}

// The compass the HUD chip paints with. Pure: two positions in, three
// numbers out — no state, no clock, no crate lookup, so a test (and the
// renderer) can both derive the same arrow from the same world.
AirdropBearing airdropBearing(sf::Vector2f from, sf::Vector2f to) {
    const float dx = to.x - from.x;
    const float dy = to.y - from.y;

    // atan2(dx, −dy): screen y is DOWN, so −dy points north. That single
    // sign IS the whole convention — with +dy the bearing still "works" but
    // north reads 180°, every arrow points the wrong way, and no test that
    // only checks lengths would notice. atan2 returns (−180°, 180°]; bearings
    // live in [0°, 360°).
    // Standing ON the crate (dx = dy = 0) is handled before atan2, because
    // atan2(+0, −0) is π by IEEE-754's signed-zero rule — the arrow would
    // claim "south" while the label says "here". Directionless means 0°.
    float deg = 0.f;
    if (dx != 0.f || dy != 0.f) {
        deg = std::atan2(dx, -dy) * (180.f / 3.14159265358979323846f);
        if (deg < 0.f)
            deg += 360.f;
    }

    // The cell test (floor, not truncation) is the map's own room math: the
    // label says "here" exactly when the crate shares your room.
    const auto cell = [](float v) { return static_cast<int>(std::floor(v / ROOM_PX)); };
    const bool sameRoom =
        cell(from.x) == cell(to.x) && cell(from.y) == cell(to.y);
    // Two cells apart can still be 2 px across the seam, so a non-zero
    // distance is floored up to ONE room: rooms == 0 ⟺ sameRoom, and the
    // label can never claim "here" for a crate one step across the border.
    const int rooms =
        sameRoom
            ? 0
            : std::max(1, static_cast<int>(
                              std::lround(std::sqrt(dx * dx + dy * dy) /
                                          static_cast<float>(ROOM_PX))));
    return {deg, rooms, sameRoom};
}

std::string airdropLabel(Lang lang, const AirdropBearing& b, int guards) {
    std::string s;
    if (lang == Lang::ZH) {
        if (b.sameRoom)
            s = "空投 · 本房间";
        else
            s = "空投 · " + std::to_string(b.rooms) + " 房间外";
    } else {
        if (b.sameRoom)
            s = "Airdrop · same room";
        else
            s = "Airdrop · " + std::to_string(b.rooms) +
                (b.rooms == 1 ? " room away" : " rooms away");
    }
    // The threat, appended only when there IS one: guards == 0 (not yet
    // revealed, cleared, or a haven day) must produce byte-identical text
    // to the original label — the chip's baseline wording is a pinned
    // contract, and an empty suffix would silently rewrite every check.
    if (guards > 0) {
        s += lang == Lang::ZH
                 ? " · " + std::to_string(guards) + " 守卫"
                 : " · " + std::to_string(guards) +
                       (guards == 1 ? " guard" : " guards");
    }
    return s;
}

namespace {

// The crate's contents: the three survival meters' currencies (food, water,
// meds) plus ONE bonus picked by the day's hash — half tools, half raw
// material. The trip is the price (daylight + night risk across up to 25
// rooms), so the reward speeds the crafting loop up without ever replacing
// it: nothing here is a weapon, and nothing here removes a reason to craft.
void fillAirdropChest(Chest& c, int day) {
    const std::uint32_t h =
        hash32(static_cast<std::uint32_t>(day) ^ 0xA17E10A5u);
    for (int i = 0; i < 2; ++i)
        chestAdd(c, ItemType::Bread, 1);
    for (int i = 0; i < 2; ++i)
        chestAdd(c, ItemType::Water, 1);
    chestAdd(c, ItemType::Medkit, 1);
    switch ((h >> 3) % 4u) {
    case 0:
        chestAdd(c, ItemType::Molotov, 1); // a tool for tonight
        break;
    case 1:
        chestAdd(c, ItemType::Rattle, 1); // …or a way around it
        break;
    case 2:
        chestAdd(c, ItemType::MetalParts, 1); // …or stock for the bench
        chestAdd(c, ItemType::MetalParts, 1);
        break;
    default:
        chestAdd(c, ItemType::Cloth, 1);
        chestAdd(c, ItemType::Cloth, 1);
        break;
    }
}

// Exact float match on purpose: positions are pure functions of `day`, so
// equality is bit-stable, and NO generated chest can sit on an airdrop spot
// (their bands stop at local x 700+26 < 752) — a match can only be a crate.
bool isAirdropAt(const Chest& c, const sf::Vector2f& p) {
    return c.x == p.x && c.y == p.y;
}

} // namespace

void syncAirdropChest(std::vector<Chest>& out, int day) {
    // 1. Prune every OTHER day's crate. Skipping `d == day` (and, when the
    //    day has a spot, any position equal to it) is what keeps a looted
    //    box looted: two days CAN share a room, and the live crate must
    //    never be eaten by its neighbour's prune.
    const bool hasDay = day > 0;
    const sf::Vector2f keep =
        hasDay ? airdropPos(day) : sf::Vector2f{-1.f, -1.f};
    for (int d = 1; d <= WIN_DAYS + 1; ++d) {
        if (d == day)
            continue;
        const sf::Vector2f p = airdropPos(d);
        if (hasDay && p.x == keep.x && p.y == keep.y)
            continue; // same room as the live crate: leave it alone
        out.erase(std::remove_if(out.begin(), out.end(),
                                 [&](const Chest& c) { return isAirdropAt(c, p); }),
                  out.end());
    }
    if (!hasDay)
        return; // no crate today: pruning was the whole job

    // 2. Create it only if missing — an existing crate keeps its contents,
    //    which is the entire looted-state contract (no save field needed).
    for (const Chest& c : out)
        if (isAirdropAt(c, keep))
            return;
    Chest c;
    c.x = keep.x;
    c.y = keep.y;
    fillAirdropChest(c, day);
    out.push_back(std::move(c));
}

// ── Solid world entities (chests + survivors) ───────────────────────────
bool blockedByWorldEntities(const std::vector<Chest>& chests,
                            const std::vector<NPC>& npcs,
                            float l, float t, float r, float b,
                            float cl, float ct, float cr, float cb) {
    const auto hits = [&](float ex, float ey) {
        const float er = ex + ITEM_BOX, eb = ey + ITEM_BOX;
        if (!(l < er && r > ex && t < eb && b > ey))
            return false; // the proposed box does not reach it
        // Already inside it? Then it must not pin us — walking OUT is free,
        // which is why this asks about the CURRENT box rather than refusing
        // outright.
        return !(cl < er && cr > ex && ct < eb && cb > ey);
    };
    for (const Chest& c : chests)
        if (hits(c.x, c.y))
            return true;
    for (const NPC& n : npcs)
        if (hits(n.x, n.y))
            return true;
    return false;
}

// ── Whole-stack transfers (container screen) ────────────────────────────
template <typename Slots>
bool moveStackIntoSlots(Slots& slots, ItemStack& src) {
    if (src.count <= 0)
        return false;
    const ItemDef& d = itemDef(src.type);
    if (d.category == ItemCategory::Weapon) {
        // One weapon, one cell, durability carried over verbatim.
        for (ItemStack& st : slots)
            if (st.count == 0) {
                st = src;
                src = ItemStack{};
                return true;
            }
        return false;
    }

    // A stack's durability describes only its front item. Preserve a worn
    // front in its own slot before merging or splitting the fresh remainder.
    if (d.durability > 0 && src.durability < d.durability) {
        ItemStack* empty = nullptr;
        for (ItemStack& st : slots)
            if (st.count == 0) {
                empty = &st;
                break;
            }
        if (!empty)
            return false;
        *empty = {src.type, 1, src.durability};
        if (--src.count == 0) {
            src = ItemStack{};
            return true;
        }
        src.durability = d.durability;
    }

    int left = src.count;
    for (ItemStack& st : slots) {
        if (left <= 0)
            break;
        if (st.count > 0 && st.type == src.type && st.count < STACK_MAX) {
            const int room = std::min(left, STACK_MAX - st.count);
            st.count += room;
            left -= room;
        }
    }
    for (ItemStack& st : slots) {
        if (left <= 0)
            break;
        if (st.count == 0) {
            st = {src.type, std::min(left, STACK_MAX), src.durability};
            left -= st.count;
        }
    }
    const bool all = (left == 0);
    src.count = left; // leftovers stay in the source
    if (src.count == 0)
        src = ItemStack{};
    return all;
}

bool invMoveIn(Inventory& inv, ItemStack& src) {
    return moveStackIntoSlots(inv.slots, src);
}

bool chestMoveIn(Chest& chest, ItemStack& src) {
    return moveStackIntoSlots(chest.slots, src);
}

// ── Minecraft slot semantics ────────────────────────────────────────────
void slotClick(ItemStack& slot, ItemStack& held, bool rightButton) {
    const auto isWeapon = [](ItemType t) {
        return itemDef(t).category == ItemCategory::Weapon;
    };
    // A lifetime item's `durability` is its FRONT stick's remaining fuel; all
    // other sticks in the stack are fresh. Two rules keep that model exact:
    //   • moving the front OUT of a stack (right-take-half / place-one) makes
    //     the next stick the front, so the old stack's front is FULL again;
    //   • only a FULL front may be merged INTO another stack. Merging a
    //     partially burned front would promote it to "fresh" in the result
    //     (the model cannot represent two fronts), i.e. conjure fuel. Such a
    //     merge is refused instead; the stack can still be placed whole in an
    //     empty cell, swapped, or burned down.
    const auto lifetimeMax = [](ItemType t) {
        return itemDef(t).durability;
    };
    const auto frontFull = [&](ItemType t, int dur) {
        return lifetimeMax(t) <= 0 || dur >= lifetimeMax(t);
    };
    const bool slotFull = slot.count > 0;
    const bool heldEmpty = held.count == 0;

    if (rightButton) {
        if (heldEmpty) {
            if (!slotFull)
                return;
            // Take HALF, rounded up (MC's right-click in the inventory).
            const int take = isWeapon(slot.type) ? 1 : (slot.count + 1) / 2;
            held = {slot.type, take, slot.durability};
            slot.count -= take;
            if (slot.count == 0) {
                slot = ItemStack{};
            } else if (lifetimeMax(slot.type) > 0) {
                // The front stick left with `held`; the next stick is fresh.
                slot.durability = lifetimeMax(slot.type);
            }
            return;
        }
        // Placing ONE.
        if (!slotFull) {
            slot = {held.type, 1, held.durability};
            if (--held.count == 0) {
                held = ItemStack{};
            } else if (lifetimeMax(held.type) > 0) {
                // The front stick was placed; the remainder's front is fresh.
                held.durability = lifetimeMax(held.type);
            }
            return;
        }
        if (slot.type == held.type && !isWeapon(slot.type) &&
            slot.count < STACK_MAX &&
            frontFull(held.type, held.durability)) {
            ++slot.count;
            if (--held.count == 0)
                held = ItemStack{};
            return;
        }
        return;
    }

    // LEFT button.
    if (heldEmpty) {
        if (!slotFull)
            return;
        held = slot;
        slot = ItemStack{};
        return;
    }
    if (!slotFull) {
        slot = held;
        held = ItemStack{};
        return;
    }
    if (slot.type == held.type && !isWeapon(slot.type)) {
        if (!frontFull(held.type, held.durability))
            return; // would conjure fuel — see the header rule
        const int room = STACK_MAX - slot.count;
        const int move = std::min(room, held.count);
        slot.count += move;
        held.count -= move;
        if (held.count == 0)
            held = ItemStack{};
        return;
    }
    // Different types (or weapons): SWAP, so a full hand can always be
    // exchanged with what is under it.
    std::swap(slot, held);
}

namespace {

// One body behind the two gatherSameType overloads (bag and chest are
// different std::array types but the rule is identical — see items.hpp).
// The merge direction is slotClick's: `held` is the TARGET and keeps its own
// front, every SOURCE slot is incoming and must be FRESH (slotClick's
// `frontFull(held.type, held.durability)` guards its incoming stack the same
// way) — a worn front behind a carried one cannot be represented and would
// burn as fresh, i.e. conjure fuel. The FIRST source becomes the carried
// front as-is (any wear is legal there: it IS the front now).
template <typename Slots>
bool gatherImpl(Slots& slots, int begin, int end, ItemType type,
                ItemStack& held) {
    const ItemDef& d = itemDef(type);
    if (d.category == ItemCategory::Weapon)
        return false; // durability lives on the instance: never gathers
    // Clamp the span: `slots` is a fixed array and the callers pass its
    // bounds, but this is a pure function the tests poke directly — an
    // out-of-range [begin,end) must be empty, not undefined behaviour.
    begin = std::max(begin, 0);
    end   = std::min(end, static_cast<int>(slots.size()));
    // TYPE guard: the carried stack is the TARGET, so a foreign item on the
    // cursor must abort rather than absorb the sweep (a Bread+Water stack
    // would pass every later check and be un-placeable — the one thing
    // slotClick's whole model forbids).
    if (held.count > 0 && held.type != type)
        return false;
    const int lifetime = d.durability;
    bool any = false;
    for (int i = begin; i < end; ++i) {
        if (held.count >= STACK_MAX)
            return any; // MC: up to a full stack, never past it
        ItemStack& st = slots[static_cast<std::size_t>(i)];
        if (st.count <= 0 || st.type != type)
            continue;
        if (held.count > 0 && lifetime > 0 && st.durability < lifetime)
            continue; // worn incoming front — would be promoted to fresh
        const int take = std::min(STACK_MAX - held.count, st.count);
        if (take <= 0)
            break;
        if (held.count == 0)
            held = st; // first source's front becomes the carried front
        else
            held.count += take; // held's own front stays (nothing conjured)
        st.count -= take;
        if (st.count == 0)
            st = ItemStack{};
        any = true;
    }
    return any;
}

} // namespace

bool gatherSameType(Inventory& inv, int begin, int end, ItemType type,
                    ItemStack& held) {
    return gatherImpl(inv.slots, begin, end, type, held);
}

bool gatherSameType(Chest& chest, int begin, int end, ItemType type,
                    ItemStack& held) {
    return gatherImpl(chest.slots, begin, end, type, held);
}

// ── Buildings ───────────────────────────────────────────────────────────
// Placement rules, in order: skip the spawn room (the opening frame must stay
// empty), keep 1-in-4 rooms, keep off the room's walls, keep clear of loot and
// survivors. Everything is hashed from the room coordinates, so the same world
// produces the same buildings every run.

const char* buildingNameZh(int kind) {
    switch (kind) {
        case BK_HOME:      return "民居";
        case BK_SHOP:      return "杂货铺";
        case BK_CLINIC:    return "诊所";
        case BK_WAREHOUSE: return "仓库";
        case BK_WORKSHOP:  return "工坊";
        case BK_CHAPEL:    return "礼拜堂";
        default:           return "建筑";
    }
}

const char* buildingNameEn(int kind) {
    switch (kind) {
        case BK_HOME:      return "House";
        case BK_SHOP:      return "General Store";
        case BK_CLINIC:    return "Clinic";
        case BK_WAREHOUSE: return "Warehouse";
        case BK_WORKSHOP:  return "Workshop";
        case BK_CHAPEL:    return "Chapel";
        default:           return "Building";
    }
}

const char* buildingConditionNameZh(int condition) {
    switch (condition) {
        case BCOND_STOCKED:   return "囤满";
        case BCOND_RANSACKED: return "被搜空";
        case BCOND_BURNT:     return "烧毁";
        case BCOND_INTACT:
        default:              return "完好";
    }
}

const char* buildingConditionNameEn(int condition) {
    switch (condition) {
        case BCOND_STOCKED:   return "Stocked";
        case BCOND_RANSACKED: return "Ransacked";
        case BCOND_BURNT:     return "Burnt";
        case BCOND_INTACT:
        default:              return "Intact";
    }
}

// How much of the building survived. The district shifts the odds (hazard
// blocks burn, safe blocks are kept), so the map's danger level and its ruins
// tell the same story. Every condition still gets its signature cache — the
// place's identity never changes, only how much was left behind. A stocked
// place is the rare top end: barricaded early and never opened, so it is
// concentrated in Safe blocks and impossible in Hazard ones (min roll 18).
static BuildingCondition conditionFor(DistrictTag tag, std::uint32_t pick) {
    int roll = static_cast<int>(pick % 100u);
    if (tag == DistrictTag::Hazard)
        roll += 18; // fire and scavengers hit the dangerous blocks hardest
    else if (tag == DistrictTag::Safe)
        roll -= 14; // somebody still boards these windows
    roll = std::clamp(roll, 0, 99);
    if (roll < 6)
        return BCOND_STOCKED;
    if (roll < 58)
        return BCOND_INTACT;
    if (roll < 85)
        return BCOND_RANSACKED;
    return BCOND_BURNT;
}

// One guaranteed cache per archetype, so the first thing you find inside says
// what the building was FOR. Every entry is durability-free (food, cloth,
// medicine, parts): chestAdd cannot create a weapon/torch with valid fuel, so
// weapons stay craft-only.
int buildingSignatureLoot(int kind, ItemType* out, int cap) {
    if (out == nullptr || cap <= 0)
        return 0;
    ItemType sig[2] = {ItemType::Bread, ItemType::Water};
    switch (kind) {
        case BK_HOME:
            sig[0] = ItemType::Bread;     sig[1] = ItemType::Water;     break;
        case BK_SHOP:
            sig[0] = ItemType::Cloth;     sig[1] = ItemType::Bread;     break;
        case BK_CLINIC:
            sig[0] = ItemType::Medkit;    sig[1] = ItemType::Bandage;   break;
        case BK_WAREHOUSE:
            sig[0] = ItemType::Plank;     sig[1] = ItemType::Cloth;     break;
        case BK_WORKSHOP:
            sig[0] = ItemType::MetalParts; sig[1] = ItemType::Plank;    break;
        case BK_CHAPEL:
            sig[0] = ItemType::Bandage;   sig[1] = ItemType::Herb;      break;
        default:
            return 0;
    }
    const int n = cap < 2 ? cap : 2;
    for (int i = 0; i < n; ++i)
        out[i] = sig[i];
    return n;
}

// Which weight table an archetype's ordinary chests use. District identity is
// what you walk THROUGH; the building's own nature is what you loot, so a
// warehouse in a Mall block still pays industrial stock.
static LootFlavor buildingLootFlavor(int kind) {
    switch (kind) {
        case BK_SHOP:      return LootFlavor::Mall;
        case BK_CLINIC:
        case BK_CHAPEL:    return LootFlavor::Shelter;
        case BK_WAREHOUSE:
        case BK_WORKSHOP:  return LootFlavor::Industrial;
        case BK_HOME:
        default:           return LootFlavor::General;
    }
}

// District-coherent archetypes: an industrial block should not be lined with
// chapels, and a safe haven should not be all warehouses. The `pick` hash
// still varies the exact building (and weights the duplicate rows), while the
// district decides the palette of possibilities. All six kinds occur across
// the 25 districts, which the content test pins.
static BuildingKind kindForFlavor(LootFlavor f, std::uint32_t pick) {
    static constexpr BuildingKind general[3] = {
        BK_HOME, BK_SHOP, BK_CHAPEL};
    static constexpr BuildingKind industrial[3] = {
        BK_WAREHOUSE, BK_WORKSHOP, BK_WAREHOUSE};
    static constexpr BuildingKind mall[3] = {
        BK_SHOP, BK_HOME, BK_CLINIC};
    static constexpr BuildingKind shelter[3] = {
        BK_CLINIC, BK_CHAPEL, BK_HOME};
    static constexpr BuildingKind wild[3] = {
        BK_HOME, BK_WAREHOUSE, BK_CHAPEL};
    const std::uint32_t i = pick % 3u;
    switch (f) {
        case LootFlavor::Industrial: return industrial[i];
        case LootFlavor::Mall:       return mall[i];
        case LootFlavor::Shelter:    return shelter[i];
        case LootFlavor::Wild:       return wild[i];
        case LootFlavor::General:    break;
    }
    return general[i];
}

void generateBuildings(std::vector<Building>& out,
                       const std::vector<Chest>& chests,
                       const std::vector<NPC>& npcs) {
    out.clear();
    for (int r = 0; r < ROOMS_N; ++r) {
        for (int c = 0; c < ROOMS_N; ++c) {
            if (r == 12 && c == 12)
                continue; // spawn room: nothing blocks the first step
            const std::uint32_t h = hash32(static_cast<std::uint32_t>(r) * 73856093u ^
                                           static_cast<std::uint32_t>(c) * 19349663u ^
                                           0xB01D1u);
            if ((h >> 4) % 100u >= 25u)
                continue; // ~1 in 4 rooms

            Building b;
            const District& dist = districtAtRoom(r, c);
            b.kind = static_cast<int>(kindForFlavor(dist.flavor, h >> 12));
            b.condition = static_cast<int>(conditionFor(dist.tag, h >> 20));
            b.layout = static_cast<int>((h >> 6) % BK_LAYOUTS); // three rooms

            // Interior margin: walls are 16 px and the door needs room too.
            const float roomX = static_cast<float>(c) * ROOM_PX;
            const float roomY = static_cast<float>(r) * ROOM_PX;
            const float span  = ROOM_PX - 2.f * (WALL_THICK + 60.f);
            b.x = roomX + WALL_THICK + 60.f +
                  static_cast<float>((h >> 16) % static_cast<unsigned>(span - BUILDING_W));
            b.y = roomY + WALL_THICK + 60.f +
                  static_cast<float>((h >> 8) % static_cast<unsigned>(span - BUILDING_H));

            const auto hits = [&](float ox, float oy, float ow, float oh) {
                return b.x < ox + ow && b.x + BUILDING_W > ox &&
                       b.y < oy + oh && b.y + BUILDING_H > oy;
            };
            bool clash = false;
            for (const Chest& ch : chests)
                if (hits(ch.x - 24.f, ch.y - 24.f, ITEM_BOX + 48.f, ITEM_BOX + 48.f))
                    clash = true;
            for (const NPC& n : npcs) {
                // Survivors are cleared with a 24 px margin — and a guard's
                // margin is taken around his whole LANE (home ± amp), not
                // his current spot, so pacing can never walk him into a
                // building the generator thought it had avoided.
                const float amp = npcPatrolAmp(n);
                if (hits(n.homeX - 24.f - amp, n.homeY - 24.f,
                         ITEM_BOX + 48.f + 2.f * amp, ITEM_BOX + 48.f))
                    clash = true;
            }
            if (clash)
                continue;                 // give up this room rather than overlap
            out.push_back(std::move(b));
        }
    }
}

// Interior contents: four hand-placed spots per archetype AND layout. Spot 0
// is the signature cache (always present); the seed and the building's
// condition decide how many of the other three exist (see
// generateBuildingInterior), so two warehouses are not identical but every one
// still contains something worth crossing the room for. Positions were chosen
// against buildInteriorWalls(): no chest box overlaps a wall, and the
// bottom-centre exit corridor stays walkable.
struct BuildingSpot { float x; float y; };
constexpr BuildingSpot kBuildingSpots[BK_COUNT][BK_LAYOUTS][4] = {
    {   // HOME
        // L-shaped bedroom wall: bedroom / living room / hall / upper nook
        {{640.f, 220.f}, {170.f, 200.f}, {220.f, 560.f}, {400.f, 180.f}},
        // Hall wall with a doorway: four corners around it
        {{150.f, 120.f}, {640.f, 140.f}, {600.f, 600.f}, {150.f, 600.f}},
        // Studio: partition across the top, bedroom above, kitchen below
        {{400.f, 140.f}, {160.f, 380.f}, {660.f, 300.f}, {250.f, 480.f}},
    },
    {   // SHOP
        // Back stockroom / front shelf / aisle / counter
        {{690.f, 180.f}, {180.f, 190.f}, {250.f, 330.f}, {250.f, 520.f}},
        // Vertical shelf runs: back aisles / front corners
        {{320.f, 190.f}, {540.f, 190.f}, {150.f, 620.f}, {650.f, 620.f}},
        // Central island counter: front case / two side aisles / back corner
        {{400.f, 180.f}, {180.f, 240.f}, {620.f, 240.f}, {620.f, 540.f}},
    },
    {   // CLINIC
        // Centre exam bay / side bays / supply corner
        {{400.f, 110.f}, {120.f, 110.f}, {660.f, 110.f}, {180.f, 300.f}},
        // Curtained side bays / lower ward corners
        {{160.f, 300.f}, {620.f, 300.f}, {160.f, 520.f}, {620.f, 520.f}},
        // Two left consultation rooms, open ward right of the divider
        {{140.f, 140.f}, {560.f, 140.f}, {300.f, 420.f}, {660.f, 420.f}},
    },
    {   // WAREHOUSE
        // Office corner / crate lane / stack / back aisle
        {{700.f, 320.f}, {280.f, 200.f}, {470.f, 190.f}, {300.f, 430.f}},
        // Crate canyons: back corners / front corners
        {{200.f, 140.f}, {620.f, 140.f}, {200.f, 500.f}, {620.f, 500.f}},
        // Long shelf rows: centre aisle / two side aisles / lower aisle
        {{400.f, 220.f}, {140.f, 260.f}, {660.f, 260.f}, {400.f, 470.f}},
    },
    {   // WORKSHOP
        // Central bench / side benches / floor rack
        {{330.f, 240.f}, {170.f, 260.f}, {620.f, 260.f}, {300.f, 480.f}},
        // U of benches: rack slots / front benches
        {{200.f, 320.f}, {600.f, 320.f}, {170.f, 610.f}, {610.f, 610.f}},
        // L of benches: top bench / rack corner / two floor racks
        {{400.f, 200.f}, {660.f, 220.f}, {200.f, 500.f}, {520.f, 520.f}},
    },
    {   // CHAPEL
        // Altar / left pew / right pew / back pew
        {{400.f, 200.f}, {150.f, 220.f}, {650.f, 220.f}, {200.f, 560.f}},
        // Side altar, side aisles: back corners / front corners
        {{120.f, 200.f}, {650.f, 200.f}, {120.f, 620.f}, {650.f, 620.f}},
        // Transept: altar front / two side chapels / crossing
        {{400.f, 160.f}, {200.f, 280.f}, {600.f, 280.f}, {400.f, 460.f}},
    },
};
static_assert(static_cast<int>(BK_COUNT) ==
                  static_cast<int>(sizeof(kBuildingSpots) /
                                   sizeof(kBuildingSpots[0])),
              "every BuildingKind needs its own spot rows");
static_assert(sizeof(kBuildingSpots[0]) / sizeof(kBuildingSpots[0][0]) ==
                  BK_LAYOUTS,
              "every archetype has exactly BK_LAYOUTS authored layouts");

void generateBuildingInterior(Building& b, int districtSeed) {
    b.chests.clear();
    const int kind = (b.kind >= 0 && b.kind < BK_COUNT) ? b.kind : BK_HOME;
    const int cond =
        (b.condition >= 0 && b.condition < BCOND_COUNT) ? b.condition
                                                        : BCOND_INTACT;
    const int layout =
        (b.layout >= 0 && b.layout < BK_LAYOUTS) ? b.layout : 0; // bad → 0
    const std::uint32_t h = hash32(static_cast<std::uint32_t>(
        static_cast<int>(b.x) * 31 + static_cast<int>(b.y) * 17 + districtSeed));

    // Containers left behind, by condition: a barricaded place was never
    // opened (4), an intact one was not picked over yet (3..4), a ransacked
    // one lost a spot (2..3), and a burnt shell keeps only the signature cache
    // and one more (2). Spot 0 is ALWAYS used, so the archetype's promise
    // survives any condition.
    int used = 3 + static_cast<int>(h % 2u); // intact: 3..4
    if (cond == BCOND_STOCKED)
        used = 4;                            // stocked: every spot still full
    else if (cond == BCOND_RANSACKED)
        used = 2 + static_cast<int>(h % 2u); // 2..3
    else if (cond == BCOND_BURNT)
        used = 2;                            // signature + one
    bool keep[4] = {true, false, false, false}; // spot 0 = signature
    int others[3] = {1, 2, 3};
    const int shift = static_cast<int>((h >> 8) % 3u);
    std::rotate(others, others + shift, others + 3);
    for (int i = 0; i < used - 1; ++i)
        keep[others[i]] = true;

    ItemType sig[2] = {ItemType::Bread, ItemType::Water};
    const int sigCount = buildingSignatureLoot(kind, sig, 2);

    for (int i = 0; i < 4; ++i) {
        if (!keep[i])
            continue;
        Chest c;
        c.x = kBuildingSpots[kind][layout][i].x;
        c.y = kBuildingSpots[kind][layout][i].y;
        const std::uint32_t hc = hash32(h ^
            (static_cast<std::uint32_t>(i) * 2654435761u));
        const int roll = static_cast<int>((hc >> 8) % 100u);
        chestAdd(c, lootTypeFor(buildingLootFlavor(kind), roll), 1);
        if ((hc >> 20) % 3u == 0)
            chestAdd(c, ItemType::Cloth, 1); // spare rag in any archetype
        if (i == 0) {
            for (int s = 0; s < sigCount; ++s)
                chestAdd(c, sig[s], 1);
            // Stocked means nobody ever got in: the signature cache pays one
            // extra item from the building's own flavour table. Durability
            // items never appear there (weapons stay craft-only).
            if (cond == BCOND_STOCKED)
                chestAdd(c, lootTypeFor(buildingLootFlavor(kind),
                                        static_cast<int>(hash32(hc ^ 0x9E3779B9u) %
                                                         100u)), 1);
        }
        b.chests.push_back(std::move(c));
    }
    b.cleared = false;
}

bool blockedByBuildings(const std::vector<Building>& buildings,
                        float l, float t, float r, float b,
                        float cl, float ct, float cr, float cb) {
    for (const Building& bd : buildings) {
        const float br = bd.x + BUILDING_W, bb = bd.y + BUILDING_H;
        if (!(l < br && r > bd.x && t < bb && b > bd.y))
            continue;
        // Already inside it (loaded save / placed underfoot): driving out is
        // always allowed, same rule as chests and survivors.
        if (cl < br && cr > bd.x && ct < bb && cb > bd.y)
            continue;
        return true;
    }
    return false;
}
