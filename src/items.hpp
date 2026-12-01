#pragma once

#include "survival.hpp" // Survival (use effects)

#include <SFML/Graphics/Color.hpp>
#include <SFML/Graphics/Rect.hpp>

#include <array>
#include <cstdint>
#include <string>  // airdropLabel
#include <vector>

// ── Items & inventory ────────────────────────────────────────────────
// Minimal survival loop: items spawn on the floor of every room, are
// auto-picked-up by walking over them, stack into a 9-slot hotbar and are
// consumed with E (select with 1..9). Food/water values mirror Minecraft
// wiki figures (bread 5/6, steak 8/12.8); water/medkit are our own.
//
// ItemType is an on-disk enum (save `slot`/`gitem` lines store its
// int value): APPEND ONLY — new items go before Count, existing values are
// never reordered or removed (save.hpp rule 2), and save readers gate the
// accepted range per format version.
enum class ItemType { Bread = 0, CannedFood, Water, Medkit,
                     // ── step B: crafting materials (append-only) ──
                     Cloth, Plank, MetalParts, Alcohol,
                     // ── step C: melee weapons (append-only) ──
                     Bat, IronPipe, Knife,
                     // ── step D: crafted results (append-only) ──
                     Bandage, Torch,
                     // ── content batch: herb-craft line (append-only) ──
                     Herb,     // Material: looted only (Wild/Shelter tables)
                     Poultice, // Consumable, heal 4 — craft output only
                     // ── content batch 2: rope → spear line (append-only) ──
                     Rope,       // Material: the first craft whose INPUT is a craft
                     Spear,      // Weapon: the reach pick, pays for it in damage
                     Antiseptic, // Consumable, heal 7 — the herb line's alcohol answer
                     // ── combat prep: the placed trap (append-only, v17) ──
                     BearTrap,   // Placeable: E outdoors sets it, one use
                     // ── combat prep: the placed fire (append-only, v18) ──
                     Campfire,   // Placeable: outdoor night light, burns fuel
                     // ── combat prep: the thrown patch (append-only, v19) ──
                     Molotov,    // Throwable: E throws it toward `dir`, burns
                     // ── diversion: the thrown rattle (append-only, v20) ──
                     Rattle,     // Throwable: E rings it, the room diverts
                     // ── the librarian's promise (append-only, v22) ──
                     Book,       // Material: Shelter loot, the librarian's trade
                     Count };

// The item categories are dispatched, never branched on by name:
// Consumable → useSelected, Placeable → Game::placeTrap (campfire/bear
// trap — set down), Throwable → Game::throwMolotov / Game::throwRattle
// (spent the moment it leaves your hand), Weapon/Material → craft and swing
// paths. A new category is a new E branch in game_input plus a new
// craftRowStats verb; every consumer below switches on the category, so the
// compiler finds them all (see the static_asserts in items.cpp).
enum class ItemCategory { Consumable, Material, Weapon, Placeable, Throwable };

// What an item IS, behaviorally — read by useSelected() (only Consumables
// can be consumed with E), and by the hotbar/pickup UI for presentation
// (step C adds the weapon stats lookup here). Static data, never serialized:
// the save file stores only ItemType's value, so this enum may evolve freely.

struct ItemDef {
    const char* nameZh;
    const char* nameEn;
    ItemCategory category;     // Consumable | Material | Weapon (see above)
    sf::Color   color;          // fallback square when no texture loaded
    float hungerRestore;    // MC food points (Consumable)
    float hungerSaturation; // MC saturation gained (Consumable)
    float thirstRestore;
    float thirstSaturation;
    float heal;             // HP restored (Consumable)
    // ── Weapon stats (0 / not used for Consumable & Material) ──
    // damage per hit, melee range (px), swing cooldown (s), durability
    // hits until the item breaks. Per-weapon balance lives HERE in the
    // kItemDefs table (items.cpp), beside the consumable effects — the same
    // data-driven spot; config.hpp only holds the SHARED knobs
    // (WEAPON_DURABILITY_PER_HIT, and the empty-hand PLAYER_ATTACK_*).
    // Task 4: durability > 0 also means LIFETIME — the torch reuses the
    // same field as burn fuel (TORCH_START_DUR, save v7's slot `dur` rules;
    // recipe outputs at kItemDefs durability = fresh fuel on craft).
    float damage;
    float range;
    float cooldown;
    int   durability;
};

