#pragma once

#include "config.hpp"    // Lang
#include "district.hpp"  // DistrictTag (SaveMeta.derived location)
#include "enemy.hpp"     // Enemy (whole zombie snapshot)
#include "items.hpp"     // Inventory, GroundItem
#include "survival.hpp"  // Survival (whole stats snapshot)

#include <filesystem>
#include <string>
#include <vector>

// ── Save / continue ─────────────────────────────────────────────────
// Rolling slot store (8 max), versioned UTF-8 text files (payload layout
// in save.cpp, slot-store mechanics in save_store.cpp).
//
// Format history:
//   v1 — original fields only (no day/night clock).
//   v2 — adds the `days` / `tod` lines after `lang` (visual day/night).
//   v3 — adds the `warn` line after `tod` (the per-night HUD "night is
//        coming" latch — Game::nightWarned_, so a load can't re-pop it).
//   v4 — no new LINES; the ItemType VALUE GATE widens 0..3 → 0..7 (step B
//        materials Cloth/Plank/MetalParts/Alcohol). A v1–3 slot naming
//        type ≥4 is still rejected: older builds can't represent those
//        items, so a "valid" read would silently mangle them into Bread.
//   v5 — step C weapons: the `slot` line gains a 4th field, durability
//        (`slot <i> <type> <count> <dur>`); the value gate widens to ≤10
//        (Bat/IronPipe/Knife). Readers of v≤4 see 3-field slot lines and
//        default dur=0 — legal there, because their type gate stops before
//        any weapon value exists (≤7), so a 0-dur weapon is impossible.
//   v6 — step D crafted results: the value gate widens to ≤12 (Bandage,
//        Torch) so a save holding craft output round-trips. No new lines —
//        the craft PANEL is transient UI like the browser's cursor (never
//        serialized): what matters on disk is the ITEMS it produced.
//   v7 — task 4: no new lines; the slot `dur` RULES widen — an ItemDef with
//        a real lifetime (durability > 0: weapons AND the burning torch)
//        may carry dur ∈ 1..max while count > 0 (count stays 1 for weapons,
//        the torch stacks so ONE member burns at a time). v≤6 files still
//        load: a pre-burn torch arrives with dur 0 and is filled to
//        TORCH_START_DUR on APPLY (updateSave bridge), i.e. exactly the
//        full torch those builds shipped. Non-lifetime items keep dur == 0
//        on every version.
//   v8 — content batch: the value gate widens to ≤14 (Herb, Poultice).
//        No lines, no rule changes: v7's gate is FROZEN on ItemType::Torch
//        (an old build reading a v8 file rejects a Poultice row instead of
//        coercing it — same contract the v4→v7 gates followed), and every
//        durability rule from v7 stands on every version.
//   v9 — content batch 2: the value gate widens to ≤17 (Rope, Spear,
//        Antiseptic). Still no lines: Rope/Antiseptic are ordinary stackable
//        materials/consumables, and the Spear is just another weapon with
//        durability, so the v7 `dur` rules already cover it. The v8 gate is
//        FROZEN on ItemType::Poultice for the same reason as before.
//   v10 — chests: a new `chests <n>` block plus one `chest <x> <y> <n> <type…>`
//        line per container, written after the ground list. v≤9 files have no
//        such block; the apply bridge rebuilds the containers from the
//        deterministic generator, so an old save still gets a lootable world.
//   v11 — the bag grows: 9 hotbar + 27 backpack slots, so `slot` lines go from
//        9 to 36. v≤10 files have 9 and the reader stops there; `selected`
//        still indexes the HOTBAR only (a weapon must be moved down to be used).
//   v12 — chests become 36-SLOT STACK containers (the same type/count/dur
//        model as the bag), so the container screen can hold a 64-stack in one
//        cell. The wire shape changes: `chest <x> <y> <used>` followed by
//        `used` rows of `cs <slot> <type> <count> <dur>`. v10/v11 files keep
//        their old bare-type list and arrive as one-item-per-cell stacks.
//   v13 — buildings are enterable: the only saved state is the CLEARED list
//        (`cleared <n> <id...>`), because the structures and their interiors
//        regenerate deterministically. Saving while indoors writes the
//        standing position OUTSIDE the door (an interior has no coordinates in
//        the world map).
//   v14 — ground items preserve instance durability (`gitem <type> <x> <y>
//        <dur>`). Older files had no ground-item durability; lifetime items
//        load at full durability, matching the behavior of those builds (a
//        pre-v14 torch on the floor was an endless torch).
//   v15 — the survival line carries `dehydrateTimer` as its last field (the
//        thirst meter's starvation-mirror accumulator). v≤14 files load with
//        0 — a fresh 4 s cycle, the only honest default for a rule those
//        builds did not have.
//   v16 — the survival line appends `bleedStacks` and `bleedTimer` (the
//        brute/elite wound). v≤15 files load with 0 stacks and 0 drain —
//        no wound, the only honest default for a rule those builds did not
//        have (the old gameplay had no bleeding to inherit).
//   v17 — no line changes: the bear trap (ItemType 18) is a normal item and
//        a normal ground row, so `gitem 18 …` round-trips through the v14
//        shape. The version exists to raise the VALUE GATE: a v≤16 slot may
//        not carry type 18, because those builds would have loaded it as
//        nothing (or read past the table).
//   v18 — same again for the campfire (ItemType 19): the `gitem 19 … <dur>`
//        row is the v14 shape with a fuelled `dur`; only maxTypeFor moves,
//        so a v≤17 file naming type 19 is rejected instead of mis-read.
//   v19 — same again for the molotov (ItemType 20): a BURNING PATCH is a
//        `gitem 20 … <dur>` row whose `dur` is its remaining fuel — the v14
//        wire again, but the item's ItemDef has no durability of its own
//        (an unthrown bottle is never on the floor), so the gitem reader
//        grows a Molotov case beside the fuel check; maxTypeFor also moves,
//        so a v≤18 file naming type 20 is rejected instead of mis-read.
//   v20 — no line changes AND no ground row: the rattle (ItemType 21) is
//        spent the moment it rings (its effect is runtime-only enemy state,
//        never serialized), so `gitem 21` cannot exist in an honest file.
//        Only maxTypeFor moves, so a v≤19 file naming type 21 is rejected
//        instead of mis-read — and a v19 file naming its OWN newest type,
//        the molotov 20, still has to load.
//   v21 — building INTERIORS are serialized (`bint <id>` then that many
//        `bch <n>` + `bs <slot> <type> <count> <dur>` rows — the interior's
//        chests, position and contents). v13 saved only the CLEARED list, so
//        a partially looted interior was regenerated FULL on the next load:
//        take one shelf, save, reload, the shelf refills — loot could be
//        farmed straight out of the save file, and the counter/salvage
//        economy printed "no restock" while the reload did exactly that.
//        The cleared list rides along unchanged (a fully looted building
//        still saves as a name, not as an empty chest list — same wire as
//        v13, so the reader keeps its shape). v≤20 files carry no `bint`
//        line: the interior a load has never seen is the one the lazy
//        generator builds on first entry, i.e. exactly what those builds
//        shipped; the next write upgrades the slot to v21.
//   v22 — the LIBRARIAN's promise: Book (ItemType 22) becomes a world item.
//        No line changes and no new block — a book lives in a chest (`cs`
//        row) or on the floor (`gitem` row), both existing wire. Only
//        maxTypeFor moves, so a v≤21 file naming type 22 is rejected
//        instead of mis-read — and a v21 file naming its OWN newest types
//        (rattle 21, molotov 20) still has to load. Books can only be FOUND
//        (the Shelter loot tables): no recipe, no shop stock, nothing that
//        mints one, so a pre-v22 save can never carry a book it didn't have.
// Readers accept every version from 1 up to SAVE_VERSION; a v1/v2 file
// loads with the fields added after its version at their SaveState
// defaults (v1 → days=1, timeOfDay=0; v1/v2 → nightWarned=false) — legacy
// saves upgrade for free on the next write.
// Any other version fails gracefully with the caller left untouched.
// The SLOT layout below carries no version of its own: it is filenames +
// optional PNGs around the unchanged payload, so SAVE_VERSION stays put.
//
// ── Slot store: <exe dir>/saves/<epoch>_<seq>.{apoc,png} ────────────
// Every write (manual save, periodic autosave, window-close checkpoint,
// spawn checkpoint) creates a NEW slot file pair; nothing overwrites in
// place. Names embed wall-clock epoch seconds (10 digits) + a monotonic
// per-write sequence (6 digits), strictly increasing even inside one
// second or across a backwards clock step — so filenames sort by write
// order lexicographically AND numerically. After every successful write
// the store prunes to SAVE_MAX_SLOTS: the OLDEST pair (.apoc + .png) is
// deleted, pure rolling — autosaves are not protected, manual saves are
// not protected (TOTK-style).
//
// Loading is READ-ONLY: loadSlot() never rewrites, reorders or deletes a
// slot; the next write simply appends a newer one. Death and "new game"
// clear the whole store (clearAll), preserving the old single-slot
// semantics of "a dead/abandoned run leaves nothing continuable".
//
// A legacy single-slot save.dat (same payload format, pre-slots) is
// migrated into the store on boot (slots::migrateLegacy) — byte-identical
// move, no version bump, the old file is removed.
//
// SaveState is a dumb snapshot of everything a run owns — no Game type and
// no game.hpp include, so this module stays testable in isolation. It
// deliberately omits state_/camera/pickupIdx_/attackNow_: the loader
// re-derives all of them (camera snapped to the player, pickup target
// recomputed on the first frame, attackNow_ starts false).
// (menuSel_ and pauseSel_ used to be listed here; they went with the keyboard
// cursor in 9975a80 — selection is the pointer now, so there is no cursor
// position to serialize.)
//
// The player is stored FLAT rather than as `Player` because Player::moving
// is input-derived and must never ride along in a save (updateGame
// recomputes it from the keys every frame). Survival, Inventory and
// GroundItem map 1:1 onto the format. Enemy does NOT: `alerted`, `bitOnce`,
// `bitThisFrame` and the rattle's `divert*` stamp are runtime-only, so a
// load rebuilds the body but resets its alert to "asleep", drops any ringing
// diversion and hands it a fresh first-contact mercy window — the same
// treatment a freshly spawned zombie gets.
// Format version written by this build. Readers accept every version from
// 1 up to this one (per-version upgrade path, see the format history above);
// any other version fails gracefully. Declared BEFORE SaveState so the struct
// can default its `version` field to it.
inline constexpr int SAVE_VERSION = 22;

