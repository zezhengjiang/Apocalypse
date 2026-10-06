// ── APOC_ITEMS_TEST harness (its own file: one harness, one file) ─────────
// Step-B contracts: materials exist where the flavour tables say, the legacy
// loot rules survived the retab, E refuses materials without spending them,
// and a save format v4 round-trip carries material stacks + drops. Runs
// BEFORE the main loop; headless machines SKIP via main's exit 77.

#include "game.hpp"

#include "district.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

int Game::itemsSelfTest() {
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

    if (fails == 0)
        std::printf("[items] PASS (determinism, flavour placement, Safe rule, "
                    "spawn kit, E-gate, v4 round-trip)\n");
    else
        std::printf("[items] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