// The single item table — one row per ItemType, in enum order, living in
// items.cpp as a constexpr array (items.hpp keeps only the query).
// Reading it through this function keeps every call site unchanged.
const ItemDef& itemDef(ItemType t);

constexpr int    HOTBAR_SLOTS = 9;   // the bottom row: the only slots you can USE from
// Backpack: 27 more slots (3 rows of 9), Minecraft-style. They hold Items
// but are NOT usable in place — a weapon or a medkit must be moved into the
// hotbar first, which is what makes the hotbar a decision instead of a
// formality. `selected` (and therefore useSelected / the swing) only ever
// points INTO the hotbar.
constexpr int    BACKPACK_SLOTS = 27;
constexpr int    INV_SLOTS      = HOTBAR_SLOTS + BACKPACK_SLOTS; // 36
constexpr int    STACK_MAX    = 64; // MC stack size
constexpr float  ITEM_BOX     = 26.f; // drawn size in world px (square)
constexpr float  ITEM_PICKUP_TOL = 6.f; // pickup slightly reaches out

struct ItemStack {
    // Value equality: tests compare whole chest/bag contents, and the save
    // round-trip asserts "the slots came back", not just the types.
    friend bool operator==(const ItemStack&, const ItemStack&) = default;

    ItemType type = ItemType::Bread;
    int      count = 0;        // 0 ⇒ empty slot
    // Weapon durability — hits left until the item breaks (step C). Lives
    // on the STACK because a weapon IS a one-count stack (never merges;
    // add() caps weapons at count 1). Consumables/materials keep their
    // ItemDef default of 0 (meaningless there). Serialized from save format
    // v5; older files read the type default.
    int      durability = 0;
};

struct Inventory {
    // 0..8 = hotbar, 9..35 = backpack. One flat array on purpose: every
    // existing scanner (crafting, save round-trip, pickup) already walks
    // `slots`, so growing the bag needed no second container to keep in sync.
    std::array<ItemStack, INV_SLOTS> slots{};
    int selected = 0; // hotbar cursor, 0..8

    // Stack into an existing partial pile of the same type, else the first
    // free slot. Returns false when the inventory can't take it (full) —
    // the caller must then leave the item on the ground.
    // Step C: WEAPONS NEVER MERGE (one weapon = one slot = one instance,
    // because durability lives on the stack) and enter at full durability.
    bool add(ItemType t, int durability);

    // Step C: spend weapon durability after a connected swing.
    // `hits` = enemies the swing struck (each pays
    // WEAPON_DURABILITY_PER_HIT — the spec's "每次命中 -1"; a miss costs
    // nothing). Returns true when the weapon BROKE (stack emptied); a
    // non-weapon or empty slot is a no-op returning false — never touches
    // consumables or materials.
    bool consumeDurability(int slot, int hits);
};

struct GroundItem {
    ItemType type = ItemType::Bread;
    float x = 0.f; // world px, top-left of the drawn box
    float y = 0.f;
    int durability = 0;
};

// Deterministic world loot: the same rooms always hold the same items,
// across runs and platforms. Room (12,12) — the spawn room — always
// carries a starter kit so the loop is playable from second zero.
void generateGroundItems(std::vector<GroundItem>& out);

// ── NPCs ────────────────────────────────────────────────────────────────
// Static NPCs placed in the world. Each NPC has a fixed position, a name,
// and dialogue lines that cycle as the player talks to them. NPCs do not
// move, fight, or drop loot — they are pure world-building / flavor.

// kNPCDialogue row indices — NPC::id IS this table's index (the generated
// world picks a row per room). Named because two contracts now key off it:
// only the WANDERING TRADER deals (npcTradeOffer), and the screenshot hook
// has to FIND that trader in a generated world.
enum NpcType {
    NPC_SETTLER = 0,
    NPC_TRADER  = 1, // the one NPC whose dialogue carries a real offer
    NPC_MEDIC   = 2,
    NPC_GUARD   = 3,
    NPC_LIBRARIAN = 4,
};

struct NPCDialogue {
    const char* nameZh;     // NPC name (Chinese)
    const char* nameEn;     // NPC name (English)
    const char* linesZh[4]; // dialogue lines (Chinese), up to 4
    const char* linesEn[4]; // dialogue lines (English), up to 4
    int         lineCount;  // how many lines are valid (1..4)
};