struct SaveState {
    // ── Player (mirrors Player, minus `moving`) ──
    float playerX = 0.f;
    float playerY = 0.f;
    int   lastDirC = 0;
    int   lastDirR = 1;
    int   dir      = 0; // Dir,   0..3 (kept as int for the text format)
    int   frame    = 0; // Frame, 0..2 (ditto)
    float animTimer = 0.f;
    bool  stepToggle = false;

    Survival survival; // health, hunger, thirst, regen/starve/safe timers
    Inventory inv;     // selected + all 9 (type, count) slots

    // ── Combat / UI timers owned by Game ──
    float attackCd     = 0.f;
    float attackFlash  = 0.f;
    float hurtFlash    = 0.f;
    int   pickupTimer  = 0;
    float toastTimer   = 0.f;
    float bannerTimer  = 0.f;
    int   lastBlockR   = -1;
    int   lastBlockC   = -1;
    float hudAlpha     = 255.f;

    std::string toast; // may be empty and/or UTF-8

    // FULL vectors, never a diff against the generated world: world-gen has
    // already changed once today and saves must never couple to it.
    // Format version this state was READ from (SAVE_VERSION for a fresh
    // write). The apply bridge uses it to tell "v≤9 predates chests" apart
    // from "a v10 file whose chests are all empty", which an empty vector
    // alone cannot express.
    int version = SAVE_VERSION;

