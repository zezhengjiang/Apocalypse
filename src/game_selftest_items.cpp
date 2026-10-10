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
    // (rule 1: the roll depends only on room coords; the flavour switch
    // reads only district metadata — neither touches a clock or rand()).
    std::vector<GroundItem> a, b;
    generateGroundItems(a);
    generateGroundItems(b);
    bool same = a.size() == b.size() && !a.empty();
    for (std::size_t i = 0; same && i < a.size(); ++i)
        same = a[i].type == b[i].type && a[i].x == b[i].x && a[i].y == b[i].y;
    check(same, "two generations identical (type + exact x,y per entry)");

    // ── 2/3. Flavour placement + the legacy Safe rule, world-wide ──
    // The Safe "never a medkit" rule governs the ROLLED table only — the
    // hand-placed spawn kit (last 6 entries, step 4 below) has shipped a
    // Medkit in the Safe spawn room since day one and must keep doing so.
    // So: scan the rolled prefix (everything before the kit).
    const std::size_t rolled = a.size() >= 6 ? a.size() - 6 : a.size();
    bool sawMaterial = false, materialInGeneral = false, safeMedkit = false;
    int mats = 0;
    for (std::size_t gi = 0; gi < rolled; ++gi) {
        const GroundItem& g = a[gi];
        const int ti = static_cast<int>(g.type);
        const int rr = std::clamp(static_cast<int>(g.y / ROOM_PX), 0, ROOMS_N - 1);
        const int cc = std::clamp(static_cast<int>(g.x / ROOM_PX), 0, ROOMS_N - 1);
        const District& d = districtAtRoom(rr, cc);
        if (ti >= static_cast<int>(ItemType::Cloth)) {
            sawMaterial = true;
            ++mats;
            if (d.flavor == LootFlavor::General)
                materialInGeneral = true; // General must stay legacy-only
        }
        if (d.tag == DistrictTag::Safe && g.type == ItemType::Medkit)
            safeMedkit = true; // the Safe override rides ON TOP of flavour
    }
    check(sawMaterial, "materials spawn somewhere (flavour tables wired in)");
    std::printf("[items]     … %d material drop(s) over the whole world\n", mats);
    check(!materialInGeneral,
          "General-flavoured rooms contain ONLY the legacy types 0..3");
    check(!safeMedkit, "Safe rooms never drop a medkit (legacy rule kept)");

    // ── 4. The spawn kit is byte-stable (6 documented entries) ──
    {
        constexpr float C = 12.5f * ROOM_PX;
        const struct { ItemType t; float x, y; } kit[6] = {
            {ItemType::Bread, C - 120.f, C - 150.f},
            {ItemType::Bread, C -  60.f, C - 150.f},
            {ItemType::Bread, C -   0.f, C - 150.f},
            {ItemType::CannedFood, C + 60.f, C - 150.f},
            {ItemType::Water, C -  60.f, C - 220.f},
            {ItemType::Medkit, C + 60.f, C - 220.f},
        };
        bool ok = a.size() >= 6;
        for (int i = 0; i < 6 && ok; ++i) {
            const GroundItem& g = a[a.size() - 6 + i];
            ok = g.type == kit[i].t && g.x == kit[i].x && g.y == kit[i].y;
        }
        check(ok, "spawn-room starter kit unchanged (types + exact coords)");
    }

    // ── 5. The E gate: material refused with NOTHING spent ──
    // Fresh run also resets the store (spawn checkpoint) — steps 6 uses it.
    startRun();
    const std::size_t groundN = groundItems_.size();
    const bool added = inv_.add(ItemType::Cloth);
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
        const bool addedB = inv_.add(ItemType::Bread);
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
    if (!writeNewSlot())
        check(false, "v4 slot written");
    inv_ = Inventory{};      // scramble: only the file can restore this
    groundItems_.clear();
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
    }
    clearAllSaves();

    // ── 7. Step C — weapons ──────────────────────────────────────────────
    {
        // (a) never merge: two Bats = two full-durability slots, count 1 each
        const bool w1 = inv_.add(ItemType::Bat);
        const bool w2 = inv_.add(ItemType::Bat);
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
        const bool gotPipe = inv_.add(ItemType::IronPipe);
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
            if (empty < 0) { window_.close(); return 1; }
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
        check(recipeCount() >= 4, "at least 4 recipes (spec floor)");
        bool anyFromEmpty = false;
        for (int i = 0; i < recipeCount(); ++i) {
            const Recipe& r = recipeAt(i);
            anyFromEmpty = anyFromEmpty || canCraftRecipe(Inventory{}, r);
            // The invariant craftRecipe's consume-then-produce relies on:
            // an output never EQUALS a live input (else consumption could
            // shrink the merge target under it). Sentinels (count 0) exempt.
            bool disjoint = r.outCount >= 1;
            for (const RecipeInput& in : r.in)
                if (in.count > 0 && in.type == r.out)
                    disjoint = false;
            check(disjoint, "output is in-range and never a live input");
        }
        check(!anyFromEmpty, "no recipe crafts from an empty inventory");

        // (a) the bandage recipe, exactly: cloth 2 + alcohol 1 -> bandage
        //     1, and only that recipe becomes visible first.
        {
            inv_ = Inventory{};
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Cloth);
            inv_.add(ItemType::Alcohol);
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
            inv_.add(ItemType::Cloth); // 1 of the 2 needed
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
            const ItemType fill[9] = {ItemType::Bread, ItemType::CannedFood,
                    ItemType::Water, ItemType::Medkit, ItemType::Cloth,
                    ItemType::Plank, ItemType::MetalParts, ItemType::Alcohol,
                    ItemType::Torch};
            for (ItemType t : fill) inv_.add(t); // one per slot, all full
            for (int i = 0; i < 2; ++i)
                inv_.add(ItemType::Cloth); // merge into the Cloth slot → 3 ≥ 2
            int freeSlots = 0;
            for (const ItemStack& st : inv_.slots)
                if (st.count == 0) ++freeSlots;
            check(freeSlots == 0, "hotbar filled to 0 free slots");
            const Recipe& band = recipeAt(0);
            check(canCraftRecipe(inv_, band),
                  "materials SUFFICIENT while the hotbar is full (precondition)");
            const int c0 = have(inv_, ItemType::Cloth);
            const int a0 = have(inv_, ItemType::Alcohol);
            const bool made = craftRecipe(inv_, band);
            check(!made && have(inv_, ItemType::Cloth) == c0 &&
                      have(inv_, ItemType::Alcohol) == a0 &&
                      have(inv_, ItemType::Bandage) == 0,
                  "full hotbar: fit-check refuses, inputs untouched (no half-craft)");
        }

        // (d) the single-input (count 0 sentinel) recipe and the WEAPON
        //     output rule: crafting a SECOND bat yields a second COUNT-1
        //     stack, never count 2 on one slot (durability instance rule).
        {
            inv_ = Inventory{};
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Plank);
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
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Plank);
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
            inv_.add(ItemType::Bandage);
            inv_.selected = 0;
            survival_.health = 3.f;
            const bool used = useSelected(inv_, survival_);
            check(used && survival_.health ==
                      std::min(MC_HP_MAX, 3.f + itemDef(ItemType::Bandage).heal),
                  "bandage usable with E: heals its ItemDef heal (6)");
            inv_ = Inventory{};
            inv_.add(ItemType::Torch);
            inv_.selected = 0;
            survival_.hunger.level = 5.f;
            const bool tUsed = useSelected(inv_, survival_);
            check(!tUsed && inv_.slots[0].count == 1,
                  "torch refused by E (Material — hand-off is the craft panel; count intact)");
        }

        // (f) SAVE v6: a crafted result in the slot round-trips.
        inv_ = Inventory{};
        inv_.add(ItemType::Bandage);
        inv_.add(ItemType::Torch);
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
            for (ItemType t : fill) inv_.add(t); // slot 8 = one torch, dur 240
            check(writeNewSlot(), "v7 slot written (surgery source)");
            // v6 surgery = the REAL v6 world: slot lines were ALREADY
            // 4-field (v5 added the token; v6 only widened the value gate),
            // so a v6 torch row is `slot 8 12 1 0` — present column, zero
            // fuel. NOT a 3-field row: parseLine() rejects leftovers, so
            // downgrading the column count was a FALSE v6 (the fixture bug
            // this block's first run exposed). Faithful downgrade = stamp
            // the header + zero the torch's dur token; every other row's
            // dur is already 0 (non-lifetime items wrote 0 under v6 too).
            const std::string slot0 = listSaves().front().slotPath;
            {
                std::ifstream in(slot0, std::ios::binary);
                std::string text((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>{});
                const auto hd = text.find("apoc-save ");
                const auto he = text.find('\n', hd);
                check(hd != std::string::npos && he != std::string::npos,
                      "slot header found for v6 stamp");
                text.replace(hd, he - hd, "apoc-save 6");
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
                const std::string p = listSaves().front().slotPath;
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
        check(recipeVisibleCount(inv_) == 0,
              "empty bag -> panel lists ZERO rows (empty state, no unaffordable greens)");
        // Window rule, pinned as numbers (draw/hover/click all read it):
        // 0 until the cursor LEAVES the first page, then it follows it.
        check(craftRowFirst(0, 7) == 0 && craftRowFirst(CL_ROWS - 1, 7) == 0,
              "one page or first page: window starts at 0 (no scroll)");
        check(craftRowFirst(CL_ROWS, CL_ROWS * 2 + 1) == 1,
              "cursor on row 7 scrolls ONCE (old bug: first stayed 0)");
        check(craftRowFirst(CL_ROWS + 1, CL_ROWS * 2 + 1) == 2,
              "window follows the cursor step by step");
        check(craftRowFirst(CL_ROWS * 9, CL_ROWS + 1) == 1,
              "stale/overshoot sel: window tail-anchors on the LAST page");
        for (int i = 0; i < 2; ++i) inv_.add(ItemType::Cloth);
        inv_.add(ItemType::Alcohol);
        inv_.selected = 4; // somewhere the focus trap must PRESERVE
        state_ = GameState::Game;

        openCraftModal();
        check(uiMode_ == UiModal::Craft && state_ == GameState::Pause,
              "C opens the panel and freezes the world (Pause) behind it");

        // Focus trap: a hotbar key inside the modal must NOT move selection.
        handleModalKey(K::Num5);
        handleModalKey(K::Num1);
        check(inv_.selected == 4, "hotbar keys swallowed while Craft is up");

        // Enter crafts the visible-row-0 recipe (bandage), and an empty
        // result list auto-closes back to the field.
        handleModalKey(K::Enter);
        check(have(inv_, ItemType::Bandage) == 1 &&
                  have(inv_, ItemType::Cloth) == 0,
              "Enter crafts the highlighted row (inputs spent, bandage out)");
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
        handleModalKey(K::Enter); // nothing to craft: Fail, stays up
        check(uiMode_ == UiModal::Craft,
              "Enter on an empty list plays Fail and keeps the panel");
        handleModalKey(K::Escape);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "Esc returns to the live Game state");
        audio_.setMuted(false); // leave the device as the tests found it
    }

    if (fails == 0)
        std::printf("[items] PASS (determinism, flavour placement, Safe rule, "
                    "spawn kit, E-gate, weapons, craft+modal: consume/"
                    "produce/atomic-refuse/wiring, v6->v7 fuel upgrade)\n");
    else
        std::printf("[items] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