struct NPC {
    int  id = 0;      // index into kNPCDialogue table
    float x = 0.f;    // world px, top-left of the drawn box — LIVE: a guard
                      // paces his lane (npcPatrolPos), everyone else never
                      // changes it, so the talk/collision surfaces read x/y
    float y = 0.f;
    float homeX = 0.f; // generation spot: the lane centre a guard paces around
    float homeY = 0.f; // (and the ONLY spot a non-guard ever has)
    int   line = 0;   // current dialogue line shown to player
    bool  talked = false; // player has talked to this NPC at least once
    float patrolT = -1.f; // guard lane phase (clock-driven); -1 = not synced yet
};

int npcDialogueCount();              // how many NPC types exist
const NPCDialogue& npcDialogue(int id); // dialogue for NPC type `id`

// Deterministic NPC placement: same rooms always get the same NPCs.
// Safe districts (Shelter etc.) always get at least one NPC; Hazard
// districts never do. Spawn room (12,12) never gets an NPC.
void generateNPCs(std::vector<NPC>& out);

// ── The guard's patrol lane ───────────────────────────────────────────────
// npcPatrolAmp is the lane half-width a survivor paces: NPC_PATROL_PX for
// a guard, 0 for everyone else (only that line promises a patrol).
// npcPatrolPos is the exact spot on the lane at clock phase `phase` — a
// PURE function (same inputs, same px, forever), which is what lets a
// save/load, a screenshot and a test all agree on where he is.
float         npcPatrolAmp(const NPC& n);
sf::Vector2f  npcPatrolPos(const NPC& n, float phase);

// ── Chests ──────────────────────────────────────────────────────────────
// World loot lives in CHESTS, not on the floor: a scattered bread loaf reads
// as debris, a chest reads as "someone put this here".
//
// A chest is a 36-SLOT container with the same stack model as the player's
// bag (type + count + durability). It has to be stacks, not a bare list of
// items: putting a 64-stack of bread into a chest must take ONE cell, not
// sixty-four.
constexpr int CHEST_SLOTS = 36;

struct Chest {
    float x = 0.f; // world px, top-left of the drawn box
    float y = 0.f;
    std::array<ItemStack, CHEST_SLOTS> slots{};

    bool empty() const {
        for (const ItemStack& st : slots)
            if (st.count > 0)
                return false;
        return true;
    }
};

// Deterministic chest placement + contents: same rooms, same chests, same
// loot — the flavour tables that used to scatter floor items now fill these.
// The spawn room gets ONE chest holding the old starter kit.
void generateChests(std::vector<Chest>& out);

// First free cell, or -1 when the chest is full. Used by the transfer code
// and by generation.
int chestFreeSlot(const Chest& chest);

// Put `count` items into the chest, merging into a matching stack when
// possible. Returns false when there is no room.
bool chestAdd(Chest& chest, ItemType t, int count);

// Move a whole stack from `src` into `inv`, PRESERVING durability (a worn bat
// must not arrive at full life — that would be a free repair). Empties `src`
// on success and returns true; leaves it untouched and returns false when the
// destination cannot take everything.
bool invMoveIn(Inventory& inv, ItemStack& src);

// Same, into a chest. Weapons land in their own cell; everything else merges
// into a matching stack first.
bool chestMoveIn(Chest& chest, ItemStack& src);

// ── Minecraft slot semantics (the container screens) ────────────────────
// `slot` is the clicked cell, `held` is the stack on the cursor. The rules,
// exactly as the game everyone knows does them:
//
//   LEFT, held empty      → pick the whole stack up
//   LEFT, held has items  → place all / merge up to STACK_MAX / swap if the
//                           types differ (a swap is what makes "put this
//                           down and take that" one gesture)
//   RIGHT, held empty     → pick up HALF, rounded up
//   RIGHT, held has items → place exactly ONE (into an empty cell or onto a
//                           matching stack)
//
// Weapons never merge and always travel as count 1 with their durability, so
// two bats stay two cells no matter how they are clicked.
void slotClick(ItemStack& slot, ItemStack& held, bool rightButton);

// ── Double-click gather (MC: "grabs up to a full stack") ──────────────────
// Pull the scattered stacks of ONE item onto the cursor, from either or both
// containers, until `held` reaches STACK_MAX — the exact ceiling slotClick's
// `room = STACK_MAX - slot.count` assumes, so this can never mint a stack
// that cannot be placed back.
//
// `begin` (inclusive) / `end` (exclusive) walk ONE contiguous span of the
// container's own slots (the bag and the chest are separate overloads of the
// same rule, so each walks `Inventory::slots` or `Chest::slots` directly);
// the container screen calls it on the bag, the chest, or both. Order is
// forward, so a front stack merges first and a partially burned torch front
// never joins a fresher one (no free fuel). Weapons never gather: durability
// lives on the instance (slotClick's rule).
//
// Returns true iff `held` actually gained anything — the caller plays the
// click sound only then, so a double-click on an empty region is silent.
bool gatherSameType(Inventory& inv, int begin, int end, ItemType type,
                    ItemStack& held);