    std::vector<GroundItem> groundItems;
    // v10: the world's containers (position + what is still inside).
    std::vector<Chest> chests;
    // Building indices whose interior has been looted. Buildings themselves
    // are REGENERATED deterministically (same world every run); only "this one
    // is already emptied" has to survive, otherwise save/reload would refill
    // every interior and loot could be farmed.
    std::vector<int> clearedBuildings;
    // v21: buildings whose interior exists but is NOT fully cleared — the
    // PARTIALLY looted ones. Their chests travel verbatim so a save/load
    // cannot refill the shelf you already stripped (the cleared list alone
    // only covers buildings taken to zero). Keyed by building index, each
    // with its own chest list; an interior never seen before stays absent
    // and is generated lazily on first entry, exactly as before v21.
    struct Interior {
        int                id = -1; // index into Game's building list
        std::vector<Chest> chests;
    };
    std::vector<Interior> interiorBuildings;
    std::vector<Enemy>      enemies;

    Lang lang = Lang::ZH;

    // ── Day / night clock (added in save format v2) ──
    int   days      = 1;   // survival-days counter (day 1 = fresh run)
    float timeOfDay = 0.f; // [0,1), 0 = midnight; visual only for now

    // Has tonight's dusk HUD hint already fired? (format v3)
    // Serialized ON PURPOSE: the latch is per-night state — without it a
    // load at 20:40 (still inside the 20:30..21:00 window) would re-pop the
    // toast the player already saw. Cleared at the midnight wrap (next
    // night, next warning). v1/v2 files default to false — combined with
    // the window check in updateClock, an old save whose clock sits past
    // 21:00 stays silent forever (no false "nightfall soon" re-hint), and at
    // worst it shows one hint if it lands inside the window.
    bool  nightWarned = false;
};


