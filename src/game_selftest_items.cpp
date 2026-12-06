// ── APOC_ITEMS_TEST harness (its own file: one harness, one file) ─────────
// Step-B contracts: materials exist where the flavour tables say, the legacy
// loot rules survived the retab, E refuses materials without spending them,
// and a save format v4 round-trip carries material stacks + drops. Runs
// BEFORE the main loop; headless machines SKIP via main's exit 77.

#include "game.hpp"

#include "district.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream> // v6 slot surgery + writeNewSlot inspect (task 4)
#include <vector>

int Game::itemsSelfTest() {
    const auto have = [](const Inventory& iv, ItemType t) {
        int n = 0;
        for (const ItemStack& st : iv.slots)
            if (st.count > 0 && st.type == t)
                n += st.count;
        return n;
    };
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[items] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };

    // ── 1. Determinism: two back-to-back generations are field-identical ──
    // World loot now lives in CHESTS (the floor starts empty), so the law is
    // asserted on the containers: same rooms, same chests, same contents.
    std::vector<Chest> a, b;
    generateChests(a);
    generateChests(b);
    bool same = a.size() == b.size() && !a.empty();
    for (std::size_t i = 0; same && i < a.size(); ++i) {
        same = a[i].x == b[i].x && a[i].y == b[i].y;
        for (int k = 0; same && k < CHEST_SLOTS; ++k) {
            const ItemStack& l = a[i].slots[static_cast<std::size_t>(k)];
            const ItemStack& r = b[i].slots[static_cast<std::size_t>(k)];
            same = l.type == r.type && l.count == r.count &&
                   l.durability == r.durability;
        }
    }
    check(same, "two chest generations identical (positions + contents)");

    // ── 2/3. Flavour placement + the legacy Safe rule, world-wide ──
    // The Safe "never a medkit" rule governs the ROLLED containers only —
    // the spawn chest (last entry, step 4) has always held a Medkit and must
    // keep doing so. So: scan every chest except the last one.
    const std::size_t rolled = a.size() >= 1 ? a.size() - 1 : a.size();
    bool sawMaterial = false, materialInGeneral = false, safeMedkit = false;
    int mats = 0;
    for (std::size_t gi = 0; gi < rolled; ++gi) {
        const Chest& ch = a[gi];
        const int rr = std::clamp(static_cast<int>(ch.y / ROOM_PX), 0, ROOMS_N - 1);
        const int cc = std::clamp(static_cast<int>(ch.x / ROOM_PX), 0, ROOMS_N - 1);
        const District& d = districtAtRoom(rr, cc);
        for (const ItemStack& stk : ch.slots) {
            if (stk.count <= 0)
                continue;
            const ItemType t = stk.type;
            if (static_cast<int>(t) >= static_cast<int>(ItemType::Cloth)) {
                sawMaterial = true;
                ++mats;
                if (d.flavor == LootFlavor::General)
                    materialInGeneral = true; // General stays legacy-only
            }
            if (d.tag == DistrictTag::Safe && t == ItemType::Medkit)
                safeMedkit = true; // the Safe override rides ON TOP of flavour
        }
    }
    check(sawMaterial, "materials appear in chests (flavour tables wired in)");
    std::printf("[items]     … %d material(s) across %zu chests\n", mats, a.size());
    check(!materialInGeneral,
          "General-flavoured rooms contain ONLY the legacy types 0..3");
    check(!safeMedkit, "Safe rooms never hold a medkit (legacy rule kept)");

    // ── 4. The spawn chest holds the byte-stable starter kit ──
    {
        const Chest& kit = a.back();
        const std::vector<ItemType> want = {
            ItemType::Bread, ItemType::CannedFood, ItemType::Water,
            ItemType::Medkit};
        std::vector<ItemType> got;
        for (const ItemStack& stk : kit.slots)
            if (stk.count > 0)
                got.push_back(stk.type);
        check(got == want,
              "spawn-room starter kit unchanged (types, in order)");
        check(!kit.empty(), "the spawn chest actually has something in it");
    }

    // ── 5. The E gate: material refused with NOTHING spent ──
    // Fresh run also resets the store (spawn checkpoint) — steps 6 uses it.
    startRun();
    // The floor starts EMPTY now (world loot lives in chests), so put one
    // item down before capturing the baseline — otherwise the ground-list
    // round-trip below would compare 0 with 0 and prove nothing.
    groundItems_.push_back({ItemType::Bread, 123.f, 456.f});
    const std::size_t groundN = groundItems_.size();
    const bool added = inv_.add(ItemType::Cloth, -1);
    int idx = -1;
    for (int i = 0; i < HOTBAR_SLOTS; ++i)
        if (inv_.slots[i].count > 0 && inv_.slots[i].type == ItemType::Cloth) {
            idx = i;
            break;
        }
    check(added && idx >= 0, "a material enters the hotbar");
    if (idx >= 0) {
        inv_.selected = idx;
        // Meters deliberately NOT full: the refusal below must come from the
        // category gate, not from MC's "can't eat at full hunger" rule.
        survival_.hunger.level = 10.f;
        survival_.thirst.level = 10.f;
        survival_.health = 5.f;
        const int before = inv_.slots[idx].count;
        const bool used = useSelected(inv_, survival_);
        check(!used && inv_.slots[idx].count == before &&
                  survival_.hunger.level == 10.f && survival_.health == 5.f,
              "E on a material: refused, count AND meters untouched");

        // Control: a real consumable still flows through the new gate.
        const bool addedB = inv_.add(ItemType::Bread, -1);
        int bIdx = -1;
        for (int i = 0; i < HOTBAR_SLOTS; ++i)
            if (inv_.slots[i].count > 0 && inv_.slots[i].type == ItemType::Bread) {
                bIdx = i;
                break;
            }
        inv_.selected = bIdx >= 0 ? bIdx : inv_.selected;
        const int breadBefore = bIdx >= 0 ? inv_.slots[bIdx].count : 0;
        const bool ate = addedB && bIdx >= 0 && useSelected(inv_, survival_);
        check(ate && inv_.slots[bIdx].count == breadBefore - 1 &&
                  survival_.hunger.level == 15.f,
              "control: bread still consumes at partial hunger (gate is precise)");
    }

    // ── 6. Save format v4: material slot + material drops round-trip ──
    // (the value gate itself — v3 files refusing type ≥4 — lives in
    // slotsSelfTest's upgrade battery; here the WRITE/READ of v4 files.)
    const int clothCount = idx >= 0 ? inv_.slots[idx].count : 0;
    // CHESTS are part of the payload now (v10): remember one chest's
    // contents, empty it, and prove the file — not the generator — restores
    // it. That is the difference between "chests persist" and "chests are
    // regenerated and your loot came back".
    const std::size_t chestN = chests_.size();
    std::array<ItemStack, CHEST_SLOTS> firstChestSlots{};
    if (!chests_.empty())
        firstChestSlots = chests_.front().slots;
    if (!writeNewSlot())
        check(false, "v4 slot written");
    inv_ = Inventory{};      // scramble: only the file can restore this
    groundItems_.clear();
    chests_.clear();
    const bool loaded = loadRun();
    check(loaded, "v4 slot loads");
    int clothBack = 0;
    if (loaded) {
        for (const ItemStack& st : inv_.slots)
            if (st.type == ItemType::Cloth && st.count > 0)
                clothBack = st.count;
        check(clothCount > 0 && clothBack == clothCount,
              "material slot (type + count) round-trips");
        check(groundItems_.size() == groundN,
              "material-bearing ground list round-trips (size)");
        check(chests_.size() == chestN,
              "v10: every chest round-trips (count)");
        check(!chests_.empty() && chests_.front().slots == firstChestSlots,
              "v12: a chest's SLOTS round-trip (contents, not regenerated)");
    }
    clearAllSaves();

    // ── 6b. The bag: 36 slots, hotbar first, and it all round-trips ──
    // The hotbar is 9 and the backpack 27; add() walks them in order, so an
    // item added to a full hotbar must land in slot 9 (the first backpack
    // slot) — that is the whole feature in one assertion.
    {
        inv_ = Inventory{};
        for (int i = 0; i < HOTBAR_SLOTS; ++i)
            inv_.slots[static_cast<std::size_t>(i)] = {ItemType::Bread, 1, 0};
        inv_.selected = 0;
        check(inv_.add(ItemType::Cloth, -1), "a full hotbar accepts into the backpack");
        check(inv_.slots[HOTBAR_SLOTS].count == 1 &&
                  inv_.slots[HOTBAR_SLOTS].type == ItemType::Cloth,
              "…and it lands in slot 9, the first backpack slot");
        check(INV_SLOTS == 36 && BACKPACK_SLOTS == 27,
              "the bag is 9 hotbar + 27 backpack (36 total)");

        // Round-trip: the backpack slot survives a save/load (v11).
        if (!writeNewSlot())
            check(false, "v11 slot written");
        inv_ = Inventory{};
        const bool ok = loadRun();
        check(ok && inv_.slots[HOTBAR_SLOTS].type == ItemType::Cloth &&
                  inv_.slots[HOTBAR_SLOTS].count == 1,
              "v11: a backpack item round-trips through the slot file");
        clearAllSaves();
        // The load above RESTORED the deliberately-filled bag; leave a clean
        // one for the weapon block below, which needs free slots (and would
        // otherwise fail with "the first Bat is locatable" for a reason that
        // has nothing to do with weapons).
        inv_ = Inventory{};
    }

    // ── 7. Step C — weapons ──────────────────────────────────────────────
    {
        // (a) never merge: two Bats = two full-durability slots, count 1 each
        const bool w1 = inv_.add(ItemType::Bat, -1);
        const bool w2 = inv_.add(ItemType::Bat, -1);
        int batSlots = 0, batMaxDur = 0;
        bool batNoMerge = true;
        for (const ItemStack& st : inv_.slots)
            if (st.type == ItemType::Bat && st.count > 0) {
                ++batSlots;
                batMaxDur = std::max(batMaxDur, st.durability);
                if (st.count != 1) batNoMerge = false;
            }
        check(w1 && w2 && batNoMerge && batSlots == 2,
              "weapons never stack: two Bats = two count-1 slots");
        check(batMaxDur == itemDef(ItemType::Bat).durability,
              "pickup grants FULL durability from the ItemDef table");

        // (b) durability: pay per connected hit; miss (hits=0) is free;
        //     non-weapons ignore the call; exhaustion CLEARS the stack.
        int batSlot = -1;
        for (int i = 0; i < HOTBAR_SLOTS; ++i)
            if (inv_.slots[i].type == ItemType::Bat && inv_.slots[i].count > 0) {
                batSlot = i;
                break;
            }
        check(batSlot >= 0, "the first Bat is locatable");
        if (batSlot >= 0) {
            const int full = inv_.slots[batSlot].durability;
            check(!inv_.consumeDurability(batSlot, 0) &&
                      inv_.slots[batSlot].durability == full,
                  "a whiffed swing (hits=0) costs no durability");
            check(!inv_.consumeDurability(batSlot, 1) &&
                      inv_.slots[batSlot].durability == full - 1,
                  "one connected hit = -1 durability");
            const bool broke = inv_.consumeDurability(batSlot, full); // overkill
            check(broke && inv_.slots[batSlot].count == 0,
                  "durability exhausted → stack gone (count 0)");
        }
        // (c) E must refuse a weapon exactly like a material (no ammo for
        //     SPACE's business): count and meters untouched.
        const bool gotPipe = inv_.add(ItemType::IronPipe, -1);
        int pipeSlot = -1;
        for (int i = 0; i < HOTBAR_SLOTS; ++i)
            if (inv_.slots[i].type == ItemType::IronPipe && inv_.slots[i].count > 0) {
                pipeSlot = i;
                break;
            }
        check(gotPipe && pipeSlot >= 0, "an Iron Pipe enters the hotbar");
        if (pipeSlot >= 0) {
            inv_.selected = pipeSlot;
            survival_.hunger.level = 10.f;
            survival_.health = 5.f;
            const int pb = inv_.slots[pipeSlot].durability;
            const bool used = useSelected(inv_, survival_);
            check(!used && inv_.slots[pipeSlot].durability == pb &&
                      inv_.slots[pipeSlot].count == 1 &&
                      survival_.hunger.level == 10.f,
                  "E on a weapon: refused, dur AND count AND meters untouched");
        }

        // (d) Equip-through-updateCombat: the SELECTED weapon slot drives
        //     cooldown, reach and damage; a forced swing at the range only
        //     the pipe grants must CONNECT (and pay durability).
        //     Build the scene by hand — no run() needed (updateAttackFx and
        //     audio are all updateCombat touches beyond the swing itself).
        if (pipeSlot >= 0) {
            attackCd_ = 0.f;
            attackNow_ = true;
            player_.x = 400.f;
            player_.y = 400.f;      // room (0,0), the collision-harness lane
            player_.dir = Dir::Right;
            // A zombie 115 px away: inside the PIPE's 120, OUTSIDE fists' 110.
            enemies_.assign(1, Enemy{});
            Enemy& tgt = enemies_[0];
            tgt.id = 0xC0FFEEu;
            tgt.x = 400.f + 115.f;
            tgt.y = 400.f;          // same y → facing Right is a clean hit
            tgt.hp = ENEMY_HP * 100.f; // survives: we're counting damage, not kills
            tgt.alive = true;
            const int durBefore = inv_.slots[pipeSlot].durability;
            updateCombat(1.f / 60.f); // one frame: the forced swing runs
            check(attackCd_ > 0.f && attackCd_ <= itemDef(ItemType::IronPipe).cooldown,
                  "equipped pipe's cooldown applied (not the empty-hand 0.6)");
            check(!enemies_.empty() && enemies_[0].hitFlash > 0.f,
                  "pipe connected at 115 px (empty hand's 110 would miss)");
            check(!enemies_.empty() && enemies_[0].hp == ENEMY_HP * 100.f - itemDef(ItemType::IronPipe).damage,
                  "damage came from the ITEMDEF table (10), not the fist 7");
            check(inv_.slots[pipeSlot].durability == durBefore - 1,
                  "connected swing paid exactly 1 durability (hit -1)");
            enemies_.clear();
        }
        // Control: the same reach with NOTHING equipped must miss — proves
        // the reach test really reads the equipped slot, not the distance.
        // Pick a genuinely EMPTY slot (5 of 9 used above, so one exists) —
        // never a hardcoded index, or a future add() order would arm it.
        {
            int empty = -1;
            for (int i = 0; i < HOTBAR_SLOTS; ++i)
                if (inv_.slots[i].count == 0) { empty = i; break; }
            check(empty >= 0, "an empty slot exists for the fist control");
            if (empty < 0) { return 1; } // window stays open for the content half
            attackCd_ = 0.f;
            attackNow_ = true;
            inv_.selected = empty;
            enemies_.assign(1, Enemy{});
            Enemy& t2 = enemies_[0];
            t2.id = 0xC0FFEEu;
            t2.x = 400.f + 115.f;
            t2.y = 400.f;
            t2.hp = ENEMY_HP * 100.f;
            t2.alive = true;
            updateCombat(1.f / 60.f);
            check(!enemies_.empty() && enemies_[0].hitFlash <= 0.f,
                  "fist control: 115 px is OUT of the empty hand's 110");
            enemies_.clear();
        }

        // (e) the three weapons differ from the fist exactly as the table says
        for (ItemType w : {ItemType::Bat, ItemType::IronPipe, ItemType::Knife}) {
            const ItemDef& d = itemDef(w);
            check(d.category == ItemCategory::Weapon &&
                      d.damage > 0.f && d.range > 0.f && d.cooldown > 0.f &&
                      d.durability > 0,
                  "weapon row is fully populated (dmg/range/cd/dur > 0)");
        }
        check(itemDef(ItemType::Knife).range < ATTACK_RANGE,
              "Knife is the short one (reach < 110 by design)");
        check(itemDef(ItemType::Knife).cooldown < PLAYER_ATTACK_CD,
              "Knife is the fast one (cd < 0.6 by design)");

        // (f) SAVE v5: the durability value round-trips (and stays with the
        //     weapon — a resaved bat at 37/40 comes back at 37/40).
        // Wear the SECOND bat (the first was broke in (b)) to a fixed value.
        int wornSlot = -1;
        for (int i = 0; i < HOTBAR_SLOTS; ++i)
            if (inv_.slots[i].type == ItemType::Bat && inv_.slots[i].count == 1) {
                inv_.slots[i].durability = 37; // deterministic worn state
                wornSlot = i;
                break;
            }
        check(wornSlot >= 0, "a live Bat exists to save");
        const std::size_t gN2 = groundItems_.size();
        if (!writeNewSlot())
            check(false, "v5 slot written");
        inv_ = Inventory{};
        const bool loaded5 = loadRun();
        check(loaded5, "v5 slot loads");
        if (loaded5) {
            int wornBack = -1;
            for (const ItemStack& st : inv_.slots)
                if (st.count == 1 &&
                    itemDef(st.type).category == ItemCategory::Weapon)
                    wornBack = st.durability;
            check(wornBack == 37,
                  "weapon durability 37 round-trips through the slot line");
            check(wornBack >= 0, "the worn Bat survives the round-trip");
            check(groundItems_.size() == gN2, "ground list intact beside it");
        }
        clearAllSaves();
    }

    // ── 8. Step D — crafting: consume/produce, refusals stay atomic ─────
    {

        // (a) the bandage recipe, exactly: cloth 2 + alcohol 1 -> bandage
        //     1, and only that recipe becomes visible first.
        {
            inv_ = Inventory{};
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Cloth, -1);
            inv_.add(ItemType::Alcohol, -1);
            const Recipe& band = recipeAt(0);
            check(itemDef(band.out).category == ItemCategory::Consumable &&
                      band.in[0].type == ItemType::Cloth &&
                      band.in[1].type == ItemType::Alcohol,
                  "recipe 0 is 绷带 = 布×2 + 酒精×1");
            check(canCraftRecipe(inv_, band), "materials present -> craftable");
            check(recipeVisibleCount(inv_) >= 1 &&
                      recipeVisibleNth(inv_, 0) == 0,
                  "visible views agree (first craftable row = recipe 0)");
            check(craftRecipe(inv_, band), "craft succeeds");
            check(have(inv_, ItemType::Cloth) == 0 &&
                      have(inv_, ItemType::Alcohol) == 0,
                  "inputs consumed EXACTLY (cloth 2->0, alcohol 1->0)");
            check(have(inv_, ItemType::Bandage) == 1,
                  "output produced EXACTLY (bandage 0->1)");
        }

        // (b) INSUFFICIENT materials: false, and nothing moves (belt).
        {
            inv_ = Inventory{};
            inv_.add(ItemType::Cloth, -1); // 1 of the 2 needed
            const Recipe& band = recipeAt(0);
            const bool made = craftRecipe(inv_, band);
            check(!made && have(inv_, ItemType::Cloth) == 1 &&
                      have(inv_, ItemType::Bandage) == 0,
                  "short materials: refused, cloth 1 stays 1, no output");
        }

        // (c) FULL hotbar: refused with EVERY input intact (the fit check
        //     runs before consumption — no half-craft ever).
        //     FIXED (audit): the old fill put Cloth in as 1 OF 2 required,
        //     so canCraft failed at the ingredient gate and the fit branch
        //     NEVER RAN — the "full hotbar" claim passed vacuously. Now the
        //     materials are provably sufficient FIRST, so craftRecipe must
        //     die at the output-fit scan, exactly what this block promises.
        {
            inv_ = Inventory{};
            // Fill EVERY slot (hotbar + backpack) by hand: add() MERGES same
            // types, so 36 add() calls would only ever occupy one slot per
            // type — the bag would look full to add() and empty to this
            // check. Writing the slots directly is the honest way to build
            // the state the assertion is about.
            inv_.slots[0] = {ItemType::Cloth, 2, 0};   // recipe inputs present
            inv_.slots[1] = {ItemType::Alcohol, 1, 0};
            for (int i = 2; i < INV_SLOTS; ++i)
                inv_.slots[static_cast<std::size_t>(i)] = {ItemType::Bread, 1, 0};
            int freeSlots = 0;
            for (const ItemStack& st : inv_.slots)
                if (st.count == 0) ++freeSlots;
            check(freeSlots == 0, "bag filled to 0 free slots (all 36)");
            const Recipe& band = recipeAt(0);
            check(canCraftRecipe(inv_, band),
                  "materials SUFFICIENT while the bag is full (precondition)");
            const int c0 = have(inv_, ItemType::Cloth);
            const int a0 = have(inv_, ItemType::Alcohol);
            const bool made = craftRecipe(inv_, band);
            check(!made && have(inv_, ItemType::Cloth) == c0 &&
                      have(inv_, ItemType::Alcohol) == a0 &&
                      have(inv_, ItemType::Bandage) == 0,
                  "full bag: fit-check refuses, inputs untouched (no half-craft)");
        }

        // (c+1) CROSS-SCOPE craft: materials split between hotbar and
        // backpack. canCraftRecipe counts all 36 slots; craftRecipe must
        // consume from all 36 too, and refuse atomically if the bag can't
        // fit the output. Regression: the consume loop used to stop at
        // HOTBAR_SLOTS, destroying hotbar inputs while the backpack half
        // sat unused.
        {
            inv_ = Inventory{};
            inv_.slots[0] = {ItemType::Cloth, 1, 0};   // hotbar
            inv_.slots[HOTBAR_SLOTS] = {ItemType::Cloth, 1, 0}; // backpack
            inv_.slots[1] = {ItemType::Alcohol, 1, 0};  // hotbar
            const Recipe& band = recipeAt(0); // Cloth×2 + Alcohol → Bandage
            check(canCraftRecipe(inv_, band),
                  "cross-scope: canCraft sees hotbar+backpack materials");
            const bool made = craftRecipe(inv_, band);
            check(made && have(inv_, ItemType::Cloth) == 0 &&
                      have(inv_, ItemType::Alcohol) == 0 &&
                      have(inv_, ItemType::Bandage) == 1,
                  "cross-scope: craft consumes both scopes, produces output");

            // Same recipe with materials ONLY in the backpack: offered but
            // cannot be crafted (no hotbar home for the output either if full,
            // but here there's space — the point is the consume scope).
            inv_ = Inventory{};
            inv_.slots[HOTBAR_SLOTS + 5] = {ItemType::Cloth, 2, 0}; // backpack
            inv_.slots[HOTBAR_SLOTS + 6] = {ItemType::Alcohol, 1, 0}; // backpack
            check(canCraftRecipe(inv_, band),
                  "cross-scope: backpack-only materials still list the row");
            const bool made2 = craftRecipe(inv_, band);
            check(made2 && have(inv_, ItemType::Bandage) == 1,
                  "cross-scope: backpack-only craft produces output in bag");

            // Insufficient across both scopes: refuse, nothing moves.
            inv_ = Inventory{};
            inv_.slots[0] = {ItemType::Cloth, 1, 0};   // only 1 of 2
            inv_.slots[HOTBAR_SLOTS] = {ItemType::Alcohol, 1, 0};
            const bool made3 = craftRecipe(inv_, band);
            check(!made3 && have(inv_, ItemType::Cloth) == 1 &&
                      have(inv_, ItemType::Alcohol) == 1 &&
                      have(inv_, ItemType::Bandage) == 0,
                  "cross-scope: insufficient across both scopes → atomic refuse");
        }

        // (d) the single-input (count 0 sentinel) recipe and the WEAPON
        //     output rule: crafting a SECOND bat yields a second COUNT-1
        //     stack, never count 2 on one slot (durability instance rule).
        {
            inv_ = Inventory{};
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Plank, -1);
            const Recipe& batR = recipeAt(3);
            check(itemDef(batR.out).category == ItemCategory::Weapon &&
                      batR.in[1].count == 0,
                  "recipe 3 is 木棍 = 木板×2 (single input, sentinel 0)");
            check(craftRecipe(inv_, batR), "bat crafts from 2 planks");
            check(have(inv_, ItemType::Plank) == 0,
                  "bat recipe consumed exactly its planks");
            int batSlots = 0, batMax = 0;
            for (const ItemStack& st : inv_.slots)
                if (st.type == ItemType::Bat && st.count > 0) {
                    ++batSlots;
                    batMax = std::max(batMax, st.count);
                    if (st.durability != itemDef(ItemType::Bat).durability)
                        batMax = -1; // craft must grant full life
                }
            check(batSlots == 1 && batMax == 1,
                  "crafted weapon: one slot, count 1, full durability");
            // craft a SECOND bat into the same inventory
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Plank, -1);
            check(craftRecipe(inv_, batR), "second bat crafts too");
            batSlots = 0;
            int counts = 0;
            for (const ItemStack& st : inv_.slots)
                if (st.type == ItemType::Bat && st.count > 0) {
                    ++batSlots;
                    counts += st.count;
                }
            check(batSlots == 2 && counts == 2,
                  "weapon output never merges: 2 slots, never count 2");
        }

        // (e) result items behave as their categories say through E:
        //     bandage HEALS (Consumable with heal), torch is refused
        //     (Material — placeholder effect per spec).
        {
            inv_ = Inventory{};
            inv_.add(ItemType::Bandage, -1);
            inv_.selected = 0;
            survival_.health = 3.f;
            const bool used = useSelected(inv_, survival_);
            check(used && survival_.health ==
                      std::min(MC_HP_MAX, 3.f + itemDef(ItemType::Bandage).heal),
                  "bandage usable with E: heals its ItemDef heal (6)");
            inv_ = Inventory{};
            inv_.add(ItemType::Torch, -1);
            inv_.selected = 0;
            survival_.hunger.level = 5.f;
            const bool tUsed = useSelected(inv_, survival_);
            check(!tUsed && inv_.slots[0].count == 1,
                  "torch refused by E (Material — hand-off is the craft panel; count intact)");
        }

        // (e2) Wounds: the dressing table + the full-HP exception.
        //      Only the three real dressings close a wound; a poultice heals
        //      but leaves it, which is what keeps the clinic cot relevant.
        {
            check(itemStopsBleeding(ItemType::Bandage) &&
                      itemStopsBleeding(ItemType::Antiseptic) &&
                      itemStopsBleeding(ItemType::Medkit),
                  "bandage, antiseptic and medkit close a wound");
            check(!itemStopsBleeding(ItemType::Poultice) &&
                      !itemStopsBleeding(ItemType::Bread) &&
                      !itemStopsBleeding(ItemType::Cloth),
                  "poultice / food / materials do NOT close a wound");

            // A wound at FULL health still needs the dressing: the item is
            // consumed even though no HP can be restored.
            Survival full{};
            full.health = MC_HP_MAX;
            addBleed(full, 1);
            inv_ = Inventory{};
            inv_.add(ItemType::Bandage, -1);
            inv_.selected = 0;
            const bool curedAtFull = useSelected(inv_, full);
            check(curedAtFull && full.bleedStacks == 0 &&
                      full.health == MC_HP_MAX && inv_.slots[0].count == 0,
                  "bandage at full HP still closes a wound (count spent)");

            // …and the same press with NO wound is refused, so a bandage is
            // never silently burned at full health.
            Survival clean{};
            clean.health = MC_HP_MAX;
            inv_ = Inventory{};
            inv_.add(ItemType::Bandage, -1);
            inv_.selected = 0;
            check(!useSelected(inv_, clean) && inv_.slots[0].count == 1,
                  "bandage at full HP without a wound is refused");

            // Poultice heals but does not close: the wound survives.
            Survival poul{};
            poul.health = 3.f;
            addBleed(poul, 1);
            inv_ = Inventory{};
            inv_.add(ItemType::Poultice, -1);
            inv_.selected = 0;
            const bool pUsed = useSelected(inv_, poul);
            check(pUsed &&
                      poul.health == 3.f + itemDef(ItemType::Poultice).heal &&
                      poul.bleedStacks == 1,
                  "poultice heals but leaves the wound open");

            // Antiseptic and medkit close it too (same table, one check).
            for (ItemType t : {ItemType::Antiseptic, ItemType::Medkit}) {
                Survival w{};
                w.health = 1.f;
                addBleed(w, MC_BLEED_MAX_STACKS);
                inv_ = Inventory{};
                inv_.add(t, -1);
                inv_.selected = 0;
                check(useSelected(inv_, w) && w.bleedStacks == 0 &&
                          w.health > 1.f,
                      "antiseptic / medkit heal and close a wound");
            }
        }

        // (f) SAVE v6: a crafted result in the slot round-trips.
        inv_ = Inventory{};
        inv_.add(ItemType::Bandage, -1);
        inv_.add(ItemType::Torch, -1);
        if (!writeNewSlot())
            check(false, "v6 slot written");
        inv_ = Inventory{};
        const bool loaded6 = loadRun();
        check(loaded6, "v6 slot loads");
        if (loaded6)
            check(have(inv_, ItemType::Bandage) == 1 &&
                      have(inv_, ItemType::Torch) == 1,
                  "crafted results round-trip through the slot lines");

        // (g) Task 4: the v6→v7 UPGRADE through the REAL load path — a
        // fuel-less torch (v6 world) arrives with FULL fuel via the apply
        // bridge, and a v7 round-trip keeps mid-burn fuel byte-exact.
        clearAllSaves();
        {
            const ItemType fill[9] = {ItemType::Bread, ItemType::CannedFood,
                    ItemType::Water, ItemType::Medkit, ItemType::Cloth,
                    ItemType::Plank, ItemType::MetalParts, ItemType::Alcohol,
                    ItemType::Torch};
            inv_ = Inventory{};
            for (ItemType t : fill) inv_.add(t, -1); // slot 8 = one torch, dur 240
            check(writeNewSlot(), "v7 slot written (surgery source)");
            // v6 surgery = the REAL v6 world: slot lines were ALREADY
            // 4-field (v5 added the token; v6 only widened the value gate),
            // so a v6 torch row is `slot 8 12 1 0` — present column, zero
            // fuel. NOT a 3-field row: parseLine() rejects leftovers, so
            // downgrading the column count was a FALSE v6 (the fixture bug
            // this block's first run exposed). Faithful downgrade = stamp
            // the header + zero the torch's dur token; every other row's
            // dur is already 0 (non-lifetime items wrote 0 under v6 too).
            const std::filesystem::path slot0 = listSaves().front().slotPath;
            {
                std::ifstream in(slot0, std::ios::binary);
                std::string text((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>{});
                const auto hd = text.find("apoc-save ");
                const auto he = text.find('\n', hd);
                check(hd != std::string::npos && he != std::string::npos,
                      "slot header found for v6 stamp");
                text.replace(hd, he - hd, "apoc-save 6");
                // Ground: the CURRENT world carries Herb rows a v6 gate
                // (≤12) can't name — a real v6 file never had them. This
                // test's subject is the SLOT's fuel row, not loot: zero the
                // count and drop the rows, the same faithful downgrade the
                // slots strip() applies below v4 (the gate's rejection
                // behaviour is asserted there, once, for real).
                {
                    const auto g = text.find("ground ");
                    const auto ge = text.find('\n', g);
                    text.replace(g, ge - g, "ground 0");
                    // Same structural trim the slots harness applies: a real
                    // v6 file has 9 slot lines (the bag was 9 wide) and no
                    // chests block (containers arrived in v10). Keeping them
                    // would make this fixture unparseable — which is what an
                    // old BUILD does with a NEW file, not what an upgrade
                    // test is about.
                    std::istringstream ls(text);
                    std::string ln, out2;
                    while (std::getline(ls, ln)) {
                        if (ln.rfind("gitem ", 0) == 0)
                            continue;
                        if (ln.rfind("chests ", 0) == 0 ||
                            ln.rfind("chest ", 0) == 0 ||
                            ln.rfind("cs ", 0) == 0)
                            continue; // containers (v10+, v12 stack rows)
                        if (ln.rfind("cleared ", 0) == 0)
                            continue; // v13 looted-building list
                        if (ln.rfind("bint ", 0) == 0 ||
                            ln.rfind("bch ", 0) == 0 ||
                            ln.rfind("bchest ", 0) == 0 ||
                            ln.rfind("bs ", 0) == 0)
                            continue; // v21 partial-interior block
                        if (ln.rfind("slot ", 0) == 0) {
                            std::istringstream ss(ln);
                            std::string kw;
                            int si = -1;
                            ss >> kw >> si;
                            if (si >= HOTBAR_SLOTS)
                                continue; // v11 backpack rows
                        }
                        // v16 appends the bleeding pair; v15 the dehydration
                        // accumulator. A real v6 body ended at <safe>, so peel
                        // all three, newest first (the same order save.cpp
                        // grows them in).
                        if (ln.rfind("survival ", 0) == 0) {
                            for (int peel = 0; peel < 3; ++peel) {
                                const auto sp = ln.rfind(' ');
                                ln = ln.substr(0, sp);
                            }
                        }
                        out2 += ln + "\n";
                    }
                    text = std::move(out2);
                }
                const auto sl = text.rfind("slot 8 "); // the torch row
                check(sl != std::string::npos, "slot 8 found for v6 surgery");
                if (sl != std::string::npos) {
                    const auto nl = text.find('\n', sl);
                    const auto last = text.find_last_of(' ', nl); // dur token
                    text.replace(last + 1, nl - (last + 1), "0");  // 240 -> 0
                    std::ofstream o(slot0, std::ios::binary | std::ios::trunc);
                    o << text;
                }
            }
            check(loadSlot(slot0), "v6 fuel-less torch slot loads");
            int tor = 0, dur = -1;
            for (const ItemStack& st : inv_.slots)
                if (st.count > 0 && st.type == ItemType::Torch) {
                    tor = st.count;
                    dur = st.durability;
                }
            check(tor == 1 && dur == TORCH_START_DUR,
                  "v6→v7 apply-fill: fuel-less torch arrives FULL (upgrade, no format change)");
            // Fresh v7 write → byte-stable re-read of the same fuel.
            if (writeNewSlot()) {
                const std::filesystem::path p = listSaves().front().slotPath;
                SaveState a, b;
                check(saveRead(p, a) && saveRead(p, b) &&
                          a.inv.slots[8].durability == TORCH_START_DUR &&
                          b.inv.slots[8].durability == TORCH_START_DUR,
                      "v7 round-trips TORCH_START_DUR exactly");
            }
            clearAllSaves();
        }
        clearAllSaves();
    }

    // ── 9. Craft modal wiring — the REAL Game paths, driven directly ─────
    // (no window loop needed: these are the same methods C/Enter/Esc call.)
    {
        using K = sf::Keyboard::Key;
        inv_ = Inventory{};
        for (int i = 0; i < 2; ++i) inv_.add(ItemType::Cloth, -1);
        inv_.add(ItemType::Alcohol, -1);
        inv_.selected = 4; // somewhere the focus trap must PRESERVE
        state_ = GameState::Game;

        openCraftModal();
        check(uiMode_ == UiModal::Craft && state_ == GameState::Pause,
              "C opens the panel and freezes the world (Pause) behind it");

        // Focus trap: a hotbar key inside the modal must NOT move selection.
        handleModalKey(K::Num5);
        handleModalKey(K::Num1);
        check(inv_.selected == 4, "hotbar keys swallowed while Craft is up");

        // A CLICK on the visible-row-0 recipe crafts it (selection is
        // mouse-only now: the key that used to do this is inert).
        handleModalKey(K::Enter);
        check(uiMode_ == UiModal::Craft && have(inv_, ItemType::Bandage) == 0,
              "Enter no longer crafts (the panel is mouse-only)");
        // The click path is what the panel calls for row 0.
        craftSelected(panelRowFirst(craftSel_, recipeVisibleCount(inv_)));
        check(have(inv_, ItemType::Bandage) == 1 &&
                  have(inv_, ItemType::Cloth) == 0,
              "clicking the row crafts it (inputs spent, bandage out)");
        check(inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS &&
                  inv_.slots[inv_.selected].count > 0 &&
                  inv_.slots[inv_.selected].type == ItemType::Bandage,
              "hand-off: cursor lands on the fresh output (held the moment it exists)");
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "empty craftable list auto-closes back to Game");

        // Esc path: reopen with nothing craftable, leave via Esc only.
        inv_ = Inventory{};
        openCraftModal();
        check(uiMode_ == UiModal::Craft, "panel reopens even when empty");
        handleModalKey(K::Enter); // nothing to craft: inert, stays up
        check(uiMode_ == UiModal::Craft,
              "Enter on an empty list is inert and keeps the panel");
        handleModalKey(K::Escape);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "Esc returns to the live Game state");
        audio_.setMuted(false); // leave the device as the tests found it
    }

    // ── 10. Bear trap: craft, placement, pickup exclusion, save, trigger ──
    {
        const Recipe* trapR = nullptr;
        for (int i = 0; i < recipeCount(); ++i)
            if (recipeAt(i).out == ItemType::BearTrap)
                trapR = &recipeAt(i);
        bool inputsOk = trapR != nullptr;
        if (trapR) {
            int mp = -1, pl = -1;
            for (const RecipeInput& in : trapR->in) {
                if (in.type == ItemType::MetalParts)
                    mp = in.count;
                else if (in.type == ItemType::Plank)
                    pl = in.count;
                else
                    inputsOk = false;
            }
            inputsOk = inputsOk && mp == 2 && pl == 1 && trapR->outCount == 1;
        }
        check(inputsOk, "craft: MetalParts ×2 + Plank ×1 → BearTrap ×1");

        inv_ = Inventory{};
        for (int i = 0; i < 2; ++i) inv_.add(ItemType::MetalParts, -1);
        inv_.add(ItemType::Plank, -1);
        check(trapR && canCraftRecipe(inv_, *trapR) &&
                  craftRecipe(inv_, *trapR) &&
                  have(inv_, ItemType::BearTrap) == 1 &&
                  have(inv_, ItemType::MetalParts) == 0 &&
                  have(inv_, ItemType::Plank) == 0,
              "the craft consumes exactly the listed inputs");
        check(itemPlaceable(ItemType::BearTrap) &&
                  !itemPlaceable(ItemType::Medkit) &&
                  !itemPlaceable(ItemType::Bat),
              "only the trap is a Placeable");
        const std::string zhChip =
            craftRowStats(true, itemDef(ItemType::BearTrap));
        const std::string enChip =
            craftRowStats(false, itemDef(ItemType::BearTrap));
        check(zhChip != enChip && enChip.find("place") != std::string::npos &&
                  zhChip.find("放置") != std::string::npos,
              "the held-item chip says E places it (not 'use')");

        const auto trapSlotIn = [&]() {
            int s = -1;
            for (int i = 0; i < INV_SLOTS; ++i)
                if (inv_.slots[static_cast<std::size_t>(i)].type ==
                        ItemType::BearTrap &&
                    inv_.slots[static_cast<std::size_t>(i)].count > 0)
                    s = i;
            return s;
        };

        // Outdoors: E sets one at the player's centre and spends exactly one.
        clearAllSaves();
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::BearTrap, -1);
        inv_.add(ItemType::BearTrap, -1);
        const int seaSlot = trapSlotIn();
        inv_.selected = seaSlot;
        inBuilding_ = -1;
        player_.x = 400.f;
        player_.y = 400.f;
        const float wantCy = player_.y + sprites_.drawHeight() * 0.5f;
        check(seaSlot >= 0 && placeTrap() && groundItems_.size() == 1 &&
                  groundItems_[0].type == ItemType::BearTrap &&
                  groundItems_[0].x == player_.x - ITEM_BOX * 0.5f &&
                  groundItems_[0].y == wantCy - ITEM_BOX * 0.5f &&
                  inv_.slots[static_cast<std::size_t>(seaSlot)].count == 1,
              "outdoors E places one trap at your feet and spends one");

        // The placed trap round-trips through the ordinary gitem row (v17).
        if (writeNewSlot()) {
            const std::filesystem::path p = listSaves().front().slotPath;
            SaveState s;
            check(saveRead(p, s) && s.groundItems.size() == 1 &&
                      s.groundItems[0].type == ItemType::BearTrap,
                  "v17: an armed trap persists as a normal ground row");
        } else {
            check(false, "v17 trap slot written");
        }
        clearAllSaves();

        // Indoors: refused, and the refusal costs NOTHING.
        groundItems_.clear();
        inBuilding_ = 0;
        toastTimer_ = 0.f;
        const bool refused = placeTrap();
        check(refused && groundItems_.empty() &&
                  have(inv_, ItemType::BearTrap) == 1 && toastTimer_ > 0.f,
              "indoors: E refuses to place and spends nothing");
        inBuilding_ = -1;

        // A non-placeable never reaches the placement path.
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Medkit, -1);
        inv_.selected = 0;
        check(!placeTrap() && groundItems_.empty() &&
                  have(inv_, ItemType::Medkit) == 1,
              "a consumable in hand is not silently dropped on the floor");

        // Pickup: the armed trap is skipped, the bread beside it is taken.
        {
            std::vector<GroundItem> pile;
            const float gx = player_.x - ITEM_BOX * 0.5f;
            const float gy = player_.y + sprites_.drawHeight() * 0.5f -
                             ITEM_BOX * 0.5f;
            pile.push_back({ItemType::BearTrap, gx, gy, 0});
            pile.push_back({ItemType::Bread, gx, gy, 0});
            check(groundPickupIndex(pile, player_.x, player_.y,
                                    sprites_.halfWidth(),
                                    sprites_.drawHeight()) == 1,
                  "pickup skips the armed trap and targets the loot beside it");
            pile.pop_back();
            check(groundPickupIndex(pile, player_.x, player_.y,
                                    sprites_.halfWidth(),
                                    sprites_.drawHeight()) == -1,
                  "a lone armed trap is never a pickup target");
        }

        // Trigger through the REAL Game path: wound + pin + consume.
        groundItems_.clear();
        enemies_.clear();
        {
            Enemy e;
            e.id = 7;
            e.x = 400.f;
            e.y = 400.f;
            e.hp = enemyMaxHp(e.id);
            e.alive = true;
            const float before = e.hp;
            enemies_.push_back(e);
            groundItems_.push_back(
                {ItemType::BearTrap,
                 e.x - ITEM_BOX * 0.5f,
                 e.y + sprites_.drawHeight() * 0.5f - ITEM_BOX * 0.5f, 0});
            updateTraps();
            int trapsLeft = 0;
            for (const GroundItem& g : groundItems_)
                if (g.type == ItemType::BearTrap) ++trapsLeft;
            check(enemies_[0].hp == before - TRAP_DAMAGE &&
                      enemies_[0].stunTimer == TRAP_STUN_SEC &&
                      enemies_[0].alive && trapsLeft == 0,
                  "updateTraps: wounds, pins and consumes the trap");
        }
        {
            // A body already at 1 HP dies on the jaws and pays corpse loot —
            // the same spawnCorpseLoot path a swing kill uses.
            groundItems_.clear();
            enemies_.clear();
            Enemy e;
            e.id = 7;
            e.x = 400.f;
            e.y = 400.f;
            e.hp = 1.f;
            e.alive = true;
            enemies_.push_back(e);
            groundItems_.push_back(
                {ItemType::BearTrap,
                 e.x - ITEM_BOX * 0.5f,
                 e.y + sprites_.drawHeight() * 0.5f - ITEM_BOX * 0.5f, 0});
            updateTraps();
            int trapsLeft = 0;
            for (const GroundItem& g : groundItems_)
                if (g.type == ItemType::BearTrap) ++trapsLeft;
            check(!enemies_[0].alive && trapsLeft == 0,
                  "a wounded body can be killed by the trap (corpse path)");
        }
        groundItems_.clear();
        enemies_.clear();
        clearAllSaves();
    }

    // ── Campfire (v18): craft → place → burn → save, all through Game ──
    //    The trap's twin with the OPPOSITE economy: control versus light.
    //    Placement is the same outdoor-only E, the fuel rides the same gitem
    //    `dur` the torch uses (v14+ row, no new wire), and the whole point —
    //    a fire that lights you WITHOUT marking you — is pinned in the night
    //    harness (that lane must not move). This block pins the ITEM
    //    protocol around it: recipe, spend, refusal, pickup blindness,
    //    save round-trip, and the two-way burn (night pays, day is free).
    {
        const Recipe* fireR = nullptr;
        for (int i = 0; i < recipeCount(); ++i)
            if (recipeAt(i).out == ItemType::Campfire)
                fireR = &recipeAt(i);
        bool inputsOk = fireR != nullptr;
        if (fireR) {
            int pl = -1, cl = -1;
            for (const RecipeInput& in : fireR->in) {
                if (in.type == ItemType::Plank)
                    pl = in.count;
                else if (in.type == ItemType::Cloth)
                    cl = in.count;
                else
                    inputsOk = false;
            }
            inputsOk = inputsOk && pl == 1 && cl == 1 && fireR->outCount == 1;
        }
        check(inputsOk, "craft: Plank ×1 + Cloth ×1 → Campfire ×1");
        check(itemPlaceable(ItemType::Campfire),
              "the campfire is a Placeable too");

        inv_ = Inventory{};
        inv_.add(ItemType::Plank, -1);
        inv_.add(ItemType::Cloth, -1);
        check(fireR && canCraftRecipe(inv_, *fireR) &&
                  craftRecipe(inv_, *fireR) &&
                  have(inv_, ItemType::Campfire) == 1 &&
                  have(inv_, ItemType::Plank) == 0 &&
                  have(inv_, ItemType::Cloth) == 0,
              "the campfire craft consumes exactly the listed inputs");

        // Outdoors: E sets ONE at the player's feet, full of fuel, spent.
        clearAllSaves();
        groundItems_.clear();
        player_.x = 400.f;
        player_.y = 400.f;
        inBuilding_ = -1;
        int fireSlot = -1;
        for (int i = 0; i < INV_SLOTS; ++i)
            if (inv_.slots[static_cast<std::size_t>(i)].count > 0 &&
                inv_.slots[static_cast<std::size_t>(i)].type ==
                    ItemType::Campfire)
                fireSlot = i;
        inv_.selected = fireSlot;
        const float wantCyFire = player_.y + sprites_.drawHeight() * 0.5f;
        check(fireSlot >= 0 && placeTrap() && groundItems_.size() == 1 &&
                  groundItems_[0].type == ItemType::Campfire &&
                  groundItems_[0].x == player_.x - ITEM_BOX * 0.5f &&
                  groundItems_[0].y == wantCyFire - ITEM_BOX * 0.5f &&
                  groundItems_[0].durability == CAMPFIRE_START_DUR &&
                  inv_.slots[static_cast<std::size_t>(fireSlot)].count == 0,
              "outdoors E places one fuelled campfire at your feet and spends it");

        // The lit fire round-trips through the ordinary v14+ gitem row (v18).
        if (writeNewSlot()) {
            const std::filesystem::path p = listSaves().front().slotPath;
            SaveState s;
            check(saveRead(p, s) && s.groundItems.size() == 1 &&
                      s.groundItems[0].type == ItemType::Campfire &&
                      s.groundItems[0].durability == CAMPFIRE_START_DUR,
                  "v18: a lit campfire persists as a fuelled ground row");
        } else {
            check(false, "v18 campfire slot written");
        }
        clearAllSaves();

        // Indoors: refused, and the refusal costs NOTHING.
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Campfire, -1);
        inBuilding_ = 0;
        toastTimer_ = 0.f;
        const bool refusedFire = placeTrap();
        check(refusedFire && groundItems_.empty() &&
                  have(inv_, ItemType::Campfire) == 1 && toastTimer_ > 0.f,
              "indoors: E refuses to light a fire and spends nothing");
        inBuilding_ = -1;

        // Pickup blindness: Placeables are scenery, never loot.
        {
            std::vector<GroundItem> pile;
            pile.push_back({ItemType::Campfire, player_.x, player_.y,
                            CAMPFIRE_START_DUR});
            check(groundPickupIndex(pile, player_.x, player_.y,
                                    sprites_.halfWidth(),
                                    sprites_.drawHeight()) == -1,
                  "pickup never targets a placed campfire");
        }

        // The two-way burn: night pays one fuel per half-second, daylight
        // is free (the torch's own burnGate, held=true), empty means GONE —
        // a fuel-bearing row with dur 0 would be rejected by the loader, so
        // burning out erases the row and says so.
        timeOfDay_ = MC_NIGHT_START_T + 0.025f; // 21:36 — past the dusk floor
        campfireBurnCd_ = 0.f;
        groundItems_.clear();
        groundItems_.push_back(
            {ItemType::Campfire, 400.f, 400.f, CAMPFIRE_START_DUR});
        updateCampfireBurn(1.f); // one second → two 0.5 s ticks
        check(groundItems_.size() == 1 &&
                  groundItems_[0].durability == CAMPFIRE_START_DUR - 2,
              "a lit campfire spends one fuel per half-second at night");

        timeOfDay_ = 0.5f; // noon
        campfireBurnCd_ = 0.f;
        updateCampfireBurn(60.f); // a whole minute of daylight
        check(groundItems_.size() == 1 &&
                  groundItems_[0].durability == CAMPFIRE_START_DUR - 2,
              "daylight is free (the torch's gate, reused with held=true)");

        groundItems_[0].durability = 1; // one tick from gone
        timeOfDay_ = MC_NIGHT_START_T + 0.025f; // back past the dusk floor
        campfireBurnCd_ = 0.f;
        toastTimer_ = 0.f;
        updateCampfireBurn(CAMPFIRE_BURN_TICK_SEC);
        check(groundItems_.empty() && toastTimer_ > 0.f,
              "the last of the fuel erases the row and says so");

        timeOfDay_ = MC_DAY_START_T; // leave the clock in daylight
        campfireBurnCd_ = 0.f;
        groundItems_.clear();
        enemies_.clear();
        inv_ = Inventory{};
        clearAllSaves();
    }

    // ── Molotov (v19): craft → throw → burn → save, all through Game ────
    //    The outdoor kit's third leg: offense. Same outdoor-only E as the
    //    placeables, but the item is SPENT the moment it lands and the
    //    result is a burning patch whose drawn circle is the damaging one.
    //    The patch's fuel rides the v14 gitem `dur` (the ItemDef carries NO
    //    lifetime — an unthrown bottle never rests on the floor), and unlike
    //    the campfire it burns in DAYLIGHT too: a fire is a fire.
    {
        const Recipe* molR = nullptr;
        for (int i = 0; i < recipeCount(); ++i)
            if (recipeAt(i).out == ItemType::Molotov)
                molR = &recipeAt(i);
        bool inputsOk = molR != nullptr;
        if (molR) {
            int al = -1, cl = -1;
            for (const RecipeInput& in : molR->in) {
                if (in.type == ItemType::Alcohol)
                    al = in.count;
                else if (in.type == ItemType::Cloth)
                    cl = in.count;
                else
                    inputsOk = false;
            }
            inputsOk = inputsOk && al == 1 && cl == 1 && molR->outCount == 1;
        }
        check(inputsOk, "craft: Alcohol ×1 + Cloth ×1 → Molotov ×1");
        check(itemThrowable(ItemType::Molotov) &&
                  !itemPlaceable(ItemType::Molotov),
              "the molotov is a Throwable, not a Placeable");

        inv_ = Inventory{};
        inv_.add(ItemType::Alcohol, -1);
        inv_.add(ItemType::Cloth, -1);
        check(molR && canCraftRecipe(inv_, *molR) && craftRecipe(inv_, *molR) &&
                  have(inv_, ItemType::Molotov) == 1 &&
                  have(inv_, ItemType::Alcohol) == 0 &&
                  have(inv_, ItemType::Cloth) == 0,
              "the molotov craft consumes exactly the listed inputs");

        // Outdoors: E throws ONE toward your face and spends it. The world
        // buildings are cleared first so the landing geometry below is the
        // ONLY thing that can move the patch (this block is the last in the
        // harness — nothing after it needs the generated town).
        clearAllSaves();
        groundItems_.clear();
        buildings_.clear();
        player_.x = 400.f;
        player_.y = 400.f;
        player_.dir = Dir::Right;
        inBuilding_ = -1;
        int slotM = -1;
        for (int i = 0; i < INV_SLOTS; ++i)
            if (inv_.slots[static_cast<std::size_t>(i)].count > 0 &&
                inv_.slots[static_cast<std::size_t>(i)].type ==
                    ItemType::Molotov)
                slotM = i;
        inv_.selected = slotM;
        const float cyM = player_.y + sprites_.drawHeight() * 0.5f;
        check(slotM >= 0 && throwMolotov() && groundItems_.size() == 1 &&
                  groundItems_[0].type == ItemType::Molotov &&
                  groundItems_[0].durability == MOLOTOV_START_DUR &&
                  groundItems_[0].x ==
                      player_.x + MOLOTOV_THROW_RANGE - ITEM_BOX * 0.5f &&
                  groundItems_[0].y == cyM - ITEM_BOX * 0.5f &&
                  inv_.slots[static_cast<std::size_t>(slotM)].count == 0,
              "outdoors E throws one molotov toward your face and spends it");

        // The burning patch round-trips through the ordinary v14+ gitem
        // row: type 20 with its fuel in `dur`, nothing new on the wire.
        if (writeNewSlot()) {
            const std::filesystem::path p = listSaves().front().slotPath;
            SaveState s;
            check(saveRead(p, s) && s.groundItems.size() == 1 &&
                      s.groundItems[0].type == ItemType::Molotov &&
                      s.groundItems[0].durability == MOLOTOV_START_DUR,
                  "v19: a burning patch persists as a fuelled ground row");
        } else {
            check(false, "v19 molotov slot written");
        }
        clearAllSaves();

        // Indoors: refused, and the refusal costs NOTHING.
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Molotov, -1);
        inv_.selected = 0;
        inBuilding_ = 0;
        toastTimer_ = 0.f;
        const bool refusedM = throwMolotov();
        check(refusedM && groundItems_.empty() &&
                  have(inv_, ItemType::Molotov) == 1 && toastTimer_ > 0.f,
              "indoors: E refuses to throw and spends nothing");
        inBuilding_ = -1;

        // A non-throwable never reaches the throwing path.
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Medkit, -1);
        inv_.selected = 0;
        check(!throwMolotov() && groundItems_.empty() &&
                  have(inv_, ItemType::Medkit) == 1,
              "a consumable in hand is never thrown");

        // Pickup blindness: the burning patch is scenery, never loot.
        {
            std::vector<GroundItem> pile;
            pile.push_back({ItemType::Molotov, player_.x, player_.y,
                            MOLOTOV_START_DUR});
            check(groundPickupIndex(pile, player_.x, player_.y,
                                    sprites_.halfWidth(),
                                    sprites_.drawHeight()) == -1,
                  "pickup never targets a burning patch");
        }

        // The landing WALKS BACK out of a building's footprint (130 px out
        // is inside the box, 120 px out is clear), and is REFUSED when no
        // landing from full range down to the closest clear spot is free —
        // every closer one would drop the circle on your own feet.
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Molotov, -1);
        inv_.selected = 0;
        player_.x = 400.f;
        player_.y = 400.f;
        player_.dir = Dir::Right;
        {
            const float cyB = player_.y + sprites_.drawHeight() * 0.5f;
            Building b;
            b.x = 525.f; // covers 530 (full range) but not 520 (one step back)
            b.y = cyB - BUILDING_H * 0.5f;
            buildings_.push_back(b);
            check(throwMolotov() && groundItems_.size() == 1 &&
                      groundItems_[0].x ==
                          player_.x + 120.f - ITEM_BOX * 0.5f,
                  "the landing walks back out of a building footprint");
            buildings_.pop_back();

            groundItems_.clear();
            inv_ = Inventory{};
            inv_.add(ItemType::Molotov, -1);
            inv_.selected = 0;
            b.x = 495.f; // swallows every legal landing: 500..530
            buildings_.push_back(b);
            toastTimer_ = 0.f;
            const bool blockedM = throwMolotov();
            check(blockedM && groundItems_.empty() &&
                      have(inv_, ItemType::Molotov) == 1 && toastTimer_ > 0.f,
                  "backed against a building: the throw is refused, nothing "
                  "spent");
            buildings_.pop_back();
        }

        // The drawn circle IS the damaging one: a body inside burns, one
        // outside does not, and the patch pays fuel on the same tick — at
        // NOON (the campfire's daylight-free economy does not apply here).
        groundItems_.clear();
        enemies_.clear();
        timeOfDay_ = 0.5f; // noon
        fireBurnCd_ = 0.f;
        groundItems_.push_back(
            {ItemType::Molotov, 400.f, 400.f, MOLOTOV_START_DUR});
        {
            const float cxP = 400.f + ITEM_BOX * 0.5f;
            const float cyP = 400.f + ITEM_BOX * 0.5f;
            Enemy inE;
            inE.id = 7;
            inE.alive = true;
            inE.hp = enemyMaxHp(inE.id);
            inE.x = cxP;
            inE.y = cyP - sprites_.drawHeight() * 0.5f; // box straddles centre
            Enemy outE = inE;
            outE.id = 8;
            outE.hp = enemyMaxHp(outE.id);
            outE.x = cxP + MOLOTOV_PATCH_RADIUS + sprites_.halfWidth() + 4.f;
            const float hpIn  = inE.hp;
            const float hpOut = outE.hp;
            enemies_.push_back(inE);
            enemies_.push_back(outE);
            player_.x = 4000.f; // far away from the patch
            player_.y = 4000.f;
            const float php = survival_.health;
            updateFirePatches(CAMPFIRE_BURN_TICK_SEC);
            const float tickDmg = MOLOTOV_DPS * CAMPFIRE_BURN_TICK_SEC;
            check(enemies_[0].hp == hpIn - tickDmg &&
                      enemies_[0].hitFlash > 0.f &&
                      enemies_[1].hp == hpOut &&
                      groundItems_[0].durability == MOLOTOV_START_DUR - 1,
                  "noon tick: inside the drawn circle burns, outside does "
                  "not, and the patch spends fuel");
            check(survival_.health == php,
                  "far from the patch the player takes nothing");
        }

        // Standing in your OWN patch is exactly as fatal as anyone else's.
        {
            player_.x = 400.f + ITEM_BOX * 0.5f;
            player_.y = 400.f + ITEM_BOX * 0.5f -
                        sprites_.drawHeight() * 0.5f;
            const float php = survival_.health;
            hurtFlash_ = 0.f;
            updateFirePatches(CAMPFIRE_BURN_TICK_SEC);
            check(survival_.health <
                      php - MOLOTOV_DPS * CAMPFIRE_BURN_TICK_SEC + 0.01f &&
                      hurtFlash_ > 0.f,
                  "stand in your own fire and it burns you too");
        }

        // A lethal tick kills the body through the corpse path and the
        // patch keeps burning — it is not consumed by what it kills.
        groundItems_.clear();
        enemies_.clear();
        fireBurnCd_ = 0.f;
        {
            Enemy dying;
            dying.id = 7;
            dying.alive = true;
            dying.hp = 1.f;
            dying.x = 400.f + ITEM_BOX * 0.5f;
            dying.y = 400.f + ITEM_BOX * 0.5f -
                      sprites_.drawHeight() * 0.5f;
            enemies_.push_back(dying);
            groundItems_.push_back(
                {ItemType::Molotov, 400.f, 400.f, MOLOTOV_START_DUR});
            updateFirePatches(CAMPFIRE_BURN_TICK_SEC);
            check(!enemies_[0].alive &&
                      groundItems_[0].type == ItemType::Molotov &&
                      groundItems_[0].durability == MOLOTOV_START_DUR - 1,
                  "a lethal tick kills the body (corpse path); the patch "
                  "keeps burning");
        }

        // The last of the fuel ERASES the row — a dur-0 fuel row would be
        // rejected by the loader, so "burned out" must mean "gone".
        groundItems_.clear();
        fireBurnCd_ = 0.f;
        groundItems_.push_back({ItemType::Molotov, 400.f, 400.f, 1});
        updateFirePatches(CAMPFIRE_BURN_TICK_SEC);
        check(groundItems_.empty(),
              "the last of the fuel erases the patch (no dur-0 rows)");

        timeOfDay_ = MC_DAY_START_T; // leave the clock in daylight
        fireBurnCd_ = 0.f;
        groundItems_.clear();
        enemies_.clear();
        buildings_.clear();
        inv_ = Inventory{};
        clearAllSaves();
    }

    // ── Burning-patch geometry: ONE definition, three consumers ──────────
    // Damage (updateFirePatches), fire-shy avoidance (updateEnemies) and the
    // drawn ring all read firePatchCircle/boxTouchesCircle. These pins are
    // what keeps "the circle you see" == "the circle that burns" == "the
    // circle the light bodies walk round" from ever drifting apart (rule 1).
    {
        float cx = -1.f, cy = -1.f, rad = -1.f;
        const GroundItem bread{ItemType::Bread, 10.f, 20.f, 0};
        check(!firePatchCircle(bread, cx, cy, rad),
              "firePatchCircle: only a molotov is a burning patch");
        check(cx == -1.f && cy == -1.f && rad == -1.f,
              "…and a non-patch leaves the out-params untouched");

        const GroundItem spent{ItemType::Molotov, 10.f, 20.f, 0};
        check(!firePatchCircle(spent, cx, cy, rad),
              "firePatchCircle: a molotov with no fuel is inert");

        const GroundItem live{ItemType::Molotov, 100.f, 200.f,
                              MOLOTOV_START_DUR};
        check(firePatchCircle(live, cx, cy, rad) &&
                  cx == 100.f + ITEM_BOX * 0.5f &&
                  cy == 200.f + ITEM_BOX * 0.5f &&
                  rad == MOLOTOV_PATCH_RADIUS,
              "firePatchCircle: live patch = box centre, drawn radius");

        const GroundItem lastTick{ItemType::Molotov, 0.f, 0.f, 1};
        check(firePatchCircle(lastTick, cx, cy, rad),
              "firePatchCircle: the final tick still burns (dur >= 1)");

        // boxTouchesCircle = squared distance from the centre to the NEAREST
        // box point, <= radius^2. The boundary is INCLUSIVE: the drawn edge
        // is the damaging (and the avoided) edge, not one pixel inside it.
        check(boxTouchesCircle(0.f, 0.f, 10.f, 10.f, 5.f, 5.f, 3.f),
              "boxTouchesCircle: a centre inside the box always touches");
        check(boxTouchesCircle(0.f, 0.f, 10.f, 10.f, 13.f, 5.f, 3.f),
              "boxTouchesCircle: edge exactly at the radius touches (<=)");
        check(!boxTouchesCircle(0.f, 0.f, 10.f, 10.f, 13.01f, 5.f, 3.f),
              "boxTouchesCircle: one hundredth past the radius does not");
        check(!boxTouchesCircle(0.f, 0.f, 10.f, 10.f, 50.f, 50.f, 5.f),
              "boxTouchesCircle: a far centre does not touch");
        // Corner: nearest point to a centre off the corner is the corner
        // itself (13,13) -> (10,10), squared distance 9 + 9 = 18.
        check(boxTouchesCircle(0.f, 0.f, 10.f, 10.f, 13.f, 13.f, 4.25f) &&
                  !boxTouchesCircle(0.f, 0.f, 10.f, 10.f, 13.f, 13.f, 4.24f),
              "boxTouchesCircle: a corner centre measures to the corner");
    }

    // ── Rattle (v20): the outdoor kit's fourth leg — diversion ────────────
    // The writer's half of the contract (the AI half is the night gate's):
    // same outdoor-only E and shared landing as the molotov, but NOTHING
    // lands on the floor — the effect is the ringing itself, stamped onto
    // alive+alerted+same-room bodies as runtime-only divert fields (zero
    // save fields, same policy as stunTimer). Three refusals, each costing
    // nothing: a quiet room has nobody to fool (the wake rule stays
    // room-entry only), a pack of heavies does not fall for it
    // (enemyFallsForRattle = the SAME heavy partition as fire), and a
    // blocked landing is a blocked throw.
    {
        groundItems_.clear();
        enemies_.clear();
        buildings_.clear();
        clearAllSaves();

        // Same id-table rule as the night gate: never ASSUME a body type —
        // find one id the rattle falls for and one it does not.
        unsigned idLight = 0, idHeavy = 0;
        for (unsigned id = 1; id < 100000u && !(idLight && idHeavy); ++id) {
            if (enemyFallsForRattle(id)) {
                if (!idLight)
                    idLight = id;
            } else if (!idHeavy) {
                idHeavy = id;
            }
        }
        check(idLight && idHeavy,
              "the id table reaches both sides of the rattle partition");

        // Recipe + category: Metal Parts ×1 + Cloth ×1, a Throwable (the
        // category is what routes E to throwRattle in game_input) and never
        // a Placeable (the rattle never rests on the floor).
        const Recipe* ratR = nullptr;
        for (int i = 0; i < recipeCount(); ++i)
            if (recipeAt(i).out == ItemType::Rattle)
                ratR = &recipeAt(i);
        bool inputsOk = ratR != nullptr &&
                        ratR->in[0].type == ItemType::MetalParts &&
                        ratR->in[0].count == 1 &&
                        ratR->in[1].type == ItemType::Cloth &&
                        ratR->in[1].count == 1 && ratR->outCount == 1;
        check(inputsOk, "craft: Metal Parts ×1 + Cloth ×1 → Rattle ×1");
        check(itemThrowable(ItemType::Rattle) &&
                  !itemPlaceable(ItemType::Rattle),
              "the rattle is a Throwable, not a Placeable");

        // The craft consumes exactly the listed inputs and hands back one.
        inv_ = Inventory{};
        inv_.add(ItemType::MetalParts, -1);
        inv_.add(ItemType::Cloth, -1);
        check(ratR && canCraftRecipe(inv_, *ratR) && craftRecipe(inv_, *ratR) &&
                  have(inv_, ItemType::Rattle) == 1 &&
                  have(inv_, ItemType::MetalParts) == 0 &&
                  have(inv_, ItemType::Cloth) == 0,
              "the rattle craft consumes exactly the listed inputs");

        // Outdoors with a foolable pack in the room: E spends one and
        // stamps every one of them — the landing sits RATTLE_THROW_RANGE px
        // ahead in the facing direction, and no ground row appears.
        player_.x = 400.f;
        player_.y = 400.f;
        player_.dir = Dir::Right;
        inBuilding_ = -1;
        {
            // One foolable (id 1 = a light body through enemyFallsForRattle)
            // and one heavy brute: BOTH get the stamp at the write site (the
            // heavy reads past it at the READ site — the night gate pins
            // that), so the count proves "same room + alive + alerted" only.
            Enemy fool;
            fool.id = idLight;
            fool.alive = true;
            fool.alerted = true;
            fool.hp = enemyMaxHp(fool.id);
            check(enemyFallsForRattle(idLight),
                  "fixture: the first id IS a foolable light body");
            Enemy heavy;
            heavy.id = idHeavy;
            heavy.alive = true;
            heavy.alerted = true;
            heavy.hp = enemyMaxHp(heavy.id);
            check(!enemyFallsForRattle(idHeavy),
                  "fixture: the second id IS a heavy body");
            // Two out-of-room bodies must NOT be stamped: same room is the
            // ring's only reach (the alert rule's own room math).
            Enemy far1 = fool;
            far1.x = 2000.f;
            far1.y = 2000.f;
            Enemy far2 = fool;
            far2.x = 400.f;
            far2.y = 400.f;
            far2.alerted = false; // never alerted: the wake rule's half
            enemies_ = {fool, heavy, far1, far2};

            int slotR = -1;
            for (int i = 0; i < INV_SLOTS; ++i)
                if (inv_.slots[static_cast<std::size_t>(i)].count > 0 &&
                    inv_.slots[static_cast<std::size_t>(i)].type ==
                        ItemType::Rattle)
                    slotR = i;
            inv_.selected = slotR;
            toastTimer_ = 0.f;
            const bool thrown = throwRattle();
            const float cyR = player_.y + sprites_.drawHeight() * 0.5f;
            int stamped = 0;
            bool landingOk = true;
            for (const Enemy& e : enemies_) {
                if (e.divertTimer > 0.f) {
                    ++stamped;
                    landingOk = landingOk &&
                                e.divertTimer == RATTLE_DIVERT_SEC &&
                                e.divertX ==
                                    player_.x + RATTLE_THROW_RANGE &&
                                e.divertY == cyR;
                }
            }
            check(thrown && slotR >= 0 &&
                      have(inv_, ItemType::Rattle) == 0 &&
                      toastTimer_ > 0.f,
                  "outdoors E rings one rattle and spends it");
            check(stamped == 2 && landingOk,
                  "…stamping exactly the alive+alerted bodies in this room, "
                  "each with the landing point at full range ahead");
            check(groundItems_.empty(),
                  "…and leaving NOTHING on the floor (zero save fields)");
        }

        // ── The three refusals, each costing nothing ──
        // (a) Nobody after you: the wake rule is still room-entry only, so
        //     a quiet room cannot be pre-cleared with this.
        enemies_.clear();
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Rattle, -1);
        inv_.selected = 0;
        toastTimer_ = 0.f;
        check(throwRattle() && have(inv_, ItemType::Rattle) == 1 &&
                  toastTimer_ > 0.f && groundItems_.empty(),
              "no alerted body in the room: refused, nothing spent");

        // (b) Only heavies after you: the partition rule, taught by the
        //     refusal itself (fire is the other half of the same rule).
        {
            Enemy heavy;
            heavy.id = idHeavy;
            heavy.alive = true;
            heavy.alerted = true;
            heavy.hp = enemyMaxHp(heavy.id);
            enemies_ = {heavy};
            toastTimer_ = 0.f;
            check(throwRattle() && have(inv_, ItemType::Rattle) == 1 &&
                      toastTimer_ > 0.f &&
                      enemies_[0].divertTimer == 0.f,
                  "a pack of heavies: refused, nothing stamped");
            enemies_.clear();
        }

        // (c) Indoors: refused, and the refusal costs nothing — the
        //     interiors are a separate coordinate space (same gate as the
        //     molotov and the placeables).
        inBuilding_ = 0;
        toastTimer_ = 0.f;
        const bool refusedIn = throwRattle();
        check(refusedIn && have(inv_, ItemType::Rattle) == 1 &&
                  toastTimer_ > 0.f,
              "indoors: E refuses to ring and spends nothing");
        inBuilding_ = -1;

        // (d) A non-throwable never reaches the throwing path: the E
        //     dispatch routes by category, and throwRattle itself demands
        //     an exact Rattle in hand.
        inv_ = Inventory{};
        inv_.add(ItemType::Medkit, -1);
        inv_.selected = 0;
        toastTimer_ = 0.f;
        check(!throwRattle() && have(inv_, ItemType::Medkit) == 1 &&
                  toastTimer_ == 0.f,
              "a consumable in hand is never rung");

        // (e) A molotov in hand goes down the MOLTOTOV path, never the
        //     rattle's: throwRattle is an exact-type match, so E on a
        //     molotov cannot stamp anything even with a pack waiting.
        inv_ = Inventory{};
        inv_.add(ItemType::Molotov, -1);
        inv_.selected = 0;
        {
            Enemy fool;
            fool.id = idLight;
            fool.alive = true;
            fool.alerted = true;
            fool.hp = enemyMaxHp(fool.id);
            enemies_ = {fool};
            check(!throwRattle() && have(inv_, ItemType::Molotov) == 1 &&
                      enemies_[0].divertTimer == 0.f,
                  "throwRattle refuses a molotov: the E dispatch picks the "
                  "verb by exact type");
            enemies_.clear();
        }

        // (f) Blocked landing: the shared walk-back finds nothing between
        //     RATTLE_MIN_RANGE and RATTLE_THROW_RANGE, so the throw is
        //     refused and the tool survives.
        groundItems_.clear();
        inv_ = Inventory{};
        inv_.add(ItemType::Rattle, -1);
        inv_.selected = 0;
        player_.x = 400.f;
        player_.y = 400.f;
        player_.dir = Dir::Right;
        {
            // A foolable pack so the only reason left is the landing.
            Enemy fool;
            fool.id = idLight;
            fool.alive = true;
            fool.alerted = true;
            fool.hp = enemyMaxHp(fool.id);
            enemies_ = {fool};
            const float cyB = player_.y + sprites_.drawHeight() * 0.5f;
            Building b;
            b.x = player_.x + RATTLE_MIN_RANGE - 10.f; // swallows 120..240
            b.y = cyB - BUILDING_H * 0.5f;
            buildings_.push_back(b);
            toastTimer_ = 0.f;
            const bool blocked = throwRattle();
            check(blocked && have(inv_, ItemType::Rattle) == 1 &&
                      enemies_[0].divertTimer == 0.f && toastTimer_ > 0.f,
                  "backed against a building: the landing is refused, "
                  "nothing spent and nobody stamped");
            buildings_.pop_back();
            enemies_.clear();
        }
        groundItems_.clear();
        buildings_.clear();
        enemies_.clear();
        inv_ = Inventory{};
        clearAllSaves();
    }

    if (fails == 0)
        std::printf("[items] PASS (determinism, flavour placement, Safe rule, "
                    "spawn kit, E-gate, weapons, craft+modal: consume/"
                    "produce/atomic-refuse/wiring, v6->v7 fuel upgrade, "
                    "bear-trap craft/place/pickup/save/trigger, "
                    "campfire craft/place/fuel/save, "
                    "molotov craft/throw/burn/save, "
                    "fire-patch geometry, "
                    "rattle craft/throw/stamp/three-refusals)\n");
    else
        std::printf("[items] FAIL (%d check(s) failed)\n", fails);
    // Deliberately NOT window_.close() here: this battery is only ever run
    // as the FIRST half of APOC_ITEMS_TEST, and the content half that
    // follows renders REAL frames through the window. A closed window has
    // no GL context, so sf::Window::setActive() fails SILENTLY (no err()
    // line — the m_context == null branch) and sf::Texture::update(Window)
    // is skipped entirely: every pixel read then comes back uninitialized
    // black, which is exactly how the guard-surface assertions failed.
    // contentSelfTest() closes the window on its way out instead.
    return fails == 0 ? 0 : 1;
}