bool gatherSameType(Chest& chest, int begin, int end, ItemType type,
                    ItemStack& held);

// ── Buildings ───────────────────────────────────────────────────────────
// An enterable structure on open ground. The camera is ROOM-SNAPPED (it shows
// exactly one 800x800 room), so the interior is one screen by construction:
// step inside and the whole map IS the interior.
constexpr float BUILDING_W  = 150.f;
constexpr float BUILDING_H  = 116.f;
constexpr float INTERIOR_PX = 800.f;        // one screen, walls included
constexpr float INTERIOR_DOOR_W = 120.f;    // exit gap in the interior's wall
constexpr float WORKBENCH_HALF = 22.f;     // workshop repair station half-size
constexpr float SHOP_COUNTER_HALF = 24.f;  // shop barter counter half-size
constexpr float SALVAGE_PRESS_HALF = 24.f; // warehouse salvage press half-size
constexpr float CHAPEL_ALTAR_HALF = 24.f;  // chapel vigil altar half-size
constexpr float TRIAGE_COT_HALF   = 24.f;  // clinic triage cot half-size

// ── Building archetypes ────────────────────────────────────────────────
// Six readings, not three colour swaps. Each kind owns an exterior silhouette
// (roof, door, signage), an interior partition vocabulary, a floor palette and
// a guaranteed "signature" cache — so walking into a chapel is a different act
// from walking into a warehouse. Values are stored in Building::kind and,
// like every generated field, rebuilt from the room hash each run: no save
// format change.
enum BuildingKind {
    BK_HOME = 0,   // pitched roof, L-shaped flat, food cache
    BK_SHOP,       // awning + storefront, shelf aisles + stockroom
    BK_CLINIC,     // flat roof + cross, exam bays, medkit cache
    BK_WAREHOUSE,  // corrugated flat roof, crate maze, plank cache
    BK_WORKSHOP,   // vented roof, central bench, parts cache
    BK_CHAPEL,     // steeple + tall windows, altar + pews, bandage cache
    BK_COUNT
};

// Authored interior plans per archetype. Three, not two: two rooms of the same
// kind still repeated too often across a 50-day run. The plan index comes from
// the room hash and is never serialized (same rule as kind and condition).
constexpr int BK_LAYOUTS = 3;

const char* buildingNameZh(int kind);
const char* buildingNameEn(int kind);

// ── Building condition ─────────────────────────────────────────────────
// The second axis of variety, and the one the player reads from OUTSIDE:
// the same archetype can be stocked (barricaded, never picked over), intact,
// ransacked (already stripped, boarded windows) or burnt out (charred shell,
// collapsed roof). Condition decides how much loot is left (4 + a bonus item /
// 3..4 / 2..3 / 2 containers) and how the room looks — the partition layout,
// the exit and the signature cache never change, so a burnt clinic is still a
// clinic and still pays its medkit. Derived from the same room hash as the
// kind and never serialized: no save change.
enum BuildingCondition {
    BCOND_INTACT = 0, // still standing, nothing taken
    BCOND_STOCKED,    // barricaded before the fall: never picked over
    BCOND_RANSACKED,  // stripped by earlier scavengers
    BCOND_BURNT,      // fire took it
    BCOND_COUNT
};

const char* buildingConditionNameZh(int condition);
const char* buildingConditionNameEn(int condition);

// The archetype's guaranteed cache: 0..2 item types written to `out` and the
// count returned. The FIRST chest of every interior always contains these, so
// a clinic always pays a medkit and a workshop always pays parts.
int buildingSignatureLoot(int kind, ItemType* out, int cap);

struct Building {
    float x = 0.f;   // footprint top-left, world px
    float y = 0.f;
    int   kind = 0;  // BuildingKind (BK_HOME..BK_CHAPEL) — see above
    int   condition = BCOND_INTACT; // BuildingCondition — see above
    // Which authored interior arrangement this building uses
    // (0 .. BK_LAYOUTS-1). Same room hash as kind/condition, never serialized:
    // a loaded save rebuilds the same rooms.
    int   layout = 0;