// Rolling store bound: every successful write prunes the oldest slot pair
// until at most this many remain. Pure rolling — no slot class is exempt.
inline constexpr int SAVE_MAX_SLOTS = 8;

// Atomically write the snapshot (path.tmp → rename): a crash or a full disk
// can never leave a half-written .apoc slot behind. false = I/O failure.
bool saveWrite(const std::filesystem::path& path, const SaveState& s);

// Strict reader: magic/version, line order, enum ranges, sane counts and
// finite floats must ALL check out, or it returns false with `out`
// untouched. Anything after the final `end` line is ignored (forward
// compatibility). This is the PARSE-ONLY half of loading: it fills a
// SaveState and can never touch the Game (the apply half lives in Game).
bool saveRead(const std::filesystem::path& path, SaveState& out);

// ── Slot store (storage layer: files only, zero SFML render types) ──
// Consumed by Game (which owns the run state and the screenshots) and by
// the future load-browser UI via Game::listSaves()/loadSlot() — the
// documented UI-facing wrappers in game.hpp.
struct SaveMeta {
    // Slot id: full path of the .apoc payload (empty impossible — list()
    // only returns slots that parsed). Newest-first ordering already
    // applied. std::filesystem::path rather than std::string on purpose:
    // a narrow string round-trips through the OS code page on Windows, so
    // a save beside an exe in a non-ANSI directory (CJK, emoji) would
    // mangle at the first loadFromFile — the path travels whole instead.
    std::filesystem::path slotPath;
    // Companion world screenshot (.png with the same stem), or empty when
    // the slot has none (screenshot capture failed / not written yet) —
    // the UI shows a placeholder for those. Never dereferenced by the
    // store.
    std::filesystem::path pngPath;
    long long   epoch = 0;     // wall-clock seconds from the slot key
    int         day = 1;       // raw SaveState.days
    float       timeOfDay = 0.f; // raw SaveState.timeOfDay, [0,1)
    DistrictTag district = DistrictTag::Normal; // derived from saved x/y
    float       health = 0.f;  // raw Survival.health
    float       hunger = 0.f;  // raw Survival.hunger.level
    // Raw values only — no localization, no formatting: the browser UI
    // owns presentation (names, times, translated district labels).
};

namespace slots {
// Every loadable slot in `dir`, NEWEST FIRST, at most SAVE_MAX_SLOTS.
// A file that fails name-key parsing or strict saveRead validation is
// corrupt: it is SKIPPED, its .apoc AND .png are DELETED, one [slots] log
// line is printed, and the remaining slots are returned untouched.
std::vector<SaveMeta> list(const std::filesystem::path& dir);

// Append a brand-new slot for `s`, then prune to SAVE_MAX_SLOTS (oldest
// pair deleted, silent). Returns the written .apoc path, "" on I/O
// failure (on failure nothing is pruned — the store keeps its old state).
std::filesystem::path write(const std::filesystem::path& dir,
                            const SaveState& s);

// Legacy save.dat → first slot: the file is MOVED into `dir` under a fresh
// key (payload byte-identical, format/version untouched), the legacy
// .tmp half-write is dropped, then the usual prune. Returns the new slot
// path; "" = nothing to migrate (no legacy file) or I/O failure.
std::filesystem::path migrateLegacy(const std::filesystem::path& legacyFile,
                                    const std::filesystem::path& dir);

// ≥1 loadable slot? (garbage-named files don't count — they aren't slots.)
bool any(const std::filesystem::path& dir);

// Drop EVERY slot: .apoc + .png + stray .tmp, then the (now empty) dir.
// Used by death and new game — nothing continuable may survive.
void clearAll(const std::filesystem::path& dir);
} // namespace slots
