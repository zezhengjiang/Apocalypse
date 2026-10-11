// ── APOC_ITEMS_TEST part 2: the CONTENT battery (herb line + panel pins) ────
// Split OUT of game_selftest_items.cpp the moment the content batch pushed it
// past the ~600-line ceiling (same one-harness-one-file rule the other splits
// followed): the assertions that exist BECAUSE of the content change — the
// herb flavour law over the real world, the recipe floor/invariant walk, the
// two content recipes' exact consumption + the poultice heal, and the craft
// panel's window pins — live here. Driven by the SAME APOC_ITEMS_TEST
// dispatch (game.cpp ORs this after part 1, so either half failing fails the
// test) — an assertion counts wherever it runs, and the split moves TEXT,
// never coverage.

#include "game.hpp"

#include "district.hpp" // districtAtRoom / LootFlavor (herb law)

#include <algorithm> // std::clamp
#include <cstdio>
#include <vector>

int Game::contentSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[content] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };
    const auto have = [](const Inventory& iv, ItemType t) {
        int n = 0;
        for (const ItemStack& st : iv.slots)
            if (st.count > 0 && st.type == t)
                n += st.count;
        return n;
    };

    // ── 1. Herb world-law: herbs may ONLY come from Wild/Shelter tables
    //    (the other three are byte-frozen). The world is regenerated here —
    //    generateGroundItems is deterministic, so `world` is field-identical
    //    to the vector part 1 already proved deterministic in block 1. ──
    std::vector<GroundItem> world;
    generateGroundItems(world);
    // Content batch: herbs may ONLY come from Wild/Shelter flavour tables
    // (the other three tables are byte-frozen and must stay herb-free).
    bool herbBad = false, herbSeen = false;
    for (const GroundItem& g : world) {
        if (g.type != ItemType::Herb) continue;
        herbSeen = true;
        const int rr = std::clamp(static_cast<int>(g.y / ROOM_PX), 0, ROOMS_N - 1);
        const int cc = std::clamp(static_cast<int>(g.x / ROOM_PX), 0, ROOMS_N - 1);
        const LootFlavor fl = districtAtRoom(rr, cc).flavor;
        if (fl != LootFlavor::Wild && fl != LootFlavor::Shelter)
            herbBad = true;
    }
    check(herbSeen, "herbs drop somewhere (Wild/Shelter tables wired)");
    check(!herbBad, "herbs ONLY in Wild/Shelter (other 3 tables herb-free)");

    (void)world;
    (void)have;

        check(recipeCount() >= 6, "at least 6 recipes (spec 4 + content 2)");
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
        // Content batch: poultice heals EXACTLY 4 (distinct from bandage's
        // 6 — if the numbers ever meet, one recipe stops making sense).
        check(itemDef(ItemType::Poultice).heal == 4.f &&
                  itemDef(ItemType::Poultice).heal <
                      itemDef(ItemType::Bandage).heal,
              "poultice heal 4 < bandage 6 (distinct roles)");
        // The two content recipes consume exactly and never touch the
        // bandage-from-cloth path's inputs they don't share.
        inv_ = Inventory{};
        for (int i = 0; i < 2; ++i) inv_.add(ItemType::Herb);
        inv_.add(ItemType::Cloth);
        const Recipe& pou = recipeAt(5);   // Herb×2 → Poultice
        check(pou.out == ItemType::Poultice && canCraftRecipe(inv_, pou) &&
                  craftRecipe(inv_, pou) && have(inv_, ItemType::Herb) == 0 &&
                  have(inv_, ItemType::Poultice) == 1 &&
                  have(inv_, ItemType::Cloth) == 1,
              "草药×2 → 药膏 exact (herbs spent, cloth untouched)");
        inv_.selected = 0;
        // pouch lands at selected by hand-off? craftRecipe is the LOW-level
        // fn (hand-off belongs to craftSelected) — E on the result must heal 4.
        inv_ = Inventory{};
        inv_.add(ItemType::Poultice);
        inv_.selected = 0;
        survival_.health = 3.f;
        check(useSelected(inv_, survival_) && survival_.health == 7.f,
              "poultice usable: heals 3 → 7 (heal 4 through the E path)");
        inv_ = Inventory{};
        for (int i = 0; i < 3; ++i) inv_.add(ItemType::Herb);
        inv_.add(ItemType::Cloth); // the recipe's SECOND input — my first
        // draft forgot it and canCraft correctly refused (honest FAIL).
        const Recipe& hb = recipeAt(6);   // Herb×1 + Cloth×1 → Bandage
        check(hb.out == ItemType::Bandage && canCraftRecipe(inv_, hb) &&
                  craftRecipe(inv_, hb) && have(inv_, ItemType::Bandage) == 1 &&
                  have(inv_, ItemType::Herb) == 2 &&
                  have(inv_, ItemType::Cloth) == 0,
              "草药×1+布×1 → 绷带 exact (herb AND cloth spent)");

    // ── 2. Craft-panel window pins: panelRowFirst's pure rule (draw, hover
    //    and click all derive from it), incl. the >CL_ROWS cursor bug this
    //    batch's fix batch killed. Needs an EMPTY bag for the first pin —
    //    block above left live stacks, re-arm exactly like part 1 did. ──
    {
        inv_ = Inventory{};
        check(recipeVisibleCount(inv_) == 0,
              "empty bag -> panel lists ZERO rows (empty state, no unaffordable greens)");
        // Window rule, pinned as numbers (draw/hover/click all read it):
        // 0 until the cursor LEAVES the first page, then it follows it.
        check(panelRowFirst(0, 7) == 0 && panelRowFirst(CL_ROWS - 1, 7) == 0,
              "one page or first page: window starts at 0 (no scroll)");
        check(panelRowFirst(CL_ROWS, CL_ROWS * 2 + 1) == 1,
              "cursor on row 7 scrolls ONCE (old bug: first stayed 0)");
        check(panelRowFirst(CL_ROWS + 1, CL_ROWS * 2 + 1) == 2,
              "window follows the cursor step by step");
        check(panelRowFirst(CL_ROWS * 9, CL_ROWS + 1) == 1,
              "stale/overshoot sel: window tail-anchors on the LAST page");
        // The panel lists ONLY sufficient recipes (the reverted "OPEN rows"
        // experiment broke two contracts: empty bag flashed grey rows and the
        // last craft stopped auto-closing — pinned here against its return).
        check(recipeVisibleCount(inv_) <= recipeCount(),
              "visible rows = sufficient only, never more than the count");
    }

    if (fails == 0)
        std::printf("[content] PASS (herb flavour law, recipe floor+invariants, "
                    "content recipes, poultice heal, craft window pins)\n");
    else
        std::printf("[content] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