    // Interior loot. Stored ON the building (not regenerated per entry) so
    // walking out and back in cannot respawn it.
    std::vector<Chest> chests;
    bool cleared = false; // all interior loot taken
};

// Deterministic placement: ~1 in 4 non-spawn rooms, never overlapping a chest,
// a survivor or the room's walls. Same world every run.
void generateBuildings(std::vector<Building>& out,
                       const std::vector<Chest>& chests,
                       const std::vector<NPC>& npcs);

// Interior chests for one building (positions are fixed, so the room reads the
// same every visit). Called once, when the building is first entered.
void generateBuildingInterior(Building& b, int districtSeed);

// ── The daily airdrop crate ────────────────────────────────────────────────
// One supply crate per run-day, dropped at 06:00 and cleared when the NEXT
// dawn lands (so a crate lives exactly 06:00 → 06:00). It exists to give the
// scavenge-craft loop a destination: the box is far from wherever you are,
// the trip costs daylight and night risk, and the map (Tab) is how you find
// it — never a free lunch, always a reason to leave the room you're in.
//
// The spot is the room-top RIGHT corner (local 752, 40), and that number is
// a proof, not a taste: every generator's footprint band stops short of it —
// buildings occupy local x ≤ 724 (76 + span − BUILDING_W + BUILDING_W),
// world chests and survivors sit in [100, 700] + ITEM_BOX ≤ 726 — so the
// crate can never overlap a structure, can never be unreachable, and NO
// generated chest can ever land on an airdrop position. That last property
// is what lets syncAirdropChest prune by position without a tag in the save.
sf::Vector2f airdropPos(int day);

// Room-local corner the crate always lands on (see the proof above):
// x is past every footprint band, y is above them all.
constexpr float AIRDROP_LOCAL_X = 752.f;
constexpr float AIRDROP_LOCAL_Y = 40.f;

// Makes `out` hold EXACTLY `day`'s crate: every other day's crate is pruned
// and the wanted one is filled if missing. Idempotent — a crate already
// present keeps its contents, so a looted box stays looted across a
// save/load (the caller only re-syncs when the day actually changes).
// day <= 0 means "no crate": nothing is added, every crate is pruned.
void syncAirdropChest(std::vector<Chest>& out, int day);

// ── HUD compass read-out for today's crate ─────────────────────────────────
// The top-right indicator is DERIVED, never stored: every frame it is
// recomputed from two positions (the player and airdropPos(day)), so there
// is nothing to save, load or re-sync — a save round-trip cannot desync it.
//   deg       compass bearing: degrees CLOCKWISE from north, and north is UP
//             (screen y grows downward) → 0 = north, 90 = east, 180 = south.
//             Exactly the angle a north-pointing arrow is rotated by, and
//             exactly what the Tab map's own orientation implies.
//   rooms     Euclidean distance in whole room cells — the map's unit, so
//             the chip and the map grid speak the same numbers.
//   sameRoom  both positions in the same ROOM_PX cell ⟺ rooms == 0. Without
//             it, opposite corners of ONE room (up to 1131 px apart) would
//             round to "1 room away" and the label could never say "here".
struct AirdropBearing {
    float deg;
    int   rooms;
    bool  sameRoom;
};
AirdropBearing airdropBearing(sf::Vector2f from, sf::Vector2f to);

// The chip's single line of text, bilingual and singular-aware ("1 room"
// vs "12 rooms"). Lives beside the bearing on purpose: the wording is part
// of the same contract the arithmetic is, so a test pins both — rewriting
// the label is a behaviour change, not a paint change.
// `guards` is airdropGuardsLeft's count: 0 appends NOTHING (the pre-change
// wording is pinned as-is, so a fresh run's chip cannot drift), and above
// zero the line grows the threat — "· 2 守卫" / "· 1 guard" — singular in
// EN like the room count already is.
std::string airdropLabel(Lang lang, const AirdropBearing& b, int guards);

// The interior partition for one archetype/layout, in 0..INTERIOR_PX screen
// space. Always includes the four perimeter walls with the bottom-centre exit
// gap; the archetype then adds its own furniture/walls. Each archetype owns
// BK_LAYOUTS authored arrangements (see BK_LAYOUTS), so the same kind of
// building is never the same room every time. Shared by the simulation
// (collision) and the renderer (drawing), so what blocks you is what you see.
void buildInteriorWalls(int kind, int layout, std::vector<sf::FloatRect>& out);

// Solid world entities: would the box [l,r]x[t,b] enter a chest or a survivor
// that the CURRENT box [cl,cr]x[ct,cb] is not already inside?
//
// The "already inside" half is what keeps anyone from being wedged: the rule
// is "you cannot walk INTO it", not "you cannot exist in it" — a save loaded
// on top of a chest, or an entity placed under the player, must still let them
// walk out. Pure, so the collision harness can pin it without a display.
bool blockedByWorldEntities(const std::vector<Chest>& chests,
                            const std::vector<NPC>& npcs,
                            float l, float t, float r, float b,
                            float cl, float ct, float cr, float cb);

// Same rule for buildings (a solid footprint). Kept separate so the existing
// call sites and their tests did not have to grow a parameter.
bool blockedByBuildings(const std::vector<Building>& buildings,
                        float l, float t, float r, float b,
                        float cl, float ct, float cr, float cb);

// ── Wound dressings ─────────────────────────────────────────────────────// Which consumables CLOSE a bleeding wound when used: a bandage, an
// antiseptic and the field medkit. A poultice only heals (herbal salve, not
// a closure), which keeps its cheap-herb identity and leaves the wound for
// the clinic. Pure, so the item harness can pin the table.
bool itemStopsBleeding(ItemType t);

// Consume one from the selected stack and apply its effect. MC rule: an
// item whose meter is already FULL cannot be used (nothing changes, no
// count is spent — same as "can't eat at full hunger" in vanilla). A wound
// dressing is the exception: at full HP with an open wound it still has a
// job, so the bleed state is part of the can-apply gate.
// Step B: NON-Consumables return false with NOTHING spent — the E handler's
// existing else-branch plays the generic Fail toast ("无法使用 / Can't use
// that"), so a material can never be eaten (crafting is its only use) and
// no upstream code changed. Returns false if nothing was consumed (empty
// slot, non-consumable, or already full).
bool useSelected(Inventory& inv, Survival& s);

// Is this item SET DOWN rather than used? The bear trap and the campfire
// today. E in the field calls Game::placeTrap for these; useSelected must
// never eat one, and pickup must never grab the armed result back off the
// floor. (The molotov shares the E-outdoors verb but not this category: it
// is spent the moment it is thrown — see Game::throwMolotov.)
bool itemPlaceable(ItemType t);

// Is this item THROWN rather than used? Only the molotov today. E in the
// field calls Game::throwMolotov for these; useSelected must never eat one,
// and pickup must never target the burning patch it becomes (the patch is
// scenery like an armed trap — see groundPickupIndex).
bool itemThrowable(ItemType t);

// ── Burning-patch geometry: ONE definition, three consumers ──────────────
// The circle you SEE is the circle that burns, the circle fire-shy bodies
// refuse to step into, and the circle the fire ring is drawn at. Damage
// (Game::updateFirePatches), avoidance (updateEnemies) and the draw all go
// through these two functions, so they can never drift apart (rule 1).
//
// `firePatchCircle` reports whether a ground item is a LIVE burning patch —
// molotov type with fuel left (durability > 0) — and, if so, writes its
// centre (the drawn box's centre) and radius. Anything else returns false
// and leaves the out-params untouched.
// `boxTouchesCircle` is the box-vs-circle overlap both callers share: the
// squared distance from the centre to the NEAREST box point, ≤ radius².
bool firePatchCircle(const GroundItem& g, float& cx, float& cy, float& radius);
bool boxTouchesCircle(float l, float t, float r, float b,
                      float cx, float cy, float radius);

// ── Workshop repair (a building service, not a crafted item) ────────────
// The workshop interior has a bench: standing at it and pressing E restores
// the SELECTED weapon to its full durability for one Metal Parts, no matter
// how worn it is. Weapons only — torch fuel stays a consumable lifetime, and
// consumables/materials are refused. One flat price keeps the choice simple:
// spend a loot material to keep a weapon instead of crafting another.
enum class RepairResult {
    Ok,          // durability restored, one Metal Parts consumed
    Nothing,     // selected hotbar slot is empty
    NotWeapon,   // selected stack is not a weapon
    AlreadyFull, // durability is already the item's maximum
    NoParts      // no Metal Parts anywhere in the inventory
};
RepairResult repairSelectedWeapon(Inventory& inv);

// The workshop bench station, in interior screen space (centre of a
// WORKBENCH_HALF-sized interaction square). Only BK_WORKSHOP has one; every
// other archetype returns false and leaves x/y untouched. Derived from
// kind/layout like the walls and chest spots, so it is never serialized.
bool buildingWorkbenchSpot(int kind, int layout, float& x, float& y);

// ── Shop barter (the second building service) ──────────────────────────
// An unattended counter in every GENERAL STORE: leave one kind of material,
// take one supply. The rate is per-building (derived from the building's
// position hash, like every other generated field) and the CONDITION moves
// the price — a stocked shop asks for less, a ransacked one for more, and a
// burnt shell has no counter at all. Nothing is stocked or depleted: this is
// a conversion service, so it needs no save field and unlimited visits do
// not create materials, they only trade them.
struct ShopTrade {
    bool     valid = false; // false: not a shop, or the counter burned
    ItemType pay = ItemType::Cloth;   // material handed over
    int      payCount = 0;
    ItemType get = ItemType::Bandage; // supply received
    int      getCount = 0;
};

// Deterministic offer for `b` (only BK_SHOP and not BCOND_BURNT are valid).
ShopTrade shopTradeOffer(const Building& b);

enum class ShopTradeResult {
    Ok,           // paid and received exactly once
    InvalidOffer, // no shop / burnt counter / malformed offer
    NoMaterials,  // the bag does not hold payCount of the material
    NoSpace       // output has no home; NO materials were consumed
};
// Atomic: either the material is spent and the output added, or the bag is
// untouched (the trade fits through the same fit-before-consume path as
// craftRecipe). The output enters at full durability, like a craft.
ShopTradeResult tradeAtShop(Inventory& inv, const ShopTrade& t);

// The wandering trader's offer, shown as a row inside the dialogue box and
// executed with T through the SAME tradeAtShop the counter uses. Valid ONLY
// for NPC_TRADER (every other survivor just talks), derived from the NPC's
// fixed position like every other generated field — so it needs no save
// field either. Rule 2, as laws the content gate pins: the outputs are
// single-use supplies the shop counter NEVER stocks (disjoint sets — the
// counter and the trader are two different shops, not one), and where a
// recipe exists the price sits strictly ABOVE crafting it in the same
// material (the trader is the convenience path, never the cheap one).
ShopTrade npcTradeOffer(const NPC& n);

// The librarian's ONE line that promised something ("bring me an intact
// book and I'll trade you food for it") now keeps it. Direction is the
// line's own: the player hands a book over and receives bread — read in the
// counter's vocabulary (pay → get: what leaves your bag → what enters it),
// so execution, receipt copy and the gold row are the SAME code path as the
// trader. Economy, pinned by the content gate:
//   * SOURCED: books can only be found (the Shelter loot tables) — there is
//     no recipe, no shop stock, nothing that mints them;
//   * EARNED: 1 book buys 2 bread (15 hunger / 12 satiety), strictly more
//     than the single forage a Shelter room rolls anyway (≤8 hunger) — the
//     detour into the havens must beat the room you already stand in;
//   * SPENT:  bread can never become a book, so the loop is a sink, never
//     an infinite food press (rule 2).
// One fixed deal for every librarian — the promise was spoken, and a
// per-room haggle would put words in their mouth. No save field: the bread
// is ordinary inventory the instant it lands.
ShopTrade librarianTradeOffer(const NPC& n);

// The barter counter station in interior screen space (centre of a
// SHOP_COUNTER_HALF-sized interaction square). Only an unburnt BK_SHOP has
// one, in every authored plan, clear of loot, walls and the exit lane.
bool buildingShopCounterSpot(int kind, int condition, int layout,
                             float& x, float& y);

// ── Warehouse salvage press (the third building service) ────────────────
// The warehouse's verb: scrap the SELECTED weapon and recover one unit of
// its frame material — Metal Parts for metal weapons (Iron Pipe, Knife),
// Plank for wooden ones (Bat, Spear). It is deliberately LOSSY: every
// weapon costs at least one unit of that same frame and usually more, so a
// craft-and-scrap loop can never mint material; what it buys is a partial
// refund for a weapon you would otherwise lose to wear.
//
// Durability does NOT change the yield. The choice is "keep this worn
// weapon or recycle it now", not "farm near-broken ones for more"; a weapon
// that actually breaks still returns nothing, which is the cost of waiting.
bool salvageYield(ItemType type, ItemType& material, int& count);

enum class SalvageResult {
    Ok,        // weapon removed, one frame material added
    Nothing,   // selected hotbar slot is empty
    NotWeapon  // selected stack is a consumable or material
};
// Scraps the selected weapon. The emptied slot is itself the output's home,
// so this can never fail for lack of space (no NoSpace state).
SalvageResult salvageSelectedWeapon(Inventory& inv, ItemType& material,
                                    int& count);

// The press station in interior screen space (centre of a
// SALVAGE_PRESS_HALF-sized interaction square). Only BK_WAREHOUSE has one,
// in every plan and every condition: a metal press survives the fire that
// took the stock. Clear of loot, walls and the exit lane.
bool buildingSalvageSpot(int kind, int layout, float& x, float& y);

// ── Chapel vigil altar (the fourth building service) ────────────────────
// The chapel's altar is where you keep a vigil: both survival meters pay
// for a burst of health (see keepVigil in survival.hpp for the rates). The
// station exists in every condition — a stone altar survives the fire — and
// in every authored plan, clear of loot, walls and the exit lane.
bool buildingChapelAltarSpot(int kind, int layout, float& x, float& y);

// ── Clinic triage cot (the clinic's second verb) ────────────────────────
// The clinic bed row is where a bleeding wound can be closed without
// spending a dressing: both survival meters pay for the treatment (see
// treatBleeding in survival.hpp). Only BK_CLINIC has a cot, in every plan,
// clear of loot, walls and the exit lane. Other archetypes return false.
bool buildingClinicTriageSpot(int kind, int layout, float& x, float& y);

// True ⇔ the SELECTED hotbar slot holds a torch (the 3e lantern pick and
// task 4's burn gate). A free function, not a Game member: both the render
// path and the window-less APOC_* harnesses call it.
bool torchHeld(const Inventory& inv);

// Task 5: the ENTIRE burn condition as a pure predicate — night (darkness
// strictly above the floor) AND selected. Extracted so APOC_TORCH_TEST can
// assert the four quadrants without updateTorchBurn()'s dt loop (the wall-dt
// accumulation is exactly what a fixed-window harness must not drive).
bool burnGate(float darkness, bool held);

// ── Crafting (step D) ─────────────────────────────────────────────────────
// FIXED recipe table — no free placement: each recipe lists its inputs
// (type, count)×2 — a count of 0 marks "no second ingredient" — and its
// single output (type, count). The table lives in items.cpp beside the item
// defs; this is only the query surface the panel and the tests consume.
struct RecipeInput { ItemType type; int count; };
struct Recipe { RecipeInput in[2]; ItemType out; int outCount; };

int recipeCount();                    // number of recipes (kRecipes in .cpp)
const Recipe& recipeAt(int idx);      // idx in [0, recipeCount())
bool canCraftRecipe(const Inventory& inv, const Recipe& r); // enough materials?
// Consume r's inputs from the WHOLE bag (hotbar + backpack) and add the
// output there too. Returns false and changes NOTHING when the materials
// aren't there (re-checked, so a stale panel selection can never half-craft)
// or the bag can't fit the result (the free/merge-slot scan runs BEFORE any
// consumption → inputs never burn). One scan scope for the predicate, the
// consumption and the output placement: canCraftRecipe() counts every slot,
// so the other two must as well, or the panel advertises a craft that eats
// ingredients and produces nothing.
bool craftRecipe(Inventory& inv, const Recipe& r);

// "Enough materials" VIEWS the craft panel draws and navigates BY — the
// single source for draw order, scroll cursor and click→row mapping, so the
// row under the pointer can never be a different recipe than the one the
// highlight covers.
int recipeVisibleCount(const Inventory& inv);
int recipeVisibleNth(const Inventory& inv, int nth); // -1 past the end

// Axis-aligned overlap of the player box and a ground item's box.
bool pickupOverlap(float px, float py, float halfW, float drawH,
                   const GroundItem& it);

// Index of the first ground item the player could PICK UP, or -1. Placement
// (an armed bear trap) is scenery: it overlaps like loot but must never be
// selected, or one trap could be picked back up and reused. Kept free and
// pure so the pickup hint, the grab loop and the harness share one rule.
int groundPickupIndex(const std::vector<GroundItem>& items, float px, float py,
                      float halfW, float drawH);

// Same test for an NPC: an NPC draws in the same ITEM_BOX square, so the
// "can I reach it" rule is identical to loot — one definition, no drift
// between what the pickup hint promises and what talking to an NPC needs.
bool pickupOverlap(float px, float py, float halfW, float drawH,
                   const NPC& npc);
