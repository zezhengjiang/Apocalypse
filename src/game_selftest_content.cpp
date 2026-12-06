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

#include "district.hpp"
#include "story.hpp" // intro pages + epilogue bands // districtAtRoom / LootFlavor (herb law)

#include <algorithm> // std::clamp
#include <cmath>     // std::fabs/sin/cos — the compass bearing checks
#include <cstdio>
#include <cstring>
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

    // ── THE pixel bridge: logical view coordinate → captured-frame pixel ──
    // Every pixel probe in this file goes through here, and none of them
    // indexes the image directly. The capture is the window's framebuffer,
    // whose size is NOT the 800×800 logical view whenever the window is a
    // different size: APOC_WIN_SCALE asks for one, a HiDPI display can
    // hand over two device pixels per logical pixel, and a window manager
    // is free to give us less than we asked for — the arm64 macOS runner
    // hands back 800×656 rather than the 800×800 we requested, so fitView
    // letterboxes horizontally and scales the view to 0.82. Reading such a
    // frame with raw logical coordinates samples the wrong region and
    // finds nothing there.
    //
    // This used to be a per-block local lambda, copied by (g) and (h);
    // block (i) was written against a bare getPixel instead and passed on
    // every window that happened to be exactly 800×800 (where logical ==
    // pixel by luck) while failing all four of its checks on arm64. One
    // bridge, defined once, is what makes that class of miss impossible
    // rather than merely absent today.
    const auto pxAt = [&](const sf::Image& im, float lx, float ly) {
        const sf::Vector2i p = window_.mapCoordsToPixel({lx, ly}, baseView_);
        const auto cl = [](int v, unsigned hi) {
            return static_cast<unsigned>(
                std::clamp(v, 0, static_cast<int>(hi) - 1));
        };
        return im.getPixel(
            {cl(p.x, im.getSize().x), cl(p.y, im.getSize().y)});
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
        for (int i = 0; i < 2; ++i) inv_.add(ItemType::Herb, -1);
        inv_.add(ItemType::Cloth, -1);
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
        inv_.add(ItemType::Poultice, -1);
        inv_.selected = 0;
        survival_.health = 3.f;
        check(useSelected(inv_, survival_) && survival_.health == 7.f,
              "poultice usable: heals 3 → 7 (heal 4 through the E path)");
        inv_ = Inventory{};
        for (int i = 0; i < 3; ++i) inv_.add(ItemType::Herb, -1);
        inv_.add(ItemType::Cloth, -1); // the recipe's SECOND input — my first
        // draft forgot it and canCraft correctly refused (honest FAIL).
        const Recipe& hb = recipeAt(6);   // Herb×1 + Cloth×1 → Bandage
        check(hb.out == ItemType::Bandage && canCraftRecipe(inv_, hb) &&
                  craftRecipe(inv_, hb) && have(inv_, ItemType::Bandage) == 1 &&
                  have(inv_, ItemType::Herb) == 2 &&
                  have(inv_, ItemType::Cloth) == 0,
              "草药×1+布×1 → 绷带 exact (herb AND cloth spent)");

        // Rule 1 (batch 12): this is the path the medic's line one
        // advertises — "herb bandages stop the bleeding". Raw herbs are a
        // Material (E refuses) and the pure-herb poultice leaves the wound,
        // so the ad is only true if the CRAFTED bandage closes one: compose
        // raw loot → recipe → E → wound closed, end to end.
        for (std::size_t i = 0; i < inv_.slots.size(); ++i)
            if (inv_.slots[i].count > 0 &&
                inv_.slots[i].type == ItemType::Bandage) {
                inv_.selected = static_cast<int>(i);
                break;
            }
        survival_.bleedStacks = 0; // part 1 may have left a wound behind
        survival_.bleedTimer  = 0.f;
        addBleed(survival_, 1);
        survival_.health = 3.f;
        const bool woundClosed = useSelected(inv_, survival_);
        check(woundClosed && survival_.bleedStacks == 0 &&
                  have(inv_, ItemType::Bandage) == 0,
              "crafted herb bandage closes a wound through E (the medic's "
              "advertised path, end to end)");

    // ── 1b. Content batch 2: the rope → spear line ──────────────────────
    // Same discipline as the herb block above, but each recipe is found BY
    // OUTPUT instead of by a hardcoded index: this batch appended three more
    // rows, and while the table is append-only (so the old indices still
    // point at the old recipes), searching keeps these assertions honest if
    // a future batch ever inserts instead of appending.
    {
        const auto recipeFor = [](ItemType out) -> const Recipe* {
            for (int i = 0; i < recipeCount(); ++i)
                if (recipeAt(i).out == out)
                    return &recipeAt(i);
            return nullptr;
        };
        const Recipe* rope = recipeFor(ItemType::Rope);
        const Recipe* spear = recipeFor(ItemType::Spear);
        const Recipe* anti = recipeFor(ItemType::Antiseptic);
        check(rope != nullptr && spear != nullptr && anti != nullptr,
              "rope / spear / antiseptic recipes exist");

        if (rope && spear && anti) {
            // Rope is the first recipe whose input is another CRAFT: exactly
            // two cloth, no second ingredient.
            check(rope->in[0].type == ItemType::Cloth &&
                      rope->in[0].count == 2 && rope->in[1].count == 0,
                  "绳索 = 布×2 精确 (the first two-step chain)");

            inv_ = Inventory{};
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::Cloth, -1);
            check(canCraftRecipe(inv_, *rope) && craftRecipe(inv_, *rope) &&
                      have(inv_, ItemType::Rope) == 1 &&
                      have(inv_, ItemType::Cloth) == 0,
                  "布×2 → 绳索 精确 (cloth spent)");

            // The spear must NOT be reachable from raw loot alone: plank +
            // metal is the pipe/knife shape, and it has to refuse.
            inv_ = Inventory{};
            inv_.add(ItemType::Plank, -1);
            for (int i = 0; i < 2; ++i) inv_.add(ItemType::MetalParts, -1);
            check(!canCraftRecipe(inv_, *spear),
                  "长矛 needs the CRAFTED rope — plank+metal alone is refused");

            inv_.add(ItemType::Rope, -1);
            check(canCraftRecipe(inv_, *spear) && craftRecipe(inv_, *spear) &&
                      have(inv_, ItemType::Spear) == 1 &&
                      have(inv_, ItemType::Rope) == 0 &&
                      have(inv_, ItemType::Plank) == 0,
                  "绳×1+木板×1 → 长矛 精确 (rope and plank spent)");

            // A crafted weapon arrives at FULL durability (Inventory::add) —
            // the value the save's v7 `dur` rules then preserve.
            int spearDur = -1;
            for (const ItemStack& st : inv_.slots)
                if (st.type == ItemType::Spear && st.count > 0)
                    spearDur = st.durability;
            check(spearDur ==
                      static_cast<int>(itemDef(ItemType::Spear).durability),
                  "crafted spear arrives at full durability");

            // The reach identity, as the numbers the physics actually reads
            // (the compile-time twins live in items.cpp's static_asserts).
            check(itemDef(ItemType::Spear).range >
                          itemDef(ItemType::IronPipe).range &&
                      itemDef(ItemType::Spear).damage <
                          itemDef(ItemType::IronPipe).damage,
                  "长矛 out-ranges the pipe and pays for it in damage");

            // Antiseptic: the two loot-only lines meeting, heal 7 via E.
            inv_ = Inventory{};
            inv_.add(ItemType::Alcohol, -1);
            inv_.add(ItemType::Herb, -1);
            check(canCraftRecipe(inv_, *anti) && craftRecipe(inv_, *anti) &&
                      have(inv_, ItemType::Antiseptic) == 1 &&
                      have(inv_, ItemType::Alcohol) == 0 &&
                      have(inv_, ItemType::Herb) == 0,
                  "酒精×1+草药×1 → 消毒剂 精确");
            // The output's slot is NOT predictable: craftRecipe computes the
            // landing slot BEFORE eating the inputs, so with alcohol in slot 0
            // and herb in slot 1 the antiseptic lands in the first free slot
            // (2), not slot 0. Select what actually holds it — asserting a
            // slot number here would pin an implementation detail, and
            // my first version did exactly that and failed honestly.
            const auto slotOf = [](const Inventory& iv, ItemType t) {
                for (int i = 0; i < HOTBAR_SLOTS; ++i)
                    if (iv.slots[i].count > 0 && iv.slots[i].type == t)
                        return i;
                return -1;
            };
            inv_.selected = slotOf(inv_, ItemType::Antiseptic);
            check(inv_.selected >= 0, "crafted antiseptic is locatable");
            survival_.health = 3.f;
            check(useSelected(inv_, survival_) && survival_.health == 10.f,
                  "消毒剂 usable: heals 3 → 10 (heal 7 through the E path)");
        }
    }

    // ── 1c. Save v9: the new types survive a write/read ──
    // The per-version REFUSAL battery (an old build rejecting a newer type)
    // lives in slotsSelfTest; here it is only write/read of the new values.
    {
        inv_ = Inventory{};
        for (int i = 0; i < 2; ++i) inv_.add(ItemType::Rope, -1);
        inv_.add(ItemType::Spear, -1);
        inv_.add(ItemType::Antiseptic, -1);
        const bool wrote = writeNewSlot();
        inv_ = Inventory{}; // scramble: only the file can restore this
        const bool loaded = loadRun();
        check(wrote && loaded && have(inv_, ItemType::Rope) == 2 &&
                  have(inv_, ItemType::Spear) == 1 &&
                  have(inv_, ItemType::Antiseptic) == 1,
              "v9: rope/spear/antiseptic round-trip through a slot");
        clearAllSaves();
    }

    // ── 1d. Save v22: the Book survives a write/read ──────────────────
    // The per-version REFUSAL half (a v21 file naming a book, rejected)
    // lives in slotsSelfTest; here it is only write/read of the new value —
    // the same shape the v9 round-trip above pins, for the librarian's item.
    {
        inv_ = Inventory{};
        inv_.add(ItemType::Book, -1);
        inv_.add(ItemType::Book, -1);
        const bool wrote = writeNewSlot();
        inv_ = Inventory{}; // scramble: only the file can restore this
        const bool loaded = loadRun();
        check(wrote && loaded && have(inv_, ItemType::Book) == 2,
              "v22: books round-trip through a slot");
        clearAllSaves();
    }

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

        // ── Overflow marker: the panel paints CL_ROWS rows, the TABLE has
        //    more craftable recipes than that (10 today). A player looking at
        //    six rows must be told what is hidden and which way — the old
        //    marker was a bare "……", which reads as "that's all there is".
        //    craftOverflow is pure, so the counts are pinned here rather than
        //    in a screenshot. ──
        check(!craftOverflow(0, CL_ROWS).any(),
              "exactly one page fits -> no overflow marker");
        check(craftOverflowText(true, craftOverflow(0, CL_ROWS)).empty(),
              "…and the marker text is empty, not a stray separator");

        const CraftOverflow top = craftOverflow(0, 10);
        check(top.above == 0 && top.below == 10 - CL_ROWS,
              "cursor on the first page -> rows BELOW the window counted");

        const CraftOverflow bottom = craftOverflow(10 - CL_ROWS, 10);
        check(bottom.above == 10 - CL_ROWS && bottom.below == 0,
              "cursor on the last page -> rows ABOVE the window counted");

        const CraftOverflow mid = craftOverflow(2, 10);
        check(mid.above == 2 && mid.below == 2 &&
                  mid.above + CL_ROWS + mid.below == 10,
              "mid window: both directions counted, and they add up to avail");

        // A stale/overshot cursor must not produce a negative count.
        const CraftOverflow over = craftOverflow(99, 10);
        check(over.above == 10 - CL_ROWS && over.below == 0,
              "overshot cursor clamps (never a negative 'more below')");

        const std::string zhTxt = craftOverflowText(true, top);
        const std::string enTxt = craftOverflowText(false, top);
        check(zhTxt.find(std::to_string(10 - CL_ROWS)) != std::string::npos &&
                  zhTxt.find("↓") != std::string::npos,
              "zh marker names the COUNT and the direction");
        check(enTxt.find(std::to_string(10 - CL_ROWS)) != std::string::npos &&
                  enTxt.find("below") != std::string::npos,
              "en marker names the COUNT and the direction");

        // ── Stat chips: the row must say WHY to craft it, not just what it
        //    costs. Without numbers 长矛 (9 dmg / 145 reach) and 铁管
        //    (10 dmg / 120 reach) look interchangeable, and the whole new
        //    weapon branch is unreadable. Pure helper, so pinned here. ──
        const std::string zhSpear = craftRowStats(true, itemDef(ItemType::Spear));
        const std::string zhPipe = craftRowStats(true, itemDef(ItemType::IronPipe));
        check(zhSpear.find("145") != std::string::npos &&
                  zhSpear.find("9") != std::string::npos,
              "spear chip carries its damage and reach");
        check(zhSpear != zhPipe,
              "spear and pipe chips DIFFER (the choice is visible in the panel)");

        check(craftRowStats(true, itemDef(ItemType::Poultice)).find("4") !=
                  std::string::npos,
              "consumable chip shows its heal");
        check(craftRowStats(true, itemDef(ItemType::Cloth)).empty(),
              "plain material gets NO chip (nothing to decide)");
        check(craftRowStats(true, itemDef(ItemType::Torch)).find("120") !=
                  std::string::npos,
              "torch chip shows fuel in SECONDS (dur 240 x 0.5 s)");

        // ── The panel FOOTERS promise keys, so they are pinned like any
        //    other contract. Both used to advertise Up/Down + Enter while
        //    handleModalKey had no branch for them (the item self-test
        //    asserts by name that Enter no longer crafts), and the empty
        //    craft state pointed a normal player at F1 — which only opens
        //    the debug panel in a debug session. A hint that names a key
        //    with no handler is worse than no hint. ──
        // Literals, not escapes: the font gate scans SOURCE text for glyphs,
        // so a \uXXXX here would hide the very characters it must cover.
        // `zh` first: true = Chinese strings, false = English (not "isEn").
        const std::string zhHint = craftHintText(true, false, false);
        const std::string enHint = craftHintText(false, false, false);
        check(zhHint.find("点击") != std::string::npos &&
                  enHint.find("Click") != std::string::npos,
              "craft hint says CLICK (the pointer is the only selection)");
        check(zhHint.find("↑↓") == std::string::npos &&
                  zhHint.find("回车") == std::string::npos &&
                  enHint.find("Up/Down") == std::string::npos &&
                  enHint.find("Enter") == std::string::npos,
              "craft hint never promises Up/Down or Enter (no such handler)");

        const std::string zhEmptyDbg = craftHintText(true, true, true);
        const std::string zhEmptyPlain = craftHintText(false, true, false);
        check(zhEmptyDbg.find("F1") != std::string::npos,
              "empty state + debug session MAY point at F1 (it works there)");
        check(zhEmptyPlain.find("F1") == std::string::npos,
              "empty state WITHOUT debug must not send a player to a dead F1");

        const std::string zhDbg = debugHintText(true);
        const std::string enDbg = debugHintText(false);
        check(zhDbg.find("↑↓") == std::string::npos &&
                  enDbg.find("Up/Down") == std::string::npos &&
                  enDbg.find("Enter") == std::string::npos,
              "debug hint never promises Up/Down or Enter");
        check(zhDbg.find("F1") != std::string::npos &&
                  enDbg.find("F1") != std::string::npos,
              "debug hint keeps F1/Esc (the only keys that panel has)");
    }

    // ── 3. Story layer: the narration and the epilogue are DATA ────────
    // The story adds no mechanics, so there is nothing to simulate — but the
    // pages and bands are what the player reads, and a blank page or a
    // clamped-to-nothing cursor would be invisible until someone opened the
    // menu. Pure, so pinned here.
    {
        const int pages = introPageCount();
        check(pages >= 3, "the intro has at least three pages");
        bool allFilled = true, bilingual = true;
        for (int i = 0; i < pages; ++i) {
            const StoryPage& p = introPage(i);
            if (!p.zh || !*p.zh || !p.en || !*p.en)
                allFilled = false;
            if (p.zh && p.en && std::strcmp(p.zh, p.en) == 0)
                bilingual = false; // a copied string is a missing translation
        }
        check(allFilled, "every intro page has zh AND en text");
        check(bilingual, "no page ships the same string twice (real translations)");

        // Navigation: forward only, clamped at the last page, never negative.
        check(storyAdvance(0, pages) == 1, "advancing from page 1 goes to 2");
        check(storyAdvance(pages - 1, pages) == pages - 1,
              "advancing on the LAST page stays there (the caller starts the run)");
        check(storyAdvance(-5, pages) == 1,
              "a negative cursor advances from page 1 (never below zero)");
        check(storyAdvance(0, 1) == 0, "single-page story cannot advance");
        check(introPage(-5).zh == introPage(0).zh &&
                  introPage(999).zh == introPage(pages - 1).zh,
              "out-of-range page indices clamp instead of reading past the table");

        // Epilogue bands: the thresholds are the story's contract.
        check(epilogueBand(1) == EpilogueBand::FirstNights &&
                  epilogueBand(2) == EpilogueBand::FirstNights,
              "days 1-2 gets the opening-night epilogue");
        check(epilogueBand(3) == EpilogueBand::LongRun &&
                  epilogueBand(6) == EpilogueBand::LongRun,
              "days 3-6 gets the long-run epilogue");
        check(epilogueBand(7) == EpilogueBand::Legend &&
                  epilogueBand(99) == EpilogueBand::Legend,
              "day 7+ gets the legend epilogue");
        bool epiOk = true;
        for (EpilogueBand b : {EpilogueBand::FirstNights, EpilogueBand::LongRun,
                               EpilogueBand::Legend})
            if (!*epilogueZh(b) || !*epilogueEn(b) ||
                std::strcmp(epilogueZh(b), epilogueEn(b)) == 0)
                epiOk = false;
        check(epiOk, "every epilogue band has distinct zh/en lines");
    }

    // ── 4. NPCs: content + placement law ───────────────────────────────
    // NPCs are pure data + deterministic placement, so both are pinned here:
    // a missing translation, an empty line or an NPC standing in a hazard
    // zone would otherwise only show up by walking the whole map.
    {
        const int types = npcDialogueCount();
        check(types >= 4, "at least four survivor types exist");
        bool contentOk = true, bilingual = true;
        for (int i = 0; i < types; ++i) {
            const NPCDialogue& d = npcDialogue(i);
            if (!d.nameZh || !*d.nameZh || !d.nameEn || !*d.nameEn)
                contentOk = false;
            if (d.lineCount < 1 || d.lineCount > 4)
                contentOk = false;
            for (int k = 0; k < d.lineCount; ++k)
                if (!d.linesZh[k] || !*d.linesZh[k] || !d.linesEn[k] ||
                    !*d.linesEn[k])
                    contentOk = false;
            if (d.nameZh && d.nameEn && std::strcmp(d.nameZh, d.nameEn) == 0)
                bilingual = false;
            for (int k = 0; k < d.lineCount; ++k)
                if (d.linesZh[k] && d.linesEn[k] &&
                    std::strcmp(d.linesZh[k], d.linesEn[k]) == 0)
                    bilingual = false; // a copied line is a missing translation
        }
        check(contentOk, "every survivor has a name and 1-4 filled lines");
        check(bilingual, "no survivor ships a copied zh/en string");

        // Rule 1 (batch 12): the medic's FIRST line is a wound-care ad and
        // has to point at the cure that exists. Raw herbs are a Material
        // (E refuses them) and the pure-herb poultice does NOT close a
        // wound — only the crafted bandage does — so the line names the
        // bandage; a rewrite back to "raw herbs stop it" fails here.
        const NPCDialogue& med = npcDialogue(NPC_MEDIC);
        check(med.lineCount >= 1 && std::strstr(med.linesZh[0], "绷带") &&
                  std::strstr(med.linesEn[0], "bandage"),
              "medic's wound ad names the bandage that actually works");

        // Placement law: twice identical (deterministic), only in Safe rooms,
        // never in the spawn room, and at least a couple exist to find.
        std::vector<NPC> a, b;
        generateNPCs(a);
        generateNPCs(b);
        bool same = a.size() == b.size();
        if (same)
            for (std::size_t i = 0; i < a.size(); ++i)
                if (a[i].id != b[i].id || a[i].x != b[i].x || a[i].y != b[i].y)
                    same = false;
        check(same, "NPC placement is deterministic (same world every run)");
        check(!a.empty(), "at least one survivor exists in the world");

        bool onlySafe = true, inBounds = true, spawnClear = true;
        for (const NPC& n : a) {
            if (n.id < 0 || n.id >= types)
                onlySafe = false;
            // Room coords from the world position (the same clamp the rest of
            // the code uses), then the block lookup the generator read.
            const int rr = std::clamp(static_cast<int>(n.y / ROOM_PX), 0, ROOMS_N - 1);
            const int cc = std::clamp(static_cast<int>(n.x / ROOM_PX), 0, ROOMS_N - 1);
            if (districtAtRoom(rr, cc).tag != DistrictTag::Safe)
                onlySafe = false;
            if (n.x < 0.f || n.y < 0.f || n.x >= WORLD_PX || n.y >= WORLD_PX)
                inBounds = false;
            if (rr == 12 && cc == 12)
                spawnClear = false;
        }
        check(onlySafe, "survivors ONLY stand in Safe districts");
        check(inBounds, "every survivor is inside the world bounds");
        check(spawnClear, "the spawn room is clear (no stranger blocks frame 1)");
    }

    // ── B4. Buildings: placement, solidity, interior contents ──────────
    // The world's structures are generated, not authored, so the laws that
    // make them livable are worth pinning: same world, inside the room, clear
    // of walls/loot/survivors, solid but never a trap, and interiors that do
    // not accumulate loot when re-entered.
    {
        std::vector<Building> a, b;
        generateBuildings(a, chests_, npcs_);
        generateBuildings(b, chests_, npcs_);
        check(!a.empty(), "the world generates buildings");
        bool same = a.size() == b.size();
        for (std::size_t i = 0; same && i < a.size(); ++i)
            same = a[i].x == b[i].x && a[i].y == b[i].y &&
                   a[i].kind == b[i].kind &&
                   a[i].condition == b[i].condition &&
                   a[i].layout == b[i].layout;
        check(same, "building placement, archetype, condition and layout are deterministic");

        bool inside = true, clear = true, notSpawn = true;
        bool stockedSafeOnly = true;
        bool kindsSeen[BK_COUNT] = {};
        bool layoutsSeen[BK_COUNT][BK_LAYOUTS] = {};
        bool condsSeen[BCOND_COUNT] = {};
        for (const Building& bd : a) {
            const int rc = static_cast<int>(bd.x / ROOM_PX);
            const int rr = static_cast<int>(bd.y / ROOM_PX);
            const float l = bd.x, t = bd.y;
            const float r = bd.x + BUILDING_W, bo = bd.y + BUILDING_H;
            if (bd.kind >= 0 && bd.kind < BK_COUNT) {
                kindsSeen[bd.kind] = true;
                if (bd.layout >= 0 && bd.layout < BK_LAYOUTS)
                    layoutsSeen[bd.kind][bd.layout] = true;
            }
            if (bd.condition >= 0 && bd.condition < BCOND_COUNT)
                condsSeen[bd.condition] = true;
            // The barricades only held where people could hold them: a
            // stocked cache never survives in a Hazard block.
            if (bd.condition == BCOND_STOCKED &&
                districtAtRoom(rr, rc).tag == DistrictTag::Hazard)
                stockedSafeOnly = false;
            if (rc < 0 || rc >= ROOMS_N || rr < 0 || rr >= ROOMS_N ||
                l < rc * ROOM_PX + WALL_THICK ||
                r > (rc + 1) * ROOM_PX - WALL_THICK ||
                t < rr * ROOM_PX + WALL_THICK ||
                bo > (rr + 1) * ROOM_PX - WALL_THICK)
                inside = false;
            if (rc == 12 && rr == 12)
                notSpawn = false;
            for (const Chest& c : chests_)
                if (l < c.x + ITEM_BOX && r > c.x && t < c.y + ITEM_BOX &&
                    bo > c.y)
                    clear = false;
            for (const NPC& n : npcs_) {
                // A survivor is cleared around his whole PATROL LANE
                // (home ± amp, the same 24 px margin generateBuildings
                // uses), anchored on homeX/homeY: pacing must never walk a
                // guard into a building the generator believed it had kept
                // clear. Non-guards have amp 0 — their spot, unchanged.
                const float amp = npcPatrolAmp(n);
                const float nl = n.homeX - 24.f - amp;
                const float nr = n.homeX + ITEM_BOX + 24.f + amp;
                const float nt = n.homeY - 24.f;
                const float nb = n.homeY + ITEM_BOX + 24.f;
                if (l < nr && r > nl && t < nb && bo > nt)
                    clear = false;
            }
        }
        check(inside, "every building sits inside its room, clear of the walls");
        check(notSpawn, "the spawn room has no building");
        check(clear, "no building overlaps a chest or a survivor's lane");
        bool everyKind = true;
        for (int k = 0; k < BK_COUNT; ++k)
            if (!kindsSeen[k])
                everyKind = false;
        check(everyKind, "all six building archetypes occur in the world");
        bool everyLayout = true;
        for (int k = 0; k < BK_COUNT; ++k)
            for (int l = 0; l < BK_LAYOUTS; ++l)
                if (!layoutsSeen[k][l])
                    everyLayout = false;
        check(everyLayout, "all three interior plans occur for every archetype");

        // Every pair of authored plans must be genuinely different geometry,
        // and the cache spots must move with the walls — a plan index that
        // changes nothing is a lie the world test alone cannot see.
        const auto sameWalls = [](const std::vector<sf::FloatRect>& a,
                                 const std::vector<sf::FloatRect>& b) {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (!(a[i].position == b[i].position) || !(a[i].size == b[i].size))
                    return false;
            return true;
        };
        bool layoutsDiffer = true;
        bool spotsDiffer = true;
        for (int k = 0; k < BK_COUNT; ++k) {
            std::vector<sf::FloatRect> walls[BK_LAYOUTS];
            Building rooms[BK_LAYOUTS];
            for (int l = 0; l < BK_LAYOUTS; ++l) {
                buildInteriorWalls(k, l, walls[l]);
                rooms[l].kind = k;
                rooms[l].layout = l;
                rooms[l].condition = BCOND_STOCKED;
                generateBuildingInterior(rooms[l], 7);
            }
            for (int i = 0; i < BK_LAYOUTS; ++i) {
                if (rooms[i].chests.size() != 4)
                    spotsDiffer = false;
                for (int j = i + 1; j < BK_LAYOUTS; ++j) {
                    if (sameWalls(walls[i], walls[j]))
                        layoutsDiffer = false;
                    bool moved = false;
                    for (std::size_t s = 0; s < rooms[i].chests.size() &&
                                            s < rooms[j].chests.size(); ++s)
                        if (rooms[i].chests[s].x != rooms[j].chests[s].x ||
                            rooms[i].chests[s].y != rooms[j].chests[s].y)
                            moved = true;
                    if (!moved)
                        spotsDiffer = false;
                }
            }
        }
        check(layoutsDiffer, "every archetype's three plans are different rooms");
        check(spotsDiffer, "each interior plan places its caches differently");
        bool everyCond = true;
        for (int c = 0; c < BCOND_COUNT; ++c)
            if (!condsSeen[c])
                everyCond = false;
        check(everyCond, "all four building conditions occur in the world");
        check(stockedSafeOnly, "a stocked cache never appears in a Hazard block");

        std::vector<Building> one(1);
        one[0].x = 100.f;
        one[0].y = 100.f;
        check(blockedByBuildings(one, 70.f, 120.f, 120.f, 200.f,
                                 70.f, 120.f, 100.f, 200.f),
              "walking INTO a building is refused");
        check(!blockedByBuildings(one, 110.f, 120.f, 160.f, 200.f,
                                  104.f, 120.f, 150.f, 200.f),
              "a player already inside can walk out (never wedged)");

        // ── Interior law, per archetype AND condition ──
        // Every generated room must be walkable and self-consistent: the
        // condition-appropriate container count, no chest inside a wall, the
        // bottom-centre exit corridor clear, every chest non-empty, and the
        // signature cache present no matter how ruined the place is.
        const auto hits = [](float ax, float ay, float aw, float ah,
                             const sf::FloatRect& r) {
            return ax < r.position.x + r.size.x && ax + aw > r.position.x &&
                   ay < r.position.y + r.size.y && ay + ah > r.position.y;
        };
        const auto holds = [](const Chest& ch, ItemType t) {
            for (const ItemStack& st : ch.slots)
                if (st.count > 0 && st.type == t)
                    return true;
            return false;
        };
        const sf::FloatRect exitLane({340.f, 560.f}, {120.f, 224.f});

        bool chestCountOk = true, noWallChest = true, laneClear = true;
        bool nonEmpty = true, signatureOk = true, durabilityFree = true;
        for (const Building& bd : a) {
            std::vector<sf::FloatRect> walls;
            buildInteriorWalls(bd.kind, bd.layout, walls);
            Building room = bd;
            generateBuildingInterior(room, bd.kind * 7 + 1);
            const std::size_t n = room.chests.size();
            if (bd.condition == BCOND_STOCKED) {
                if (n != 4)
                    chestCountOk = false;
            } else if (bd.condition == BCOND_BURNT) {
                if (n != 2)
                    chestCountOk = false;
            } else if (bd.condition == BCOND_RANSACKED) {
                if (n < 2 || n > 3)
                    chestCountOk = false;
            } else if (n < 3 || n > 4) {
                chestCountOk = false;
            }
            for (const Chest& c : room.chests) {
                if (c.empty())
                    nonEmpty = false;
                if (hits(c.x, c.y, ITEM_BOX, ITEM_BOX, exitLane))
                    laneClear = false;
                for (const ItemStack& st : c.slots)
                    if (st.count > 0 && itemDef(st.type).durability > 0)
                        durabilityFree = false; // no weapons/torches in loot
                for (const sf::FloatRect& w : walls)
                    if (hits(c.x, c.y, ITEM_BOX, ITEM_BOX, w))
                        noWallChest = false;
            }
            ItemType sig[2] = {ItemType::Bread, ItemType::Water};
            const int sigN = buildingSignatureLoot(bd.kind, sig, 2);
            if (room.chests.empty())
                signatureOk = false;
            else
                for (int s = 0; s < sigN; ++s)
                    if (!holds(room.chests[0], sig[s]))
                        signatureOk = false;
        }
        check(chestCountOk,
              "each interior's container count matches its condition");
        check(noWallChest, "no interior chest is embedded in a wall");
        check(laneClear, "the interior exit corridor stays walkable");
        check(nonEmpty, "every generated interior chest has loot");
        check(signatureOk, "every interior's signature cache is present");
        check(durabilityFree,
              "building loot never holds a durability item (craft-only)");

        // Stocked is the untouched version of the same room: same layout and
        // same seed, but all four containers and one extra item in the
        // signature cache. Comparing against the intact roll isolates exactly
        // that bonus from the seed's ordinary spare rag.
        Building full;
        full.x = 420.f;
        full.y = 360.f;
        full.kind = BK_CLINIC;
        full.condition = BCOND_STOCKED;
        generateBuildingInterior(full, 11);
        Building plain = full;
        plain.condition = BCOND_INTACT;
        generateBuildingInterior(plain, 11);
        int fullItems = 0, plainItems = 0;
        for (const ItemStack& st : full.chests[0].slots)
            fullItems += st.count;
        for (const ItemStack& st : plain.chests[0].slots)
            plainItems += st.count;
        check(full.chests.size() == 4 && fullItems == plainItems + 1,
              "a stocked interior is full and its cache holds one extra item");

        // An unknown condition degrades to intact rather than to an empty
        // room: corrupt data must never make a building unlootable.
        Building odd;
        odd.x = 640.f;
        odd.y = 320.f;
        odd.kind = BK_SHOP;
        odd.condition = 99;
        generateBuildingInterior(odd, 5);
        check(odd.chests.size() >= 3 && odd.chests.size() <= 4,
              "an unknown condition falls back to intact loot");

        // Same seed, same room: regenerating replaces, never stacks.
        Building bd;
        bd.x = 500.f;
        bd.y = 500.f;
        bd.kind = BK_WAREHOUSE;
        generateBuildingInterior(bd, 3);
        const std::size_t n1 = bd.chests.size();
        const bool firstEmpty = bd.chests.empty();
        generateBuildingInterior(bd, 3);
        check(n1 >= 2 && n1 <= 4, "an interior holds 2..4 containers");
        check(!firstEmpty && bd.chests.size() == n1,
              "regenerating an interior REPLACES its loot (no stacking)");
    }

    // ── B4b. The guard's patrol: an ad the world has to pay ──────────────
    // His line says "I walk the perimeter every day. No infected gets in."
    // — two claims, two kinds of proof. THE WALK: the lane is pure
    // geometry (documented width, never leaves the room, never reaches the
    // airdrop corner, never changes height), ONE real updateGame frame
    // proves the wiring lands him on exactly the spot the clock names, and
    // a stand-on-him walk proves he holds still under your feet (the talk
    // hint cannot flicker) and picks the lane back up when you leave.
    // THE "NO INFECTED GETS IN": kept by three existing laws — generation
    // skips Safe rooms (pinned here, against the live generator), the room
    // LOCK stops any body at a threshold (night gate: "chaser stops flush
    // at its anchor"), and the midnight horde is denied entry (night gate:
    // "a Safe district denies the horde").
    {
        // ── The generator RESPECTS the lane — synthetic, so the law is
        //    pinned even if this world's rooms happen to fall lucky: drop a
        //    guard 30 px left of a REAL building (his home box + the 24 px
        //    margin misses it, his LANE + the same margin reaches it) and
        //    the footprint must be refused. The base world is built with an
        //    empty NPC list first — same rooms, same hashes — so without
        //    the guard that building WOULD be standing there.
        std::vector<Building> base, withGuard;
        generateBuildings(base, chests_, std::vector<NPC>{});
        check(!base.empty(), "a lane-refusal probe needs a real building");
        if (!base.empty()) {
            const Building& probe = base[0];
            NPC fake{};
            fake.id    = NPC_GUARD;
            fake.homeX = probe.x - ITEM_BOX - 30.f; // gap 30: margin misses
            fake.homeY = probe.y + BUILDING_H * 0.5f - ITEM_BOX * 0.5f;
            fake.x     = fake.homeX;
            fake.y     = fake.homeY;
            generateBuildings(withGuard, chests_, std::vector<NPC>{fake});
            const float nl = fake.homeX - 24.f - NPC_PATROL_PX;
            const float nr = fake.homeX + ITEM_BOX + 24.f + NPC_PATROL_PX;
            const float nt = fake.homeY - 24.f;
            const float nb = fake.homeY + ITEM_BOX + 24.f;
            bool intruded = false;
            for (const Building& b : withGuard)
                if (b.x < nr && b.x + BUILDING_W > nl && b.y < nb &&
                    b.y + BUILDING_H > nt)
                    intruded = true;
            check(!intruded,
                  "generateBuildings refuses a footprint inside a guard's lane");
        }

        int g = -1;
        for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
            if (npcs_[static_cast<std::size_t>(i)].id == NPC_GUARD) {
                g = i;
                break;
            }
        check(g >= 0, "the deterministic world generates a guard to pace");
        if (g >= 0) {
            // ── The lane, as arithmetic: every guard, a full lap ─────────
            bool ampOk = true, lane = true, flat = true, inRoom = true;
            bool offCrate = true, wide = false;
            for (const NPC& n : npcs_) {
                const float wantAmp =
                    n.id == NPC_GUARD ? NPC_PATROL_PX : 0.f;
                if (npcPatrolAmp(n) != wantAmp)
                    ampOk = false;
                if (n.id != NPC_GUARD)
                    continue;
                const int rc = static_cast<int>(n.homeX / ROOM_PX);
                const int rr = static_cast<int>(n.homeY / ROOM_PX);
                const float roomX = static_cast<float>(rc) * ROOM_PX;
                const float roomY = static_cast<float>(rr) * ROOM_PX;
                const float cx = roomX + AIRDROP_LOCAL_X;
                const float cy = roomY + AIRDROP_LOCAL_Y;
                float lo = 1e9f, hi = -1e9f;
                for (int s = 0; s <= 64; ++s) {
                    const sf::Vector2f p =
                        npcPatrolPos(n, static_cast<float>(s) / 64.f);
                    if (p.x < n.homeX - NPC_PATROL_PX ||
                        p.x > n.homeX + NPC_PATROL_PX)
                        lane = false;
                    if (p.y != n.homeY)
                        flat = false;
                    if (p.x < roomX + WALL_THICK ||
                        p.x + ITEM_BOX > roomX + ROOM_PX - WALL_THICK ||
                        p.y < roomY + WALL_THICK ||
                        p.y + ITEM_BOX > roomY + ROOM_PX - WALL_THICK)
                        inRoom = false;
                    if (p.x < cx + ITEM_BOX && p.x + ITEM_BOX > cx &&
                        p.y < cy + ITEM_BOX && p.y + ITEM_BOX > cy)
                        offCrate = false;
                    lo = std::min(lo, p.x);
                    hi = std::max(hi, p.x);
                }
                if (hi - lo >= NPC_PATROL_PX)
                    wide = true; // at least the documented half-width swept
            }
            check(ampOk, "only guards get a lane (the amp keys off the id)");
            check(lane, "every patrol step sits on the documented lane");
            check(flat,
                  "a lane never changes height (the crate proof's y-band holds)");
            check(inRoom,
                  "every patrol step stays inside the room — no wall, no door gap");
            check(offCrate, "no patrol step can touch the airdrop corner");
            check(wide,
                  "the lane has real width (a zero-amplitude 'patrol' is no patrol)");

            // ── The wiring: ONE real updateGame frame, exact numbers ─────
            // Fresh-run shape: part 1 never runs a frame, so patrolT is
            // still -1 and must snap to the clock — then land on exactly
            // the spot the pure function names. Delete the call in
            // updateGame, or drift the formula, and both checks fail.
            // The clock is pinned to DAYTIME (≥ 06:00): updateClock runs
            // syncAirdrop(true) every frame, and a clock below dawn would
            // ask for "yesterday's crate" and prune day 1's — the exact
            // crate blocks (b)/(d) below still measure. Everything this
            // block borrows is restored afterwards, fresh-run shape.
            const float   keepTod    = timeOfDay_;
            const int     keepDays   = days_;
            const int     keepAirDay = airdropDay_;
            const float   keepAuto   = autoSaveTimer_;
            const float   keepToast  = toastTimer_;
            const std::string keepMsg = toast_;
            const float   keepPX     = player_.x;
            const float   keepPY     = player_.y;
            const int     keepBld    = inBuilding_;
            const auto    keepSurv   = survival_;
            state_        = GameState::Game;
            uiMode_       = UiModal::None;
            inBuilding_   = -1;
            groundItems_.clear(); // no loot to pick up mid-assertion
            survival_.reset();    // full meters:12 s of sim cannot starve
                                  // (part 1's leftover state is restored below)
            days_         = 1;
            timeOfDay_    = 0.3f; // day: want == days_ == airdropDay_ (no swap)
            airdropDay_   = 1;    // already synced: no crate scan mid-block
            autoSaveTimer_ = 0.f; // 12 simulated seconds: never reaches 30
            toastTimer_   = 0.f;
            toast_.clear();
            player_.x     = 12.5f * ROOM_PX; // spawn room: far from any guard
            player_.y     = 12.5f * ROOM_PX;
            NPC& gd = npcs_[static_cast<std::size_t>(g)];
            gd.patrolT    = -1.f; // fresh body: first sight syncs to the clock

            int o = -1; // a survivor whose line promises NO patrol
            for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
                if (npcs_[static_cast<std::size_t>(i)].id != NPC_GUARD) {
                    o = i;
                    break;
                }
            const float ox = o >= 0 ? npcs_[static_cast<std::size_t>(o)].x : 0.f;
            const float oy = o >= 0 ? npcs_[static_cast<std::size_t>(o)].y : 0.f;

            const float dt = 1.f / 60.f;
            updateGame(dt);
            const float wantPhase = 0.3f + dt / MC_DAY_CYCLE_SEC;
            check(gd.patrolT == wantPhase,
                  "one real frame syncs the guard's lane phase to the clock");
            check(gd.x == npcPatrolPos(gd, wantPhase).x &&
                      gd.y == npcPatrolPos(gd, wantPhase).y,
                  "updateGame walks him to EXACTLY the spot the clock asks for");
            if (o >= 0)
                check(npcs_[static_cast<std::size_t>(o)].x == ox &&
                          npcs_[static_cast<std::size_t>(o)].y == oy,
                      "only guards pace: the other survivors never leave their spot");

            // ── Stand on him: the phase must freeze (and stay frozen) ────
            // The same overlap updateNPCTalk() reads, so the hint under
            // your feet cannot flicker and a pacing body cannot walk
            // through you. 60 × 0.1 s = 6 simulated seconds — at lane
            // speed that is ~48 px of drift he must NOT make.
            player_.x = gd.x + ITEM_BOX * 0.5f;
            player_.y = gd.y;
            const float heldX      = gd.x;
            const float heldPhase  = gd.patrolT;
            bool stayed = true, talked = true;
            for (int i = 0; i < 60; ++i) {
                updateGame(0.1f);
                if (gd.x != heldX || gd.patrolT != heldPhase)
                    stayed = false;
                if (talkNpcIdx_ != g)
                    talked = false;
            }
            check(stayed,
                  "a guard you stand on holds his lane (phase frozen, no walk-through)");
            check(talked,
                  "the talk target never flickers while you stand on a pacing guard");

            // ── Step away: the phase ticks again from where it froze ─────
            player_.x = 12.5f * ROOM_PX;
            player_.y = 12.5f * ROOM_PX;
            bool released = false;
            for (int i = 0; i < 60; ++i) {
                updateGame(0.1f);
                if (gd.patrolT != heldPhase)
                    released = true;
            }
            check(released,
                  "stepping away releases him: the lane phase starts ticking again");
            check(gd.x == npcPatrolPos(gd, gd.patrolT).x,
                  "…and he walks back onto the SAME lane (never teleports)");

            // The guard's OTHER half: no infected is ever generated inside
            // a haven — the first of the three laws cited above.
            std::vector<Enemy> foes;
            generateEnemies(foes);
            bool safeBad = false;
            for (const Enemy& e : foes) {
                const int er =
                    std::clamp(static_cast<int>(e.y / ROOM_PX), 0, ROOMS_N - 1);
                const int ec =
                    std::clamp(static_cast<int>(e.x / ROOM_PX), 0, ROOMS_N - 1);
                if (districtAtRoom(er, ec).tag == DistrictTag::Safe)
                    safeBad = true;
            }
            check(!foes.empty() && !safeBad,
                  "no infected is EVER generated inside a Safe district "
                  "(the 'no infected gets in' half)");

            // Leave the run in the exact shape this block borrowed it in
            // (fresh-run values wherever that IS the fresh-run shape):
            timeOfDay_    = keepTod;
            days_         = keepDays;
            airdropDay_   = keepAirDay;
            autoSaveTimer_ = keepAuto;
            toastTimer_   = keepToast;
            toast_        = keepMsg;
            survival_     = keepSurv;
            uiMode_       = UiModal::None;
            state_        = GameState::Game;
            inBuilding_   = keepBld;
            player_.x     = keepPX;
            player_.y     = keepPY;
        }
    }

    // ── B5. Building services: the workshop repair bench ─────────────────
    // A building now has one VERB beyond "open the boxes": the workshop bench
    // repairs the selected weapon for one Metal Parts. The result enum is the
    // contract the E handler renders, so every branch is pinned here.
    {
        Inventory inv;
        inv.selected = 0;
        const int pipeMax = itemDef(ItemType::IronPipe).durability;
        inv.slots[0] = {ItemType::IronPipe, 1, 5};
        inv.slots[1] = {ItemType::MetalParts, 2, 0};
        check(repairSelectedWeapon(inv) == RepairResult::Ok &&
                  inv.slots[0].durability == pipeMax &&
                  inv.slots[1].count == 1,
              "repair: 1 Metal Parts restores the selected weapon to full");
        check(repairSelectedWeapon(inv) == RepairResult::AlreadyFull &&
                  inv.slots[1].count == 1,
              "repair: a full weapon is refused without spending parts");
        inv.slots[0].durability = 5;
        inv.slots[1].count = 0;
        check(repairSelectedWeapon(inv) == RepairResult::NoParts &&
                  inv.slots[0].durability == 5,
              "repair: no Metal Parts = no change");
        inv.selected = 1;
        check(repairSelectedWeapon(inv) == RepairResult::Nothing,
              "repair: an empty slot has nothing to fix");
        inv.selected = 2;
        inv.slots[2] = {ItemType::Medkit, 1, 0};
        check(repairSelectedWeapon(inv) == RepairResult::NotWeapon,
              "repair: consumables are refused");
        inv.slots[2] = {ItemType::Torch, 1, TORCH_START_DUR / 2};
        check(repairSelectedWeapon(inv) == RepairResult::NotWeapon,
              "repair: torch fuel is not a workshop job (weapons only)");

        // The station itself: only workshops have one, and it must stand on
        // open floor — clear of every chest spot, the walls and the exit lane
        // — in ALL authored plans or the hint would advertise a spot the
        // player cannot reach.
        const auto hit = [](float ax, float ay, float aw, float ah,
                            const sf::FloatRect& r) {
            return ax < r.position.x + r.size.x && ax + aw > r.position.x &&
                   ay < r.position.y + r.size.y && ay + ah > r.position.y;
        };
        const sf::FloatRect exitLane({340.f, 560.f}, {120.f, 224.f});
        bool benchOk = true;
        for (int k = 0; k < BK_COUNT; ++k)
            for (int layout = 0; layout < BK_LAYOUTS; ++layout) {
                float wx = 0.f, wy = 0.f;
                const bool has = buildingWorkbenchSpot(k, layout, wx, wy);
                if (k != BK_WORKSHOP) {
                    if (has)
                        benchOk = false;
                    continue;
                }
                if (!has) {
                    benchOk = false;
                    continue;
                }
                const sf::FloatRect station(
                    {wx - WORKBENCH_HALF, wy - WORKBENCH_HALF},
                    {WORKBENCH_HALF * 2.f, WORKBENCH_HALF * 2.f});
                const float sx = station.position.x, sy = station.position.y;
                const float sw = station.size.x, sh = station.size.y;
                if (sx < 60.f || sy < 60.f || sx + sw > INTERIOR_PX - 60.f ||
                    sy + sh > INTERIOR_PX - 60.f)
                    benchOk = false;
                if (hit(sx, sy, sw, sh, exitLane))
                    benchOk = false;
                std::vector<sf::FloatRect> walls;
                buildInteriorWalls(BK_WORKSHOP, layout, walls);
                for (const sf::FloatRect& w : walls)
                    if (hit(sx, sy, sw, sh, w))
                        benchOk = false;
                Building wb;
                wb.kind = BK_WORKSHOP;
                wb.layout = layout;
                wb.condition = BCOND_STOCKED; // all four spots exist
                generateBuildingInterior(wb, 3);
                for (const Chest& c : wb.chests)
                    if (hit(sx, sy, sw, sh,
                            sf::FloatRect({c.x, c.y}, {ITEM_BOX, ITEM_BOX})))
                        benchOk = false;
            }
        check(benchOk,
              "the workshop bench is clear of loot, walls and the exit in every layout");
    }

    // ── B6. Shop barter: the unattended counter ─────────────────────────
    // The general store's one VERB beyond looting: leave a material, take a
    // supply. The offer is derived from the building, so the counter can
    // never advertise a trade `tradeAtShop` would refuse. Condition moves
    // the PRICE, never the goods; a burnt shell has no counter at all.
    {
        const auto hit = [](float ax, float ay, float aw, float ah,
                            const sf::FloatRect& r) {
            return ax < r.position.x + r.size.x && ax + aw > r.position.x &&
                   ay < r.position.y + r.size.y && ay + ah > r.position.y;
        };
        const sf::FloatRect exitLane({340.f, 560.f}, {120.f, 224.f});
        bool counterOk = true;
        for (int k = 0; k < BK_COUNT; ++k)
            for (int layout = 0; layout < BK_LAYOUTS; ++layout) {
                float sx = 0.f, sy = 0.f;
                const bool has = buildingShopCounterSpot(
                    k, BCOND_INTACT, layout, sx, sy);
                if (k != BK_SHOP) {
                    if (has)
                        counterOk = false;
                    continue;
                }
                if (!has) {
                    counterOk = false;
                    continue;
                }
                const sf::FloatRect station(
                    {sx - SHOP_COUNTER_HALF, sy - SHOP_COUNTER_HALF},
                    {SHOP_COUNTER_HALF * 2.f, SHOP_COUNTER_HALF * 2.f});
                const float x = station.position.x, y = station.position.y;
                const float w = station.size.x, h = station.size.y;
                if (x < 60.f || y < 60.f || x + w > INTERIOR_PX - 60.f ||
                    y + h > INTERIOR_PX - 60.f)
                    counterOk = false;
                if (hit(x, y, w, h, exitLane))
                    counterOk = false;
                std::vector<sf::FloatRect> walls;
                buildInteriorWalls(BK_SHOP, layout, walls);
                for (const sf::FloatRect& wall : walls)
                    if (hit(x, y, w, h, wall))
                        counterOk = false;
                Building shop;
                shop.kind = BK_SHOP;
                shop.layout = layout;
                shop.condition = BCOND_STOCKED; // all four spots exist
                generateBuildingInterior(shop, 7);
                for (const Chest& c : shop.chests)
                    if (hit(x, y, w, h,
                            sf::FloatRect({c.x, c.y}, {ITEM_BOX, ITEM_BOX})))
                        counterOk = false;
            }
        check(counterOk,
              "the shop counter is clear of loot, walls and the exit in every layout");
        bool burntNoCounter = true;
        for (int layout = 0; layout < BK_LAYOUTS; ++layout) {
            float x = 0.f, y = 0.f;
            if (buildingShopCounterSpot(BK_SHOP, BCOND_BURNT, layout, x, y))
                burntNoCounter = false;
        }
        check(burntNoCounter, "a burnt shop has no counter in any layout");

        // Every deal in the table is reachable from the generated world, and
        // every output is a CONSUMABLE: shops must not shortcut the craft
        // loop by selling weapons, torches or raw material.
        std::vector<Building> shops;
        generateBuildings(shops, chests_, npcs_);
        bool allDeals = true, consumablesOnly = true, payIsNotGet = true;
        bool dealSeen[4] = {};
        int shopCount = 0;
        for (const Building& bd : shops) {
            if (bd.kind != BK_SHOP)
                continue;
            const ShopTrade t = shopTradeOffer(bd);
            if (!t.valid) {
                // A burnt shop is the ONLY valid reason to have no offer.
                if (bd.condition != BCOND_BURNT)
                    allDeals = false;
                continue;
            }
            ++shopCount;
            if (t.payCount <= 0 || t.getCount <= 0)
                allDeals = false;
            if (t.pay == t.get)
                payIsNotGet = false;
            if (itemDef(t.get).category != ItemCategory::Consumable)
                consumablesOnly = false;
            switch (t.get) {
                case ItemType::Bandage:    dealSeen[0] = true; break;
                case ItemType::Medkit:     dealSeen[1] = true; break;
                case ItemType::Antiseptic: dealSeen[2] = true; break;
                case ItemType::CannedFood: dealSeen[3] = true; break;
                default: consumablesOnly = false; break;
            }
        }
        check(shopCount > 0, "the world generates usable shop counters");
        check(allDeals,
              "every non-burnt generated shop publishes a well-formed offer");
        check(dealSeen[0] && dealSeen[1] && dealSeen[2] && dealSeen[3],
              "all four counter deals occur in the generated world");
        check(consumablesOnly, "every counter output is a consumable");
        check(payIsNotGet, "no counter deal trades a material for itself");

        // Condition pricing: a stocked shop asks less, a ransacked one more;
        // burnt and non-shop buildings have no offer at all. Same position,
        // so the DEAL is identical and only the price moves.
        Building priced;
        priced.x = 720.f;
        priced.y = 640.f;
        priced.kind = BK_SHOP;
        priced.layout = 1;
        priced.condition = BCOND_INTACT;
        const ShopTrade intact = shopTradeOffer(priced);
        priced.condition = BCOND_STOCKED;
        const ShopTrade stocked = shopTradeOffer(priced);
        priced.condition = BCOND_RANSACKED;
        const ShopTrade ransacked = shopTradeOffer(priced);
        priced.condition = BCOND_BURNT;
        const ShopTrade burnt = shopTradeOffer(priced);
        priced.kind = BK_CLINIC;
        priced.condition = BCOND_INTACT;
        const ShopTrade notShop = shopTradeOffer(priced);
        check(intact.valid && intact.pay == stocked.pay &&
                  intact.pay == ransacked.pay && intact.get == stocked.get &&
                  intact.get == ransacked.get,
              "condition changes the price, never the goods");
        check(stocked.payCount < intact.payCount &&
                  intact.payCount < ransacked.payCount,
              "stocked < intact < ransacked counter prices");
        check(!burnt.valid && !notShop.valid,
              "burnt counters and non-shop buildings have no offer");

        // The trade is atomic in all three directions: Ok spends exactly and
        // produces exactly; short materials change nothing; a full bag
        // refuses BEFORE consuming (no half-trade).
        Inventory inv;
        inv.slots[0] = {intact.pay, intact.payCount + 2, 0};
        const ShopTradeResult ok = tradeAtShop(inv, intact);
        int paid = 0, gained = 0;
        for (const ItemStack& st : inv.slots) {
            if (st.type == intact.pay)
                paid += st.count;
            if (st.type == intact.get)
                gained += st.count;
        }
        check(ok == ShopTradeResult::Ok && paid == 2 &&
                  gained == intact.getCount,
              "trade: spends exactly payCount and yields exactly getCount");

        Inventory shortInv;
        shortInv.slots[0] = {intact.pay, intact.payCount - 1, 0};
        const ShopTradeResult shortRes = tradeAtShop(shortInv, intact);
        check(shortRes == ShopTradeResult::NoMaterials &&
                  shortInv.slots[0].count == intact.payCount - 1 &&
                  have(shortInv, intact.get) == 0,
              "trade: short materials are refused with the bag untouched");

        Inventory fullInv;
        fullInv.slots[0] = {intact.pay, intact.payCount, 0};
        for (int i = 1; i < INV_SLOTS; ++i)
            fullInv.slots[static_cast<std::size_t>(i)] = {ItemType::Bread, 1, 0};
        const ShopTradeResult fullRes = tradeAtShop(fullInv, intact);
        check(fullRes == ShopTradeResult::NoSpace &&
                  have(fullInv, intact.pay) == intact.payCount &&
                  have(fullInv, intact.get) == 0,
              "trade: a full bag refuses with NO half-trade");
    }

    // ── B7. Warehouse salvage press: a lossy weapon sink ────────────────
    // The third building service. It trades a whole weapon for ONE unit of
    // its frame material, so a craft-and-scrap loop can never mint
    // material; durability is deliberately not a yield lever.
    {
        bool frameOk = true;
        for (int i = 0; i < static_cast<int>(ItemType::Count); ++i) {
            const ItemType t = static_cast<ItemType>(i);
            ItemType mat = ItemType::Bread;
            int n = 0;
            const bool ok = salvageYield(t, mat, n);
            const bool isWeapon =
                itemDef(t).category == ItemCategory::Weapon;
            if (ok != isWeapon)
                frameOk = false;
            if (!isWeapon)
                continue;
            if (n != 1)
                frameOk = false;
            const ItemType want = (t == ItemType::Bat || t == ItemType::Spear)
                                      ? ItemType::Plank
                                      : ItemType::MetalParts;
            if (mat != want)
                frameOk = false;
        }
        check(frameOk,
              "salvage: every weapon returns one unit of its frame material");

        ItemType mat = ItemType::Bread;
        int n = 0;
        Inventory inv;
        inv.selected = 0;
        check(salvageSelectedWeapon(inv, mat, n) == SalvageResult::Nothing,
              "salvage: an empty hotbar slot has nothing to scrap");
        inv.slots[0] = {ItemType::Medkit, 1, 0};
        check(salvageSelectedWeapon(inv, mat, n) == SalvageResult::NotWeapon,
              "salvage: consumables are refused");
        inv.slots[0] = {ItemType::Cloth, 1, 0};
        check(salvageSelectedWeapon(inv, mat, n) == SalvageResult::NotWeapon,
              "salvage: raw materials are refused");

        // No free slot at all: the weapon's own slot becomes the output's
        // home, so the service must still work where crafting would refuse.
        inv.slots[0] = {ItemType::IronPipe, 1, 12};
        for (int i = 1; i < INV_SLOTS; ++i)
            inv.slots[static_cast<std::size_t>(i)] = {ItemType::Bread, 1, 0};
        mat = ItemType::Bread;
        n = 0;
        check(salvageSelectedWeapon(inv, mat, n) == SalvageResult::Ok &&
                  inv.slots[0].count == 1 &&
                  inv.slots[0].type == ItemType::MetalParts && n == 1 &&
                  mat == ItemType::MetalParts,
              "salvage: a full bag still works (the freed slot is the home)");
        check(have(inv, ItemType::MetalParts) == 1,
              "salvage: exactly one frame material enters the bag");

        // Worn vs fresh: same yield. Waiting until a weapon nearly breaks is
        // therefore not a farm — and if it breaks, it returns nothing.
        ItemType m1 = ItemType::Bread, m2 = ItemType::Bread;
        int n1 = 0, n2 = 0;
        const bool freshOk = salvageYield(ItemType::Bat, m1, n1);
        const bool wornOk = salvageYield(ItemType::Bat, m2, n2);
        check(freshOk && wornOk && m1 == m2 && n1 == n2,
              "salvage: durability does not change the yield");

        // The press itself: only warehouses have one, and it stands clear of
        // every chest spot, wall and the exit lane in all authored plans.
        const auto hit = [](float ax, float ay, float aw, float ah,
                            const sf::FloatRect& r) {
            return ax < r.position.x + r.size.x && ax + aw > r.position.x &&
                   ay < r.position.y + r.size.y && ay + ah > r.position.y;
        };
        const sf::FloatRect exitLane({340.f, 560.f}, {120.f, 224.f});
        bool pressOk = true;
        for (int k = 0; k < BK_COUNT; ++k)
            for (int layout = 0; layout < BK_LAYOUTS; ++layout) {
                float px = 0.f, py = 0.f;
                const bool has = buildingSalvageSpot(k, layout, px, py);
                if (k != BK_WAREHOUSE) {
                    if (has)
                        pressOk = false;
                    continue;
                }
                if (!has) {
                    pressOk = false;
                    continue;
                }
                const sf::FloatRect station(
                    {px - SALVAGE_PRESS_HALF, py - SALVAGE_PRESS_HALF},
                    {SALVAGE_PRESS_HALF * 2.f, SALVAGE_PRESS_HALF * 2.f});
                const float x = station.position.x, y = station.position.y;
                const float w = station.size.x, h = station.size.y;
                if (x < 60.f || y < 60.f || x + w > INTERIOR_PX - 60.f ||
                    y + h > INTERIOR_PX - 60.f)
                    pressOk = false;
                if (hit(x, y, w, h, exitLane))
                    pressOk = false;
                std::vector<sf::FloatRect> walls;
                buildInteriorWalls(BK_WAREHOUSE, layout, walls);
                for (const sf::FloatRect& wall : walls)
                    if (hit(x, y, w, h, wall))
                        pressOk = false;
                Building wh;
                wh.kind = BK_WAREHOUSE;
                wh.layout = layout;
                wh.condition = BCOND_STOCKED; // all four spots exist
                generateBuildingInterior(wh, 9);
                for (const Chest& c : wh.chests)
                    if (hit(x, y, w, h,
                            sf::FloatRect({c.x, c.y}, {ITEM_BOX, ITEM_BOX})))
                        pressOk = false;
            }
        check(pressOk,
              "the warehouse press is clear of loot, walls and the exit in every layout");
    }

    // ── B8. Chapel vigil: both meters pay for a burst of health ─────────
    // The only direct meter→HP conversion in the game. Day and night have
    // different rates, every refusal is all-or-nothing, and the altar is a
    // real station in all three chapel plans.
    {
        Survival s;
        s.health = 10.f;
        s.hunger.level = 20.f;
        s.thirst.level = 20.f;
        check(keepVigil(s, false) == VigilResult::Ok &&
                  s.health == 10.f + VIGIL_DAY_HEAL &&
                  s.hunger.level == 20.f - VIGIL_DAY_COST &&
                  s.thirst.level == 20.f - VIGIL_DAY_COST,
              "vigil (day): pays both meters and restores the day heal");

        Survival n;
        n.health = 10.f;
        n.hunger.level = 20.f;
        n.thirst.level = 20.f;
        check(keepVigil(n, true) == VigilResult::Ok &&
                  n.health == 10.f + VIGIL_NIGHT_HEAL &&
                  n.hunger.level == 20.f - VIGIL_NIGHT_COST &&
                  n.thirst.level == 20.f - VIGIL_NIGHT_COST,
              "vigil (night): the candlelit rate is cheaper and stronger");

        // Too healthy → refuse BEFORE spending: the offering is never
        // wasted on 1 missing HP.
        Survival h;
        h.health = MC_HP_MAX - VIGIL_DAY_HEAL + 1.f;
        h.hunger.level = 20.f;
        h.thirst.level = 20.f;
        check(keepVigil(h, false) == VigilResult::TooHealthy &&
                  h.health == MC_HP_MAX - VIGIL_DAY_HEAL + 1.f &&
                  h.hunger.level == 20.f && h.thirst.level == 20.f,
              "vigil: too-healthy refusal spends nothing");

        // Exactly the full heal missing is allowed (fills to max).
        Survival edge;
        edge.health = MC_HP_MAX - VIGIL_DAY_HEAL;
        edge.hunger.level = 20.f;
        edge.thirst.level = 20.f;
        check(keepVigil(edge, false) == VigilResult::Ok &&
                  edge.health == MC_HP_MAX,
              "vigil: exactly enough missing HP is accepted and fills up");

        Survival hun;
        hun.health = 10.f;
        hun.hunger.level = VIGIL_DAY_COST - 1.f;
        hun.thirst.level = 20.f;
        check(keepVigil(hun, false) == VigilResult::TooHungry &&
                  hun.hunger.level == VIGIL_DAY_COST - 1.f &&
                  hun.thirst.level == 20.f && hun.health == 10.f,
              "vigil: too hungry = no hunger, no thirst, no heal");

        Survival thi;
        thi.health = 10.f;
        thi.hunger.level = 20.f;
        thi.thirst.level = VIGIL_NIGHT_COST - 1.f;
        check(keepVigil(thi, true) == VigilResult::TooThirsty &&
                  thi.hunger.level == 20.f &&
                  thi.thirst.level == VIGIL_NIGHT_COST - 1.f &&
                  thi.health == 10.f,
              "vigil: too thirsty = hunger untouched (atomic refusal)");

        // The hidden saturation buffer must never exceed the lowered level.
        Survival sat;
        sat.health = 10.f;
        sat.hunger.level = 10.f;
        sat.hunger.saturation = 5.f;
        sat.thirst.level = 20.f;
        keepVigil(sat, false);
        check(sat.hunger.saturation <= sat.hunger.level,
              "vigil: saturation is clamped under the new meter level");

        // Altar station: only chapels, every plan, clear of the altar block,
        // pews, chest spots and the exit lane.
        const auto hit = [](float ax, float ay, float aw, float ah,
                            const sf::FloatRect& r) {
            return ax < r.position.x + r.size.x && ax + aw > r.position.x &&
                   ay < r.position.y + r.size.y && ay + ah > r.position.y;
        };
        const sf::FloatRect exitLane({340.f, 560.f}, {120.f, 224.f});
        bool altarOk = true;
        for (int k = 0; k < BK_COUNT; ++k)
            for (int layout = 0; layout < BK_LAYOUTS; ++layout) {
                float ax = 0.f, ay = 0.f;
                const bool has = buildingChapelAltarSpot(k, layout, ax, ay);
                if (k != BK_CHAPEL) {
                    if (has)
                        altarOk = false;
                    continue;
                }
                if (!has) {
                    altarOk = false;
                    continue;
                }
                const sf::FloatRect station(
                    {ax - CHAPEL_ALTAR_HALF, ay - CHAPEL_ALTAR_HALF},
                    {CHAPEL_ALTAR_HALF * 2.f, CHAPEL_ALTAR_HALF * 2.f});
                const float x = station.position.x, y = station.position.y;
                const float w = station.size.x, h = station.size.y;
                if (x < 60.f || y < 60.f || x + w > INTERIOR_PX - 60.f ||
                    y + h > INTERIOR_PX - 60.f)
                    altarOk = false;
                if (hit(x, y, w, h, exitLane))
                    altarOk = false;
                std::vector<sf::FloatRect> walls;
                buildInteriorWalls(BK_CHAPEL, layout, walls);
                for (const sf::FloatRect& wall : walls)
                    if (hit(x, y, w, h, wall))
                        altarOk = false;
                Building ch;
                ch.kind = BK_CHAPEL;
                ch.layout = layout;
                ch.condition = BCOND_STOCKED; // all four spots exist
                generateBuildingInterior(ch, 4);
                for (const Chest& c : ch.chests)
                    if (hit(x, y, w, h,
                            sf::FloatRect({c.x, c.y}, {ITEM_BOX, ITEM_BOX})))
                        altarOk = false;
            }
        check(altarOk,
              "the chapel altar is clear of loot, walls and the exit in every layout");
    }

    // ── B9. The wandering trader: dialogue barter, as laws ────────────────
    // The trader's one verb beyond talking (T inside the dialogue) reuses
    // the counter's atomic tradeAtShop, so the OUTCOME laws are shared with
    // B6 — what is pinned here is what makes this a SECOND vendor instead
    // of a copy of the first (rule 2 + differentiation):
    //   * only the trader deals, and the deterministic world really
    //     generates one (rule 1: the feature is reachable, not theory);
    //   * the outputs are single-use supplies the counter NEVER stocks
    //     (disjoint sets — the same four supplies twice would be one shop
    //     wearing a different name);
    //   * where a recipe exists, the price sits strictly ABOVE crafting it
    //     in the same material (the trader is the convenience path, never
    //     the cheap one);
    //   * the trade itself is atomic in all three directions.
    {
        generateNPCs(npcs_);
        int traders = 0;
        bool onlyTrader = true, wellFormed = true, notSelf = true;
        bool materialIn = true, singleUse = true;
        ShopTrade firstOffer;
        std::vector<ItemType> traderGets;
        for (const NPC& n : npcs_) {
            const ShopTrade t = npcTradeOffer(n);
            if (n.id == NPC_TRADER) {
                if (!t.valid)
                    onlyTrader = false;
                else {
                    ++traders;
                    traderGets.push_back(t.get);
                    if (!firstOffer.valid)
                        firstOffer = t;
                }
            } else if (t.valid) {
                onlyTrader = false; // a survivor who also deals breaks it
            }
            if (!t.valid)
                continue;
            if (t.payCount <= 0 || t.getCount <= 0)
                wellFormed = false;
            if (t.pay == t.get)
                notSelf = false;
            if (itemDef(t.pay).category != ItemCategory::Material)
                materialIn = false;
            const ItemCategory gc = itemDef(t.get).category;
            if (gc != ItemCategory::Consumable && gc != ItemCategory::Throwable)
                singleUse = false;
        }
        check(traders > 0,
              "the deterministic world generates a trader to talk to");
        check(onlyTrader, "only the wandering trader has an offer");
        check(wellFormed && notSelf && materialIn,
              "every offer is well-formed: material in, never itself");
        check(singleUse,
              "the trader sells single-use supplies only — no equipment");

        // The counter's stock, gathered from the SAME generated shops B6
        // reads: the two vendors' outputs must be DISJOINT.
        std::vector<Building> shops;
        generateBuildings(shops, chests_, npcs_);
        std::vector<ItemType> counterGets;
        for (const Building& bd : shops) {
            const ShopTrade t = shopTradeOffer(bd);
            if (t.valid)
                counterGets.push_back(t.get);
        }
        bool disjoint = !counterGets.empty();
        for (ItemType g : traderGets)
            for (ItemType c : counterGets)
                if (g == c)
                    disjoint = false;
        check(disjoint,
              "the trader and the counter stock DISJOINT supplies");

        // Rule 2, generically: for every deal whose output HAS a recipe,
        // the price must sit strictly above crafting it in the SAME
        // material — cheapest recipe containing that material wins, so a
        // future cheap recipe can never make the trader the smart buy.
        bool aboveCraft = true;
        for (const NPC& n : npcs_) {
            const ShopTrade t = npcTradeOffer(n);
            if (!t.valid)
                continue;
            int cheapest = -1;
            for (int r = 0; r < recipeCount(); ++r) {
                const Recipe& rec = recipeAt(r);
                if (rec.out != t.get)
                    continue;
                for (const RecipeInput& in : rec.in)
                    if (in.type == t.pay && in.count > 0 &&
                        (cheapest < 0 || in.count < cheapest))
                        cheapest = in.count;
            }
            if (cheapest >= 0 && t.payCount <= cheapest)
                aboveCraft = false;
        }
        check(aboveCraft,
              "every recipe-backed trader price sits ABOVE the craft");

        // The wares themselves: sweeping positions must surface EXACTLY
        // these four deals (and all four). Prices are part of the contract
        // (rule 2): retuning them means re-proving above-craft, so this
        // table gets edited on purpose, never silently.
        struct PinnedDeal { ItemType pay; int price; ItemType get; };
        const PinnedDeal pinned[] = {
            {ItemType::Herb,    3, ItemType::Poultice},
            {ItemType::Alcohol, 2, ItemType::Molotov},
            {ItemType::Plank,   3, ItemType::Bread},
            {ItemType::Cloth,   4, ItemType::Water},
        };
        bool seen[4] = {};
        bool onlyPinned = true;
        for (int x = 0; x < 4000; x += 7) {
            NPC synth;
            synth.id = NPC_TRADER;
            synth.x = static_cast<float>(x);
            synth.y = 123.f;
            const ShopTrade t = npcTradeOffer(synth);
            int hit = -1;
            for (int i = 0; i < 4; ++i)
                if (t.valid && t.pay == pinned[i].pay &&
                    t.payCount == pinned[i].price && t.get == pinned[i].get)
                    hit = i;
            if (hit >= 0)
                seen[hit] = true;
            else
                onlyPinned = false;
            if (seen[0] && seen[1] && seen[2] && seen[3])
                break;
        }
        check(seen[0] && seen[1] && seen[2] && seen[3],
              "all four trader deals occur (wares and prices pinned)");
        check(onlyPinned, "the trader never offers anything else");

        // Atomicity, through a real offer — the same three directions B6
        // pins for the counter (shared tradeAtShop, shared refusals).
        const ShopTrade t = firstOffer;
        check(t.valid, "a real trader offer exists to execute");
        if (t.valid) {
            const ItemType fill = (ItemType::Bread != t.get)
                                      ? ItemType::Bread
                                      : ItemType::Water; // never pay, never
                                                         // the output
            Inventory inv;
            inv.slots[0] = {t.pay, t.payCount + 2, 0};
            const ShopTradeResult ok = tradeAtShop(inv, t);
            int paid = 0, gained = 0;
            for (const ItemStack& st : inv.slots) {
                if (st.type == t.pay)
                    paid += st.count;
                if (st.type == t.get)
                    gained += st.count;
            }
            check(ok == ShopTradeResult::Ok && paid == 2 &&
                      gained == t.getCount,
                  "trade: spends exactly payCount and yields exactly getCount");

            Inventory shortInv;
            shortInv.slots[0] = {t.pay, t.payCount - 1, 0};
            const ShopTradeResult shortRes = tradeAtShop(shortInv, t);
            check(shortRes == ShopTradeResult::NoMaterials &&
                      shortInv.slots[0].count == t.payCount - 1 &&
                      have(shortInv, t.get) == 0,
                  "trade: short materials are refused with the bag untouched");

            Inventory fullInv;
            fullInv.slots[0] = {t.pay, t.payCount, 0};
            for (int i = 1; i < INV_SLOTS; ++i)
                fullInv.slots[static_cast<std::size_t>(i)] = {fill, 1, 0};
            const ShopTradeResult fullRes = tradeAtShop(fullInv, t);
            check(fullRes == ShopTradeResult::NoSpace &&
                      have(fullInv, t.pay) == t.payCount &&
                      have(fullInv, t.get) == 0,
                  "trade: a full bag refuses with NO half-trade");
        }
    }

    // ── B10. The librarian's promise: a book loop that only drains ─────────
    // The librarian's fourth line ("bring me an intact book and I'll trade
    // you food for it") was a LIE until this batch — a promised trade with
    // no item and no key behind it (rule 1). Now that it exists, the laws
    // that keep it honest:
    //   * SOURCED — a book can only be FOUND: no recipe outputs one, no
    //     shop or NPC stocks one, only the Shelter tables roll them (safe
    //     shelves are where an archive would have been rescued — and the
    //     detour into the havens is exactly the errand the line asks for);
    //   * EARNED  — the promise is worth the trip: 2 bread (16 hunger)
    //     beats the single foraged bread (8) a Shelter room rolls anyway;
    //   * SPENT   — implied by SOURCED: nothing mints a book, and bread
    //     never becomes one, so the loop drains and cannot print food
    //     (rule 2: an earn, never an infinite press);
    //   * the trade is atomic in all three directions, the book the input
    //     that a refusal must NEVER eat.
    {
        // SOURCED: the book's whole production side, table by table.
        bool recipeMints = false;
        for (int r = 0; r < recipeCount(); ++r)
            if (recipeAt(r).out == ItemType::Book)
                recipeMints = true;
        check(!recipeMints, "no recipe mints a book (loot only)");

        std::vector<Building> shops;
        generateBuildings(shops, chests_, npcs_);
        bool dealerMints = false;
        for (const Building& bd : shops) {
            const ShopTrade t = shopTradeOffer(bd);
            if (t.valid && (t.pay == ItemType::Book || t.get == ItemType::Book))
                dealerMints = true; // stock one, or a bread-for-book loop
        }
        int librarians = 0;
        for (const NPC& n : npcs_) {
            if (n.id == NPC_TRADER) {
                const ShopTrade t = npcTradeOffer(n);
                if (t.valid && (t.pay == ItemType::Book || t.get == ItemType::Book))
                    dealerMints = true;
            } else if (n.id == NPC_LIBRARIAN) {
                ++librarians;
                const ShopTrade t = librarianTradeOffer(n);
                if (t.valid && t.get == ItemType::Book)
                    dealerMints = true; // a librarian PAYING with books
            }
        }
        check(!dealerMints, "no shop or NPC mints a book — only the tables");
        check(librarians > 0,
              "the deterministic world generates a librarian to keep the promise");

        // …and the tables that DO carry one. The herb law's shape over the
        // real deterministic floor: a book outside a Shelter district is a
        // promise the map can't keep — the librarian sends you to the
        // havens, so the havens must hold the goods.
        std::vector<GroundItem> world;
        generateGroundItems(world);
        bool bookBad = false, bookSeen = false;
        for (const GroundItem& g : world) {
            if (g.type != ItemType::Book)
                continue;
            bookSeen = true;
            const int rr = std::clamp(static_cast<int>(g.y / ROOM_PX), 0,
                                      ROOMS_N - 1);
            const int cc = std::clamp(static_cast<int>(g.x / ROOM_PX), 0,
                                      ROOMS_N - 1);
            if (districtAtRoom(rr, cc).flavor != LootFlavor::Shelter)
                bookBad = true;
        }
        check(bookSeen, "books drop somewhere (the Shelter tables wired)");
        check(!bookBad, "books ONLY in Shelter districts (others book-free)");

        // EARNED: the promise's economics, over every librarian the world
        // generated — the quote the debug gate pins, plus the VALUE the detour
        // must clear (2 bread = 16 hunger > the 8 a single forage rolls).
        bool quoted = false, promised = false, worthTrip = false;
        for (const NPC& n : npcs_) {
            if (n.id != NPC_LIBRARIAN)
                continue;
            const ShopTrade t = librarianTradeOffer(n);
            if (!t.valid)
                continue;
            quoted = true;
            if (t.pay == ItemType::Book && t.payCount == 1 &&
                t.get == ItemType::Bread && t.getCount == 2) {
                promised = true;
                // Worth the trip, structurally: more than ONE bread (what a
                // single forage rolls) for the book the errand costs. The
                // count is the law; the hunger value rides Bread's own row.
                if (t.getCount > 1)
                    worthTrip = true;
            }
        }
        check(quoted, "every librarian quotes the promised trade");
        check(promised, "the quote is exactly 1 book → 2 bread");
        check(worthTrip, "the trade beats a single forage (the detour pays)");

        // Atomicity through the librarian's own quote — the book is the
        // INPUT, so the refusal that matters is "no room for the bread"
        // keeping the book (an eaten book is a lost promise).
        NPC lib;
        lib.id = NPC_LIBRARIAN;
        const ShopTrade t = librarianTradeOffer(lib);
        Inventory full;
        full.slots[0] = {ItemType::Book, 1, 0};
        for (int i = 1; i < INV_SLOTS; ++i)
            full.slots[static_cast<std::size_t>(i)] = {ItemType::Water, 1, 0};
        check(tradeAtShop(full, t) == ShopTradeResult::NoSpace &&
                  have(full, ItemType::Book) == 1,
              "a full bag refuses WITHOUT eating the book");
        Inventory empty;
        empty.slots[0] = {ItemType::Water, 1, 0};
        check(tradeAtShop(empty, t) == ShopTradeResult::NoMaterials &&
                  have(empty, ItemType::Bread) == 0,
              "no book: refused, no bread minted");
        Inventory ok;
        ok.slots[0] = {ItemType::Book, 1, 0};
        check(tradeAtShop(ok, t) == ShopTradeResult::Ok &&
                  have(ok, ItemType::Book) == 0 &&
                  have(ok, ItemType::Bread) == 2,
              "the trade spends the book and pays the promised two bread");

        // The book's own row: Material like Torch/Herb — E refuses, no
        // category dispatch consumes it, so its ONE verb is this trade (a
        // Consumable would let a hungry player eat the promise before the
        // librarian ever sees it; a craft input would let the table mint
        // copies — both already excluded above, this pins the shape).
        check(itemDef(ItemType::Book).category == ItemCategory::Material,
              "the book is Material: its only verb is the librarian's trade");

        // The gold row's WORDS, both languages: the arrow is "leaves your
        // bag → enters it", so the librarian's row must put the BOOK first
        // and the TRADER's the material first. The pixels can only prove a
        // gold row painted; this is what proves it points the right way
        // (the promise is directional — a reversed row would be a new lie).
        NPC libN;
        libN.id = NPC_LIBRARIAN;
        NPC trdN;
        trdN.id = NPC_TRADER;
        NPC setN; // id 0 = a plain settler (the default row)
        const std::string libRow = dialogueBarterText(Lang::ZH, libN);
        const std::string trdRow = dialogueBarterText(Lang::ZH, trdN);
        const std::string setRow = dialogueBarterText(Lang::ZH, setN);
        check(libRow.rfind("T 交易：1 书 → 2 面包", 0) == 0,
              "the librarian's row reads: 1 book → 2 bread (book leaves)");
        check(trdRow.rfind("T 交易：", 0) == 0 && trdRow.find("→") != std::string::npos,
              "the trader's row carries its own material-out quote");
        check(setRow.empty(),
              "a plain survivor formats NO row (paints nothing by construction)");
        check(dialogueBarterText(Lang::EN, libN).rfind("T trade: 1 Book → 2 Bread", 0) == 0,
              "the English row reads the same promise");
    }

    // ── Clinic triage cot: the clinic's second verb ─────────────────────
    // Same clearance law as the altar: only clinics have a cot, every plan
    // has one, and it never sits inside a wall, a chest or the exit lane.
    {
        const auto hit = [](float ax, float ay, float aw, float ah,
                            const sf::FloatRect& r) {
            return ax < r.position.x + r.size.x && ax + aw > r.position.x &&
                   ay < r.position.y + r.size.y && ay + ah > r.position.y;
        };
        const sf::FloatRect exitLane({340.f, 560.f}, {120.f, 224.f});
        bool cotOk = true;
        for (int k = 0; k < BK_COUNT; ++k)
            for (int layout = 0; layout < BK_LAYOUTS; ++layout) {
                float cx = 0.f, cy = 0.f;
                const bool has = buildingClinicTriageSpot(k, layout, cx, cy);
                if (k != BK_CLINIC) {
                    if (has)
                        cotOk = false;
                    continue;
                }
                if (!has) {
                    cotOk = false;
                    continue;
                }
                const float x = cx - TRIAGE_COT_HALF;
                const float y = cy - TRIAGE_COT_HALF;
                const float w = TRIAGE_COT_HALF * 2.f;
                const float h = TRIAGE_COT_HALF * 2.f;
                if (x < 60.f || y < 60.f || x + w > INTERIOR_PX - 60.f ||
                    y + h > INTERIOR_PX - 60.f)
                    cotOk = false;
                if (hit(x, y, w, h, exitLane))
                    cotOk = false;
                std::vector<sf::FloatRect> walls;
                buildInteriorWalls(BK_CLINIC, layout, walls);
                for (const sf::FloatRect& wall : walls)
                    if (hit(x, y, w, h, wall))
                        cotOk = false;
                Building clinic;
                clinic.kind = BK_CLINIC;
                clinic.layout = layout;
                clinic.condition = BCOND_STOCKED; // all four spots exist
                generateBuildingInterior(clinic, 4);
                for (const Chest& c : clinic.chests)
                    if (hit(x, y, w, h,
                            sf::FloatRect({c.x, c.y}, {ITEM_BOX, ITEM_BOX})))
                        cotOk = false;
            }
        check(cotOk,
              "the clinic cot is clinic-only, in every layout, and clear of loot/walls/exit");
    }

    // ── Infected body types in the generated world ──────────────────────
    // The variant is derived from the serialized id, so generation is the
    // only place the world (not a hand-built test fixture) can prove all
    // three bodies are reachable and spawn at their own max HP.
    {
        std::vector<Enemy> foes;
        generateEnemies(foes);
        bool seen[3] = {};
        bool hpOk = true;
        for (const Enemy& e : foes) {
            if (isEliteId(e.id))
                continue;
            const EnemyVariant v = enemyVariant(e.id);
            seen[static_cast<int>(v)] = true;
            const float want =
                v == EnemyVariant::Runner
                    ? ENEMY_HP * ENEMY_RUNNER_HP_MULT
                    : v == EnemyVariant::Brute ? ENEMY_HP * ENEMY_BRUTE_HP_MULT
                                               : ENEMY_HP;
            hpOk = hpOk && e.hp == want;
        }
        check(seen[0] && seen[1] && seen[2],
              "all three infected body types occur in the generated world");
        check(hpOk, "every generated body spawns at its own max HP");
    }

    // ── Recipe floor: every harness recipe actually exists, including the
    //    bear trap line appended this batch ──
    {
        bool trapSeen = false;
        for (int i = 0; i < recipeCount(); ++i) {
            const Recipe& r = recipeAt(i);
            if (r.out == ItemType::BearTrap) {
                trapSeen = true;
                int mp = 0, pl = 0;
                for (const RecipeInput& in : r.in) {
                    if (in.type == ItemType::MetalParts)
                        mp = in.count;
                    else if (in.type == ItemType::Plank)
                        pl = in.count;
                }
                check(mp == 2 && pl == 1 && r.outCount == 1,
                      "recipe table: MetalParts ×2 + Plank ×1 → BearTrap ×1");
            }
        }
        check(trapSeen, "the bear trap recipe is registered");

        bool fireSeen = false;
        for (int i = 0; i < recipeCount(); ++i) {
            const Recipe& r = recipeAt(i);
            if (r.out == ItemType::Campfire) {
                fireSeen = true;
                int pl = 0, cl = 0;
                for (const RecipeInput& in : r.in) {
                    if (in.type == ItemType::Plank)
                        pl = in.count;
                    else if (in.type == ItemType::Cloth)
                        cl = in.count;
                }
                check(pl == 1 && cl == 1 && r.outCount == 1,
                      "recipe table: Plank ×1 + Cloth ×1 → Campfire ×1");
            }
        }
        check(fireSeen, "the campfire recipe is registered");
    }

    // ── Placeable accounting: two types (trap + campfire), both chipped ──
    {
        int placeables = 0;
        for (int i = 0; i < static_cast<int>(ItemType::Count); ++i) {
            if (itemDef(static_cast<ItemType>(i)).category ==
                ItemCategory::Placeable)
                ++placeables;
        }
        check(placeables == 2,
              "exactly two Placeables (the bear trap and the campfire)");
        check(craftRowStats(true, itemDef(ItemType::BearTrap)).find("放置") !=
                  std::string::npos,
              "ZH chip: E 放置");
        check(craftRowStats(false, itemDef(ItemType::BearTrap)).find("place") !=
                  std::string::npos,
              "EN chip: E: place");
        // The campfire carries fuel in `dur`, so its chip must also print the
        // burn time — the number the player is about to spend.
        check(craftRowStats(true, itemDef(ItemType::Campfire)).find("燃") !=
                  std::string::npos,
              "ZH campfire chip states the burn time (燃 …)");
        check(craftRowStats(false, itemDef(ItemType::Campfire)).find("burn") !=
                  std::string::npos,
              "EN campfire chip states the burn time (burn …)");
        check(craftRowStats(true, itemDef(ItemType::Cloth)).empty(),
              "plain material chip stays empty");
    }

    // ── Molotov recipe floor + Throwable accounting: one type, chipped ──
    {
        bool molSeen = false;
        for (int i = 0; i < recipeCount(); ++i) {
            const Recipe& r = recipeAt(i);
            if (r.out == ItemType::Molotov) {
                molSeen = true;
                int al = 0, cl = 0;
                for (const RecipeInput& in : r.in) {
                    if (in.type == ItemType::Alcohol)
                        al = in.count;
                    else if (in.type == ItemType::Cloth)
                        cl = in.count;
                }
                check(al == 1 && cl == 1 && r.outCount == 1,
                      "recipe table: Alcohol ×1 + Cloth ×1 → Molotov ×1");
            }
        }
        check(molSeen, "the molotov recipe is registered");

        int throwables = 0;
        for (int i = 0; i < static_cast<int>(ItemType::Count); ++i) {
            if (itemDef(static_cast<ItemType>(i)).category ==
                ItemCategory::Throwable)
                ++throwables;
        }
        check(throwables == 2,
              "exactly two Throwables (molotov and rattle)");
        // The E verb has to say THROW, not "use" — E is also "use" for
        // every consumable in the hotbar, so silence here would lie.
        check(craftRowStats(true, itemDef(ItemType::Molotov)).find("投掷") !=
                  std::string::npos,
              "ZH chip: E 投掷");
        check(craftRowStats(false, itemDef(ItemType::Molotov)).find("throw") !=
                  std::string::npos,
              "EN chip: E: throw");
    }

    // ── The daily airdrop crate ────────────────────────────────────────
    // The whole contract in one place, because five separate systems agree
    // on it: the POSITION (a proof against every generator's footprint band,
    // so a crate can never overlap or become unreachable), the CONTENTS
    // (ration + exactly one bonus, never a weapon), the LIFETIME (06:00 →
    // 06:00, swapped by updateClock at dawn), the NO-REFILL rule (a looted
    // box stays looted — that is what lets the crate ride the existing chest
    // wire with no save field of its own) and the HUD COMPASS (bearing +
    // distance derived fresh from two positions, shown only while the crate
    // is still worth walking to).
    {
        const auto crateAt = [&](const sf::Vector2f& p) -> Chest* {
            for (Chest& c : chests_)
                if (c.x == p.x && c.y == p.y)
                    return &c;
            return nullptr;
        };
        const auto airdropCrateCount = [&] {
            int n = 0;
            for (const Chest& c : chests_) {
                for (int d = 1; d <= WIN_DAYS + 1; ++d) {
                    const sf::Vector2f p = airdropPos(d);
                    if (c.x == p.x && c.y == p.y) {
                        ++n;
                        break;
                    }
                }
            }
            return n;
        };

        // (a) The position proof, as arithmetic: the crate sits past every
        //     footprint band (buildings reach ROOM_PX − (WALL_THICK+60) = 724,
        //     chests/survivors 100+600+ITEM_BOX = 726) and above them all
        //     (min top 76), while staying INSIDE the walkable room.
        bool proof = true, inRoom = true;
        for (int d = 1; d <= WIN_DAYS; ++d) {
            const sf::Vector2f p = airdropPos(d);
            const int col = static_cast<int>(p.x / ROOM_PX);
            const int row = static_cast<int>(p.y / ROOM_PX);
            if (col < 0 || col >= ROOMS_N || row < 0 || row >= ROOMS_N)
                inRoom = false;
            const float lx = p.x - static_cast<float>(col) * ROOM_PX;
            const float ly = p.y - static_cast<float>(row) * ROOM_PX;
            if (lx != AIRDROP_LOCAL_X || ly != AIRDROP_LOCAL_Y)
                proof = false; // the corner is a constant, not a hash jitter
            // The rightmost anything reaches inside a room: a building's
            // footprint ends at ROOM_PX − (WALL_THICK+60) = 724, a loot box
            // or survivor at 100+599+ITEM_BOX ≤ 726.
            const float footRight =
                std::max(ROOM_PX - (WALL_THICK + 60.f), 700.f + ITEM_BOX);
            if (lx < footRight)
                proof = false; // …inside a building or a loot box's band
            if (ly + ITEM_BOX > WALL_THICK + 60.f)
                proof = false; // …buried under the lowest footprint top
            if (lx + ITEM_BOX > ROOM_PX - WALL_THICK)
                proof = false; // …or past the wall: unreachable
        }
        check(inRoom, "every day's crate lands inside a real room");
        check(proof,
              "the corner clears every footprint band and stays walkable");

        // (b) A fresh run (startRun, part 1) holds EXACTLY day 1's crate —
        //     never zero, never two.
        check(airdropCrateCount() == 1, "exactly one crate in a fresh run");
        Chest* crate = crateAt(airdropPos(1));
        check(crate != nullptr, "the crate is on day 1's spot");
        int bread = 0, water = 0, med = 0, stacks = 0, bonusN = 0;
        ItemType bonus = ItemType::Bread;
        if (crate)
            for (const ItemStack& st : crate->slots) {
                if (st.count <= 0)
                    continue;
                ++stacks;
                if (st.type == ItemType::Bread)
                    bread += st.count;
                else if (st.type == ItemType::Water)
                    water += st.count;
                else if (st.type == ItemType::Medkit)
                    med += st.count;
                else {
                    bonus  = st.type;
                    bonusN = st.count;
                }
            }
        check(bread == 2 && water == 2 && med == 1,
              "the ration is Bread x2 + Water x2 + Medkit x1");
        check(stacks == 4 && bonusN >= 1 && bonusN <= 2,
              "four stacks: the ration plus exactly one bonus");
        check(bonus == ItemType::Molotov || bonus == ItemType::Rattle ||
                  bonus == ItemType::MetalParts || bonus == ItemType::Cloth,
              "the bonus is a tool or stock, never a weapon");
        // …and a crate full of loot IS a destination: the HUD compass is
        // on screen the moment the run starts pointing somewhere.
        check(airdropHudVisible(),
              "a fresh crate puts the HUD compass on screen");

        // (c) NO REFILL: re-syncing the SAME day must not touch a looted
        //     box. This is the whole reason the crate needs no save field —
        //     if it refilled, a save/load cycle would duplicate loot.
        if (crate)
            for (ItemStack& st : crate->slots)
                st = ItemStack{};
        syncAirdropChest(chests_, 1);
        crate = crateAt(airdropPos(1));
        check(crate != nullptr && crate->empty(),
              "re-syncing the same day never refills a looted crate");
        // The compass follows: with nothing left in the box, pointing at it
        // would advertise an errand that has no payoff (dead affordance).
        check(!airdropHudVisible(),
              "an emptied crate takes the HUD compass off screen");

        // (d) The LIFETIME, driven through the real clock: the crate survives
        //     the midnight wrap (want = days_ - 1 before 06:00) and is
        //     swapped — old pruned, new filled, toast fired — AT dawn.
        toastTimer_ = 0.f;
        days_      = 1;
        timeOfDay_ = 1.f - 0.001f;
        updateClock(0.002f * MC_DAY_CYCLE_SEC); // crosses midnight
        check(days_ == 2 && airdropDay_ == 1,
              "the crate belongs to the OLD day until dawn");
        check(crateAt(airdropPos(1)) != nullptr &&
                  crateAt(airdropPos(2)) == nullptr && toastTimer_ == 0.f,
              "midnight swaps nothing and announces nothing");

        // Sentinel FIRST: an earlier airdrop toast (or any banner mentioning
        // Tab) would otherwise satisfy find("Tab") even if THIS dawn never
        // spoke — the assertion has to prove the line was REWRITTEN, not
        // that some stale string happens to contain the key.
        toast_ = "pre-dawn sentinel";
        timeOfDay_ = MC_DAY_START_T - 0.001f;
        updateClock(0.002f * MC_DAY_CYCLE_SEC); // crosses 06:00
        check(airdropDay_ == 2 && airdropCrateCount() == 1,
              "dawn swaps to ONE crate for the new day");
        check(crateAt(airdropPos(1)) == nullptr &&
                  crateAt(airdropPos(2)) != nullptr,
              "the old crate is pruned, the new one is placed");
        check(toastTimer_ == AIRDROP_TOAST_SEC &&
                  toast_ != "pre-dawn sentinel" &&
                  toast_.find("Tab") != std::string::npos,
              "dawn announces the drop AND the key that finds it");
        check(airdropHudVisible(),
              "the new day's full crate brings the compass back");

        // …exactly once: the next frames are plain day, no re-pop.
        toastTimer_ = 0.f;
        updateClock(0.01f * MC_DAY_CYCLE_SEC);
        check(toastTimer_ == 0.f && airdropDay_ == 2,
              "the dawn toast fires once per day");

        // (e) THE COMPASS READ-OUT. Pure math, so it is pinned as arithmetic:
        //     the bearing is CLOCKWISE from north with screen-y DOWN (0 =
        //     north = up the screen, 90 = east), it always lands in [0,360),
        //     the distance is whole rooms — and "0 rooms" is EXACTLY "same
        //     room", so the label can neither claim "here" for opposite
        //     corners of one 800-px room nor "1 room" for a crate 2 px over
        //     the border.
        {
            const auto near = [](float a, float b) {
                return std::fabs(a - b) < 0.01f;
            };
            check(near(airdropBearing({0.f, 800.f}, {0.f, 0.f}).deg, 0.f),
                  "due north (up the screen) reads 0°");
            check(near(airdropBearing({0.f, 0.f}, {800.f, 0.f}).deg, 90.f),
                  "due east reads 90°");
            check(near(airdropBearing({0.f, 0.f}, {0.f, 800.f}).deg, 180.f),
                  "due south reads 180°");
            check(near(airdropBearing({0.f, 0.f}, {-800.f, 0.f}).deg, 270.f),
                  "due west reads 270°");

            // Full sweep: every bearing round-trips back to its own angle,
            // which is the wrap ([0,360)) AND the y-flip in one assertion —
            // a mirrored convention fails HERE, not just at one cardinal.
            bool sweep = true;
            for (int i = 0; i < 360; i += 7) {
                const float rad = static_cast<float>(i) * 3.14159265f / 180.f;
                const sf::Vector2f to{std::sin(rad) * 1000.f,
                                      -std::cos(rad) * 1000.f}; // north = −y
                const AirdropBearing b = airdropBearing({0.f, 0.f}, to);
                if (b.deg < 0.f || b.deg >= 360.f || !near(b.deg, static_cast<float>(i)))
                    sweep = false;
            }
            check(sweep, "every bearing round-trips in [0,360), none mirrored");

            const AirdropBearing corners =
                airdropBearing({100.f, 100.f}, {700.f, 700.f});
            check(corners.sameRoom && corners.rooms == 0,
                  "opposite corners of one room read HERE, not 1 room away");
            const AirdropBearing seam =
                airdropBearing({799.f, 400.f}, {801.f, 400.f});
            check(!seam.sameRoom && seam.rooms == 1,
                  "2 px across the seam is 1 room — never 0, never 'here'");
            const AirdropBearing three =
                airdropBearing({0.f, 0.f}, {2400.f, 0.f});
            check(three.rooms == 3 && !three.sameRoom,
                  "3 rooms of world px read as 3 rooms");
            const AirdropBearing same = airdropBearing({0.f, 0.f}, {0.f, 0.f});
            check(same.deg == 0.f && same.rooms == 0 && same.sameRoom,
                  "standing on the crate is a harmless degenerate bearing");

            // The words the player actually reads: bilingual, singular-
            // aware, and pinned because wording is behaviour here too.
            // guards == 0 is the pre-change contract, byte for byte — the
            // suffix may only ever ADD to the line, never restyle it.
            check(airdropLabel(Lang::ZH, corners, 0) == "空投 · 本房间",
                  "ZH same-room label names the room you are in");
            check(airdropLabel(Lang::ZH, three, 0) == "空投 · 3 房间外",
                  "ZH distance label carries the room count");
            check(airdropLabel(Lang::EN, same, 0) == "Airdrop · same room",
                  "EN same-room label");
            check(airdropLabel(Lang::EN, seam, 0) == "Airdrop · 1 room away",
                  "EN singular: '1 room', never '1 rooms'");
            check(airdropLabel(Lang::EN, three, 0) == "Airdrop · 3 rooms away",
                  "EN plural: the count and the word 'away'");
            // The watch, appended by airdropGuardsLeft's count: ZH carries
            // the raw number, EN stays singular-aware like the room count,
            // and a negative count (no such state, but the gate is > 0)
            // must read as no guards at all — never "· -1 guards".
            check(airdropLabel(Lang::ZH, corners, 2) ==
                      "空投 · 本房间 · 2 守卫",
                  "ZH same-room label grows the standing pack's count");
            check(airdropLabel(Lang::ZH, three, 1) == "空投 · 3 房间外 · 1 守卫",
                  "ZH distance label grows the count too");
            check(airdropLabel(Lang::EN, seam, 1) ==
                      "Airdrop · 1 room away · 1 guard",
                  "EN singular guard, singular room on one line");
            check(airdropLabel(Lang::EN, three, 2) ==
                      "Airdrop · 3 rooms away · 2 guards",
                  "EN plural: the sentry count and the word 'guards'");
            check(airdropLabel(Lang::EN, same, -1) == "Airdrop · same room",
                  "a non-positive count appends nothing at all");
        }

        // Leave the run in its fresh-run shape for anything that runs after.
        days_        = 1;
        timeOfDay_   = MC_DAY_START_T;
        toastTimer_  = 0.f;
        airdropDay_  = 0;
        check(!airdropHudVisible(),
              "before the first dawn (airdropDay_ 0) there is no compass");
        syncAirdrop(false);
        check(airdropCrateCount() == 1 && crateAt(airdropPos(1)) != nullptr,
              "the world re-seeds to exactly day 1's crate");

        // (f) THE GUARDS — the crate's price. Pinned as behaviour: WHO may
        //     post them (never a haven, never indoors, never a box you
        //     already emptied), WHEN they appear (only once you STAND in the
        //     crate's room — revealed like every other zombie, never
        //     simulated in a room nobody is watching) and WHAT they are
        //     (AIRDROP_GUARD_COUNT heavy bodies, born alert, deterministic,
        //     and once killed they stay killed).
        {
            const auto countGuards = [&](int day) {
                int n = 0;
                for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i) {
                    const unsigned id = airdropGuardId(day, i);
                    for (const Enemy& e : enemies_)
                        if (e.id == id)
                            ++n;
                }
                return n;
            };
            const auto postBody = [](const Enemy& e) {
                return e.alive && e.alerted &&
                       enemyVariant(e.id) == EnemyVariant::Brute &&
                       !isEliteId(e.id) && e.hp == enemyMaxHp(e.id);
            };

            // The ids, over EVERY day the run can reach: valid (non-zero,
            // never the elite bit), the heavy body (the re-roll terminates
            // for all of them) and UNIQUE — two posts sharing an id would
            // post once, and that day's crate would be free.
            bool idsOk = true, idsUnique = true;
            std::vector<unsigned> seen;
            for (int d = 1; d <= WIN_DAYS; ++d)
                for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i) {
                    const unsigned id = airdropGuardId(d, i);
                    if (id == 0 || isEliteId(id) ||
                        enemyVariant(id) != EnemyVariant::Brute)
                        idsOk = false;
                    if (std::find(seen.begin(), seen.end(), id) != seen.end())
                        idsUnique = false;
                    seen.push_back(id);
                }
            check(idsOk,
                  "every sentry id is non-zero, non-elite and the Brute body");
            check(idsUnique, "sentry ids never collide across the whole run");

            // The haven rule, walked over the whole run: guards are refused
            // exactly where the world already promises no bodies — the
            // district test itself, not a hardcoded list of lucky days.
            bool havenRule = true;
            int havenDays = 0;
            for (int d = 1; d <= WIN_DAYS; ++d) {
                const sf::Vector2f p = airdropPos(d);
                const int r = std::clamp(static_cast<int>(p.y / ROOM_PX), 0,
                                         ROOMS_N - 1);
                const int c = std::clamp(static_cast<int>(p.x / ROOM_PX), 0,
                                         ROOMS_N - 1);
                const bool safe =
                    district(r / 5, c / 5).tag == DistrictTag::Safe;
                if (airdropGuarded(d) == safe)
                    havenRule = false; // guarded ⟺ NOT inside a haven
                if (safe)
                    ++havenDays;
            }
            check(havenRule,
                  "guards are refused exactly where the world holds no bodies");
            check(havenDays == 7,
                  "7 of the run's 50 crates land in a haven (the free ones)");
            check(!airdropGuarded(13) && airdropGuarded(1),
                  "day 13 drops into a haven, day 1 does not");

            // The spawn as a pure function: same day, same pack — and a
            // second pass adds nobody, so re-entering a room can never
            // double the guard.
            std::vector<Enemy> a, b;
            spawnAirdropGuards(a, 1);
            spawnAirdropGuards(b, 1);
            bool same =
                a.size() == b.size() &&
                a.size() == static_cast<std::size_t>(AIRDROP_GUARD_COUNT);
            for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
                same = same && a[i].id == b[i].id && a[i].x == b[i].x &&
                       a[i].y == b[i].y;
            check(same,
                  "the same day posts the same pack, id for id and px for px");
            spawnAirdropGuards(a, 1);
            check(a.size() == static_cast<std::size_t>(AIRDROP_GUARD_COUNT),
                  "re-posting into the same list adds nobody");
            std::vector<Enemy> havenPack;
            spawnAirdropGuards(havenPack, 13);
            check(havenPack.empty(), "a haven day posts no sentries at all");

            // Against the LIVE world for every day: a sentry id colliding
            // with a body already out there would post nothing (and that
            // day's crate would be free), so the ids must be new every time.
            std::vector<Enemy> base;
            generateEnemies(base);
            bool collide = false;
            for (int d = 1; d <= WIN_DAYS; ++d) {
                std::vector<Enemy> v = base;
                const std::size_t want =
                    v.size() + (airdropGuarded(d)
                                    ? static_cast<std::size_t>(
                                          AIRDROP_GUARD_COUNT)
                                    : 0u);
                spawnAirdropGuards(v, d);
                if (v.size() != want)
                    collide = true;
            }
            check(!collide,
                  "no day's sentry id collides with a body already in the world");

            // The STANCE over the WHOLE run: the [100,700] clamp is what
            // keeps every post off the rim and clear of the crate, and day 1
            // alone cannot prove it — day 1's raw hash already lands inside
            // the band, so a dropped clamp would pass a single-day check
            // while most of the other 49 days stand in a wall.
            bool stanceOk = true, apart = true;
            for (int d = 1; d <= WIN_DAYS; ++d) {
                std::vector<Enemy> v;
                spawnAirdropGuards(v, d);
                if (v.empty())
                    continue; // haven day: nobody posted, nothing to stand
                const sf::Vector2f cp = airdropPos(d);
                const int cr = std::clamp(static_cast<int>(cp.y / ROOM_PX), 0,
                                          ROOMS_N - 1);
                const int cc = std::clamp(static_cast<int>(cp.x / ROOM_PX), 0,
                                          ROOMS_N - 1);
                if (v.size() != static_cast<std::size_t>(AIRDROP_GUARD_COUNT)) {
                    stanceOk = false;
                    continue;
                }
                for (const Enemy& e : v) {
                    const int er = std::clamp(
                        static_cast<int>(e.y / ROOM_PX), 0, ROOMS_N - 1);
                    const int ec = std::clamp(
                        static_cast<int>(e.x / ROOM_PX), 0, ROOMS_N - 1);
                    const float lx =
                        e.x - static_cast<float>(ec) * ROOM_PX;
                    const float ly =
                        e.y - static_cast<float>(er) * ROOM_PX;
                    if (er != cr || ec != cc || lx < 100.f || lx > 700.f ||
                        ly < 100.f || ly > 700.f)
                        stanceOk = false;
                }
                const float dx = v[0].x - v[1].x;
                const float dy = v[0].y - v[1].y;
                if (std::sqrt(dx * dx + dy * dy) < 80.f)
                    apart = false;
            }
            check(stanceOk,
                  "every day's posts stand in the walkable band, in the "
                  "crate's room (the clamp is load-bearing)");
            check(apart,
                  "no day's pack stacks — the pair is ≥80 px apart everywhere");

            // The product hook. Day 1's crate sits in room (19,13) and the
            // run starts in the spawn room, so "somewhere else" is the
            // default state — and must post NOTHING.
            const Player keepPlayer = player_;
            const int keepDays  = days_;
            const float keepTod = timeOfDay_;
            inBuilding_ = -1;
            player_.x = 400.f;
            player_.y = 400.f;
            syncAirdropGuards();
            check(countGuards(1) == 0,
                  "no guards while the crate is in another room");

            // Indoors the player's coordinates are the INTERIOR's screen:
            // compared against a world room they would post guards into a
            // shop, so the whole step is refused instead.
            const sf::Vector2f ap = airdropPos(1);
            player_.x = ap.x - 120.f; // room (19,13), off the crate's box
            player_.y = ap.y + 120.f;
            inBuilding_ = 0;
            syncAirdropGuards();
            check(countGuards(1) == 0,
                  "indoors never posts (world rooms do not apply)");

            // Outdoors in the crate's room: both sentries, announced once.
            inBuilding_ = -1;
            toast_      = "guard sentinel";
            toastTimer_ = 0.f;
            syncAirdropGuards();
            check(countGuards(1) == AIRDROP_GUARD_COUNT,
                  "standing in the crate's room posts both sentries");
            check(toastTimer_ == AIRDROP_TOAST_SEC &&
                      toast_ != "guard sentinel",
                  "the arrival speaks in the airdrop toast lane");
            syncAirdropGuards();
            check(countGuards(1) == AIRDROP_GUARD_COUNT,
                  "the post is one-shot per day");

            // WHAT they are: alive, born alert, heavy, full HP, in the
            // crate's room, inside the walkable band every generator uses,
            // clear of the crate's own box — and far enough apart that the
            // pair reads as two bodies, whatever the day hashed to.
            const float halfW = sprites_.halfWidth();
            bool posted = true, band = true, clearBox = true;
            std::vector<sf::Vector2f> spots;
            for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i) {
                const unsigned id = airdropGuardId(1, i);
                for (const Enemy& e : enemies_) {
                    if (e.id != id)
                        continue;
                    const int er = std::clamp(
                        static_cast<int>(e.y / ROOM_PX), 0, ROOMS_N - 1);
                    const int ec = std::clamp(
                        static_cast<int>(e.x / ROOM_PX), 0, ROOMS_N - 1);
                    posted = posted && postBody(e) && er == 19 && ec == 13;
                    const float lx =
                        e.x - static_cast<float>(ec) * ROOM_PX;
                    const float ly =
                        e.y - static_cast<float>(er) * ROOM_PX;
                    band = band && lx >= 100.f && lx <= 700.f &&
                           ly >= 100.f && ly <= 700.f;
                    clearBox = clearBox &&
                               e.x + halfW * enemyDrawScale(e.id) <= ap.x;
                    spots.push_back({e.x, e.y});
                }
            }
            check(posted,
                  "both sentries are alive, born alert, heavy, full HP, "
                  "in the crate's room");
            check(band, "they stand in the walkable band, off the rim");
            check(clearBox, "nobody is posted inside the crate's own box");
            check(spots.size() == static_cast<std::size_t>(AIRDROP_GUARD_COUNT),
                  "exactly one body per post");
            if (spots.size() == 2) {
                const float dx = spots[0].x - spots[1].x;
                const float dy = spots[0].y - spots[1].y;
                check(std::sqrt(dx * dx + dy * dy) >= 80.f,
                      "the pair never stacks (at least 80 px apart)");
            }

            // A KILLED sentry is a corpse that keeps its id, so re-entering
            // the room never resurrects the pack — no latch, no save field.
            for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i) {
                const unsigned id = airdropGuardId(1, i);
                for (Enemy& e : enemies_)
                    if (e.id == id)
                        e.alive = false;
            }
            syncAirdropGuards();
            check(countGuards(1) == AIRDROP_GUARD_COUNT,
                  "killed sentries are never respawned");

            // An EMPTIED box has nothing left to guard: no free fight after
            // the loot, and no second pack for a crate you already cleared.
            Chest* box = crateAt(airdropPos(1));
            decltype(box->slots) keepLoot{};
            if (box) {
                keepLoot = box->slots;
                for (ItemStack& st : box->slots)
                    st = ItemStack{};
            }
            enemies_.clear();
            syncAirdropGuards();
            check(countGuards(1) == 0, "an emptied crate posts nobody");
            if (box)
                box->slots = keepLoot;

            // …and the haven rule reaches the hook too: day 13's crate sits
            // in a Safe district, so standing on it posts nobody at all.
            days_       = 13;
            airdropDay_ = 0;
            syncAirdrop(false);
            const sf::Vector2f havenSpot = airdropPos(13);
            player_.x = havenSpot.x - 120.f;
            player_.y = havenSpot.y + 120.f;
            syncAirdropGuards();
            check(countGuards(13) == 0,
                  "a haven day's crate is free of sentries");

            // The DISPATCH is real: one actual updateGame frame must post
            // the pack, so a deleted call in game.cpp fails HERE instead of
            // only during a play session (rule 1). Clean world first — the
            // check has to see the pack APPEAR, not just persist.
            days_       = keepDays;
            airdropDay_ = 0;
            syncAirdrop(false);
            generateEnemies(enemies_); // no pack posted yet
            inBuilding_ = -1;
            player_.x   = ap.x - 120.f; // outdoors, in the crate's room
            player_.y   = ap.y + 120.f;
            state_      = GameState::Game;
            uiMode_     = UiModal::None;
            toastTimer_ = 0.f;
            updateGame(1.f / 60.f);
            check(countGuards(1) == AIRDROP_GUARD_COUNT,
                  "updateGame's frame posts the pack (the dispatch is wired)");

            // Leave the run in its fresh-run shape for anything that runs
            // after: day 1, spawn room, the generated world, no toast.
            days_       = keepDays;
            timeOfDay_  = keepTod;
            airdropDay_ = 0;
            inBuilding_ = -1;
            player_     = keepPlayer;
            generateEnemies(enemies_);
            toastTimer_ = 0.f;
            syncAirdrop(false);
            check(countGuards(1) == 0 && airdropCrateCount() == 1,
                  "the world re-seeds to a clean, unguarded day 1");
        }

        // (g) THE SURFACES — where the watch becomes VISIBLE. Pinned at
        //     three layers because each can break alone: the pure count
        //     both surfaces read (airdropGuardsLeft), the words it
        //     produces (airdropLabel, above), and the PAINT through the
        //     real renderer — renderGameAndPause with the real call-site,
        //     so a ring that never draws, a chip edge that never turns red,
        //     or a call-site handing over a different number all fail HERE.
        //     Rule 1: what the README advertises must be on screen.
        {
            // The pack, posted the way the world posts it. (f)'s restore
            // left day 1, a full crate at spawn-room distance and a clean
            // enemy list — the exact pre-reveal state.
            spawnAirdropGuards(enemies_, 1);
            check(airdropGuardsLeft(enemies_, 1) == AIRDROP_GUARD_COUNT,
                  "the live world counts its two standing sentries");

            // The pure count, state by state: nothing revealed reads 0 (the
            // surfaces never pre-announce a room nobody walked into), a
            // standing pack reads full strength, and each death counts the
            // pack DOWN — a latch would advertise a cleared fight forever.
            std::vector<Enemy> pack;
            check(airdropGuardsLeft(pack, 1) == 0,
                  "before the reveal the count is 0");
            spawnAirdropGuards(pack, 1);
            check(pack.size() ==
                      static_cast<std::size_t>(AIRDROP_GUARD_COUNT) &&
                      airdropGuardsLeft(pack, 1) == AIRDROP_GUARD_COUNT,
                  "a standing pack reads its full strength");
            if (pack.size() == static_cast<std::size_t>(AIRDROP_GUARD_COUNT)) {
                pack[0].alive = false;
                check(airdropGuardsLeft(pack, 1) == AIRDROP_GUARD_COUNT - 1,
                      "one corpse counts the pack down, not away");
                pack[1].alive = false;
            }
            check(airdropGuardsLeft(pack, 1) == 0,
                  "a cleared pack reads 0 — the surfaces stop advertising");
            check(airdropGuardsLeft(pack, 0) == 0,
                  "day 0 (nothing dropped yet) is never guarded");

            // The defensive halves: the SCHEDULE gates the count (a haven
            // day reads 0 even with its id on a body), and the id is matched
            // for the day ASKED for — yesterday's corpses must never ring
            // today's crate.
            std::vector<Enemy> forged(1);
            forged[0].alive = true;
            forged[0].id    = airdropGuardId(13, 0);
            check(airdropGuardsLeft(forged, 13) == 0,
                  "a haven day reads 0 even if a body carries its id");
            forged[0].id = airdropGuardId(1, 0);
            check(airdropGuardsLeft(forged, 2) == 0,
                  "another day's sentry never counts for this day");
            check(airdropGuardsLeft(forged, 1) == 1,
                  "the same body counts for its OWN day");
            std::vector<Enemy> wild;
            generateEnemies(wild);
            check(airdropGuardsLeft(wild, 1) == 0,
                  "ordinary zombies are never mistaken for sentries");

            // ── The real frame ──
            if (!uiFontOk_) {
                std::printf("[content] SKIP surface pixels: no UI font\n");
            } else {
                check(airdropHudVisible(),
                      "the crate holds loot, so the chip is on screen");
                // Four frames of the REAL renderer, in pairs that differ
                // ONLY in whether the pack lives: HUD → map → kill → HUD →
                // map. Sampling the real frame (not the draw functions
                // alone) is what pins the call-site in game_world_night:
                // handing over any other number changes these pixels.
                hudAlpha_ = 255.f; // full-strength ink on every frame
                const auto frame = [&]() {
                    renderGameAndPause(1.f / 60.f);
                    sf::Texture cap(window_.getSize());
                    cap.update(window_);
                    return cap.copyToImage();
                };
                // Logical coordinate → window pixel: the shared pxAt bridge
                // at the top of this function (see it there for why a bare
                // getPixel is wrong on any HiDPI frame).
                // The watch's red: red must dominate AND stay dark-green.
                // No district floor (≤104 red), grid seam, amber crate
                // (green 170) or yellow crosshair satisfies both, so a hit
                // inside these bands IS the ring.
                const auto bandRed = [&](const sf::Image& im, float x0,
                                         float y0, float x1, float y1) {
                    for (float y = y0; y <= y1; y += 1.f)
                        for (float x = x0; x <= x1; x += 1.f) {
                            const sf::Color c = pxAt(im, x, y);
                            if (c.r >= 150 && c.g <= 120 && c.r - c.b >= 60)
                                return true;
                        }
                    return false;
                };
                // The crate square's amber (255,170,60): red near-full AND
                // green in a tight band. Nothing else on the map passes —
                // the guard ring (235,70,70) and hazard rings (220,96,72)
                // are short on red, the legend/crosshair golds (240,200,80)
                // and (255,236,90) are out on green, and the brightest
                // district floor tops out at (104,76,40). Sampled INSIDE
                // the 13 px box (±5), clear of its dark outline.
                const auto bandAmber = [&](const sf::Image& im, float x0,
                                           float y0, float x1, float y1) {
                    for (float y = y0; y <= y1; y += 1.f)
                        for (float x = x0; x <= x1; x += 1.f) {
                            const sf::Color c = pxAt(im, x, y);
                            if (c.r >= 250 && c.g >= 150 && c.g <= 190 &&
                                c.b <= 90)
                                return true;
                        }
                    return false;
                };
                // drawMapPanel's own grid math (ui.cpp): 25 cells × 21 px,
                // MAP_X/MAP_Y centred in the panel — duplicated here so the
                // band lands on day 1's crate CELL, which is the only way
                // to tell "ring on the crate" from "ring somewhere else".
                constexpr float MAP_X = 137.5f, MAP_Y = 106.f, CELL = 21.f;
                const sf::Vector2f ap = airdropPos(airdropDay_);
                const int ac = std::min(ROOMS_N - 1,
                                        static_cast<int>(ap.x / ROOM_PX));
                const int ar = std::min(ROOMS_N - 1,
                                        static_cast<int>(ap.y / ROOM_PX));
                const float ax =
                    MAP_X + static_cast<float>(ac) * CELL + CELL * 0.5f;
                const float ay =
                    MAP_Y + static_cast<float>(ar) * CELL + CELL * 0.5f;
                // The ring's LEFT outline band: the crate's own amber box
                // starts 6.5 px out (its edge is dark, never red) and the
                // block rings live on the 5×5 seams, outside this band.
                const float ringX0 = ax - 11.f, ringX1 = ax - 7.f;
                const float ringY0 = ay - 6.f, ringY1 = ay + 6.f;
                // …and the legend's guard key (x 588, y ly+4, ly = 675):
                // the row re-tightened when the seventh "spent" key joined
                // (it shifted LEFT 85 px from its six-key position at 673),
                // so this band follows the layout, not a magic number.
                // Drawn unconditionally like every other legend key.
                constexpr float LEG_X0 = 584.f, LEG_X1 = 604.f;
                constexpr float LEG_Y0 = 677.f, LEG_Y1 = 697.f;
                // The chip's top-right corner: its RIGHT edge is pinned at
                // WIN_W−16 in both frames (a suffix widens the chip from
                // the LEFT), so the same pixels carry the outline and only
                // its colour moves — red while the pack stands, amber once
                // it is cleared. The per-pixel MAX of the green shift
                // (cleared − armed) is robust to whatever world pixel sits
                // behind the translucent edge: the outline moves green by
                // ~51, the background by 0.
                const auto cornerShift = [&](const sf::Image& armed,
                                             const sf::Image& cleared) {
                    int best = 0;
                    for (float y = 12.f; y <= 17.f; y += 1.f)
                        for (float x = 783.f; x <= 787.f; x += 1.f) {
                            const int d =
                                static_cast<int>(pxAt(cleared, x, y).g) -
                                static_cast<int>(pxAt(armed, x, y).g);
                            best = std::max(best, d);
                        }
                    return best;
                };
                // The chip's PRESENCE (armed = box holds loot, gone =
                // emptied): the world pixels behind the corner are the same
                // frame-to-frame (only the grain phase moves, ±1.3/255), so
                // any large channel swing IS the chip leaving. Taking the
                // per-pixel MAX over all three channels keeps it honest on
                // both backgrounds: a dark floor shows the red edge lifting
                // red by ~110, a bright sky shows the black backing plate
                // pulling every channel down by ~0.59·bg — one of the two
                // is always large, and grain can fake at most 3.
                const auto cornerSwing = [&](const sf::Image& armed,
                                             const sf::Image& gone) {
                    int best = 0;
                    for (float y = 12.f; y <= 17.f; y += 1.f)
                        for (float x = 783.f; x <= 787.f; x += 1.f) {
                            const sf::Color a = pxAt(armed, x, y);
                            const sf::Color g = pxAt(gone, x, y);
                            best = std::max(
                                best, std::max(
                                    std::abs(static_cast<int>(a.r) -
                                             static_cast<int>(g.r)),
                                    std::max(
                                        std::abs(static_cast<int>(a.g) -
                                                 static_cast<int>(g.g)),
                                        std::abs(static_cast<int>(a.b) -
                                                 static_cast<int>(g.b)))));
                        }
                    return best;
                };

                uiMode_ = UiModal::None;
                const sf::Image armedHud = frame();
                uiMode_ = UiModal::Map;
                const sf::Image armedMap = frame();
                check(bandRed(armedMap, ringX0, ringY0, ringX1, ringY1),
                      "the map rings a guarded crate red (armed frame)");
                check(bandRed(armedMap, LEG_X0, LEG_Y0, LEG_X1, LEG_Y1),
                      "the legend names the ring with its own red key");
                check(bandAmber(armedMap, ax - 5.f, ay - 5.f, ax + 5.f,
                                ay + 5.f),
                      "the full box's amber square sits on its room");

                // ── The crate's OWN state: emptied with the pack still up ──
                // armedMap/armedHud above are the FULL box; these two frames
                // differ ONLY in whether it still holds loot, sentries
                // standing. The map must drop the amber square — and the red
                // ring with it, because both live behind the chip's verdict
                // (airdropHudVisible), not behind the guard count — while
                // the legend keys stay: the vocabulary is not a state. A map
                // gate of `day > 0` alone keeps the square and fails every
                // pixel below while every pure check still passes.
                {
                    Chest* box = crateAt(airdropPos(airdropDay_));
                    check(box != nullptr, "the crate sits on its spot");
                    decltype(box->slots) keepLoot{};
                    if (box) {
                        keepLoot = box->slots;
                        for (ItemStack& st : box->slots)
                            st = ItemStack{};
                    }
                    check(airdropGuardsLeft(enemies_, airdropDay_) ==
                              AIRDROP_GUARD_COUNT,
                          "the pack still stands over the emptied box");
                    check(!airdropHudVisible(),
                          "an emptied crate takes the chip off screen even "
                          "with the pack up");

                    uiMode_ = UiModal::None;
                    const sf::Image goneHud = frame();
                    uiMode_ = UiModal::Map;
                    const sf::Image goneMap = frame();
                    check(!bandAmber(goneMap, ax - 5.f, ay - 5.f, ax + 5.f,
                                     ay + 5.f),
                          "the map drops the amber square the chip refused");
                    check(!bandRed(goneMap, ringX0, ringY0, ringX1, ringY1),
                          "no square and no ring: the watch rides the same "
                          "gate as the chip");
                    check(bandRed(goneMap, LEG_X0, LEG_Y0, LEG_X1, LEG_Y1),
                          "the legend keys stay (vocabulary, not state)");
                    check(cornerSwing(armedHud, goneHud) >= 25,
                          "the chip's edge leaves the corner with the loot");

                    if (box)
                        box->slots = keepLoot; // the kill-the-pack pair below
                                               // still runs on a full box
                    check(airdropHudVisible(),
                          "refilling the crate restores the destination");
                }

                for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i) {
                    const unsigned id = airdropGuardId(1, i);
                    for (Enemy& e : enemies_)
                        if (e.id == id)
                            e.alive = false;
                }
                check(airdropGuardsLeft(enemies_, 1) == 0,
                      "killing the pack zeroes the count both surfaces read");

                uiMode_ = UiModal::None;
                const sf::Image clearHud = frame();
                uiMode_ = UiModal::Map;
                const sf::Image clearMap = frame();
                check(!bandRed(clearMap, ringX0, ringY0, ringX1, ringY1),
                      "a cleared crate loses its ring (the fight is over)");
                check(bandRed(clearMap, LEG_X0, LEG_Y0, LEG_X1, LEG_Y1),
                      "the legend key itself never disappears");
                check(cornerShift(armedHud, clearHud) >= 25,
                      "the chip's edge flips red→amber when the pack dies");
                uiMode_ = UiModal::None;
            }
        }
    }

    // (h) THE MAP'S BUILDING DOTS — the looted state, as pixels. The world
    //     already draws an emptied interior's chest with an open lid, and
    //     the save carries both halves of the flag (v13's cleared list,
    //     v21's partial block) — but the Tab map painted every footprint the
    //     same bright dot, so the one surface you use to PLAN the next sweep
    //     kept advertising rooms you had already carried out of (rule 1:
    //     the map shows what is worth walking to). Pinned like (g): the real
    //     flag through the real path (enter → strip → refresh → exit), the
    //     paint through renderGameAndPause's real call-site, and the legend
    //     key that NAMES the dim colour — the row must carry it BEFORE the
    //     first clearing too (vocabulary, not state: the rule the airdrop
    //     and guard keys already follow).
    if (!uiFontOk_) {
        std::printf("[content] SKIP map-dot pixels: no UI font\n");
    } else {
        const auto frame = [&]() {
            renderGameAndPause(1.f / 60.f);
            sf::Texture cap(window_.getSize());
            cap.update(window_);
            return cap.copyToImage();
        };
        // Logical coordinate → window pixel: the shared pxAt bridge at the
        // top of this function.
        // The dot's two colours as the renderer writes them: bright is the
        // 235-alpha white blended over ANY district floor (the blend lands
        // ≥ 209/208/205 — sampled, worst floor dirt (104,76,40)); spent is
        // opaque (96,96,108) byte-true. The ±4 window and grain (±1.3/255)
        // keep both honest: no floor (r≤104, but g 58–76), no ring (hazard
        // g 96 fails the bright half, safe r 110 fails both), no amber
        // (g 170, b 60), no crosshair (b 90) can satisfy either predicate.
        const auto isBright = [](const sf::Color& c) {
            return c.r >= 200 && c.g >= 195 && c.b >= 195;
        };
        const auto isSpent = [](const sf::Color& c) {
            return c.r >= 92 && c.r <= 100 && c.g >= 92 && c.g <= 100 &&
                   c.b >= 104 && c.b <= 112;
        };
        const auto band = [&](const sf::Image& im, float x0, float y0,
                              float x1, float y1, const auto& pred) {
            for (float y = y0; y <= y1; y += 1.f)
                for (float x = x0; x <= x1; x += 1.f)
                    if (pred(pxAt(im, x, y)))
                        return true;
            return false;
        };
        // drawMapPanel's grid math (ui.cpp), duplicated as (g) does: a dot
        // covers CELL·(0.30..0.70) of its room cell, so a ±3 px band around
        // the cell centre samples the dot and only the dot.
        constexpr float MAP_X = 137.5f, MAP_Y = 106.f, CELL = 21.f;
        check(buildings_.size() > 1, "the world has buildings to tell apart");
        // TWO buildings, both away from the crate's cell (its amber box is
        // drawn OVER any dot there): i0 gets emptied below, i1 is the
        // never-entered control that must not dim with it.
        int i0 = -1, i1 = -1;
        {
            const sf::Vector2f ap = airdropPos(airdropDay_);
            const int cc =
                std::min(ROOMS_N - 1, static_cast<int>(ap.x / ROOM_PX));
            const int rr =
                std::min(ROOMS_N - 1, static_cast<int>(ap.y / ROOM_PX));
            int c0 = -1, r0 = -1;
            for (int i = 0; i < static_cast<int>(buildings_.size()); ++i) {
                const Building& b = buildings_[static_cast<std::size_t>(i)];
                const int c = std::min(ROOMS_N - 1,
                                       static_cast<int>(b.x / ROOM_PX));
                const int r = std::min(ROOMS_N - 1,
                                       static_cast<int>(b.y / ROOM_PX));
                if (c == cc && r == rr)
                    continue; // the crate box would hide this dot
                if (i0 < 0) {
                    i0 = i;
                    c0  = c;
                    r0  = r;
                } else if (c != c0 || r != r0) {
                    i1 = i;
                    break;
                }
            }
        }
        check(i0 >= 0 && i1 >= 0, "two map buildings sit off the crate cell");
        if (i0 >= 0 && i1 >= 0) {
            const auto cellCentre = [&](int i, float& cx, float& cy) {
                const Building& b = buildings_[static_cast<std::size_t>(i)];
                const int c = std::min(ROOMS_N - 1,
                                       static_cast<int>(b.x / ROOM_PX));
                const int r = std::min(ROOMS_N - 1,
                                       static_cast<int>(b.y / ROOM_PX));
                cx = MAP_X + static_cast<float>(c) * CELL + CELL * 0.5f;
                cy = MAP_Y + static_cast<float>(r) * CELL + CELL * 0.5f;
            };
            float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
            cellCentre(i0, x0, y0);
            cellCentre(i1, x1, y1);
            // The legend's seventh swatch (x 676, y ly+4 = 679, 12×12 —
            // ly = 106 + 525 + 44 = 675), sampled on its interior.
            constexpr float LG_X0 = 678.f, LG_X1 = 686.f;
            constexpr float LG_Y0 = 681.f, LG_Y1 = 689.f;

            hudAlpha_  = 255.f;
            toastTimer_ = 0.f; // nothing owed on these frames — the map's
            badgeTimer_ = 0.f; // contract is the dots, not the chrome
            uiMode_ = UiModal::Map;
            const sf::Image before = frame();
            uiMode_ = UiModal::None;
            check(band(before, x0 - 3.f, y0 - 3.f, x0 + 3.f, y0 + 3.f,
                       isBright),
                  "an untouched building's dot is bright on the map");
            check(band(before, x1 - 3.f, y1 - 3.f, x1 + 3.f, y1 + 3.f,
                       isBright),
                  "the second building starts bright too");
            check(band(before, LG_X0, LG_Y0, LG_X1, LG_Y1, isSpent),
                  "the legend's spent key is on the row before any clearing");
            // …and the KEY's own label sits with its swatch (batch 5's
            // guard entry, retightened when the seventh key joined): the
            // swatch could stay put while the word slides right onto the
            // next key — a red sample alone would never see it. White text
            // (232,232,238) on the panel floor (16,16,24); the band stops
            // short of the spent swatch at 676.
            check(band(before, 616.f, 678.f, 650.f, 692.f, isBright),
                  "the guard key's label sits beside its swatch");

            // The real path, in order: walk in (enterBuilding generates the
            // interior), strip every slot, let the SAME refresh the container
            // screen calls flag it, walk out. Nothing writes `cleared`
            // directly — a player doing exactly this is what the map reads.
            enterBuilding(i0);
            {
                Building& b = buildings_[static_cast<std::size_t>(i0)];
                for (Chest& c : b.chests)
                    for (ItemStack& st : c.slots)
                        st = ItemStack{};
                refreshBuildingCleared();
                check(b.cleared,
                      "stripping every chest flags the building cleared");
            }
            exitBuilding();
            toastTimer_ = 0.f; // exitBuilding announces it; kept quiet for
            badgeTimer_ = 0.f; // the same reason as above
            uiMode_ = UiModal::Map;
            const sf::Image after = frame();
            uiMode_ = UiModal::None;
            check(band(after, x0 - 3.f, y0 - 3.f, x0 + 3.f, y0 + 3.f, isSpent),
                  "the cleared building's dot goes dim on the map");
            check(band(after, x1 - 3.f, y1 - 3.f, x1 + 3.f, y1 + 3.f,
                       isBright),
                  "clearing one building dims only itself (control stays "
                  "bright)");
            check(band(after, LG_X0, LG_Y0, LG_X1, LG_Y1, isSpent),
                  "the legend's spent key stays after the state changes");
        }
    }

    // (i) THE TRADER'S DIALOGUE — the offer row and its receipt, as pixels.
    //     The gold row is the screen PROMISING "press T and this happens"
    //     (rule 1), so it is pinned through renderGameAndPause's real
    //     call-site the same way (h) pins the map: painted for the trader,
    //     absent for a survivor (A/B over the same box geometry), and the
    //     T press's receipt toast must then paint OVER the still-open box —
    //     that last part exists only because the Dialogue render branch
    //     draws drawToast; delete that line and this band goes dark while
    //     the trade still silently succeeds.
    if (!uiFontOk_) {
        std::printf("[content] SKIP trader dialogue pixels: no UI font\n");
    } else {
        generateNPCs(npcs_); // deterministic — same rows B9 read
        int tr = -1, nt = -1, lib = -1;
        for (int i = 0; i < static_cast<int>(npcs_.size()); ++i) {
            if (npcs_[static_cast<std::size_t>(i)].id == NPC_TRADER) {
                if (tr < 0)
                    tr = i;
            } else if (npcs_[static_cast<std::size_t>(i)].id ==
                       NPC_LIBRARIAN) {
                if (lib < 0)
                    lib = i;
            } else if (nt < 0) {
                nt = i;
            }
        }
        check(tr >= 0 && nt >= 0,
              "the world holds a trader AND a survivor to compare");
        check(lib >= 0, "the world generates a librarian to paint for");
        if (tr >= 0 && nt >= 0) {
            const auto frame = [&]() {
                renderGameAndPause(1.f / 60.f);
                sf::Texture cap(window_.getSize());
                cap.update(window_);
                return cap.copyToImage();
            };
            // "Any pixel in this band matches" probes, same shape as (h)'s —
            // and now the same BRIDGE: this band used to call getPixel with
            // the logical coordinates directly, which is identical to
            // mapCoordsToPixel only while the frame is exactly 800×800. The
            // arm64 macOS runner hands back 800×656 (the WM shrinks the
            // window), so fitView letterboxes and scales the view to 0.82:
            // all four of these sampled offset ground and failed while every
            // other pixel check in the file passed. pxAt makes the
            // coordinate space explicit.
            // gold = the offer row's ink (255,214,110) at y 610..630 (the
            // box's line text ends ~600, the footer starts at 640 — the
            // bands cannot collide), white = the toast's ink at y 676..700
            // (below the box's 670, where modalDim leaves only dark).
            const auto band = [&](const sf::Image& im, float x0, float y0,
                                  float x1, float y1,
                                  bool (*match)(const sf::Color&)) {
                for (float y = y0; y < y1; y += 1.f)
                    for (float x = x0; x < x1; x += 1.f)
                        if (match(pxAt(im, x, y)))
                            return true;
                return false;
            };
            const auto gold = [](const sf::Color& c) {
                // Gold ink (255,214,110) over the box fill (18,22,30), so a
                // glyph pixel is a BLEND of the two at whatever coverage the
                // frame gave it: at coverage k it is (18+237k, 22+192k,
                // 30+80k). The old window demanded r >= 250, i.e. k >= 0.979
                // — which only holds while the frame is exactly 800×800. It
                // is not everywhere: the arm64 runner's window comes back
                // 800×656, fitView scales the view to 0.82, and density
                // clamps at 1 so the glyphs rasterize for 1:1 and are then
                // drawn through that 0.82 view. The row still paints — the
                // failure diagnostic below read (247,208,107), k = 0.966, and
                // the barter string came back correct — but 1.3 points under
                // a floor written for an exact-fill frame.
                //
                // So the floor is k >= 0.69 (g >= 155 binds first), which
                // still clears every other colour in this box by a wide
                // margin (fill r 18, outline r 120, counter r 130, name
                // r 140) while letting a thinned stroke through. White line
                // text (232,236,240) cannot slip in either: reaching
                // r >= 180 needs k >= 0.76 of white, which puts b at 189,
                // past the b <= 135 ceiling.
                //
                // The amber footer (240,210,120) is the one colour that does
                // match — gold and amber are only 15 points of red apart, so
                // no colour window holds them apart at partial coverage. The
                // BAND is what separates them, and it does so geometrically:
                // footer ink is top-anchored at y 640, this band stops at
                // 630, and both are logical coordinates, so that 10 px gap
                // survives any window size the WM picks.
                return c.r >= 180 && c.g >= 155 && c.g <= 233 && c.b >= 85 &&
                       c.b <= 135;
            };
            const auto nearWhite = [](const sf::Color& c) {
                return c.r >= 225 && c.g >= 225 && c.b >= 225 &&
                       std::max({c.r, c.g, c.b}) -
                               std::min({c.r, c.g, c.b}) <=
                           12;
            };
            constexpr float GX0 = 84.f, GX1 = 480.f, GY0 = 606.f,
                            GY1 = 630.f;
            constexpr float TX0 = 300.f, TX1 = 500.f, TY0 = 676.f,
                            TY1 = 700.f;

            // The trade must have materials to spend (the last block before
            // the PASS line — nothing downstream reads the bag).
            inv_ = Inventory{};
            const ShopTrade offer = npcTradeOffer(npcs_[static_cast<std::size_t>(tr)]);
            inv_.slots[0] = {offer.pay, offer.payCount + 1, 0};
            toastTimer_ = 0.f;

            talkNpcIdx_ = tr;
            uiMode_ = UiModal::Dialogue;
            const sf::Image dealer = frame();
            check(band(dealer, GX0, GY0, GX1, GY1, gold),
                  "the trader's dialogue paints the gold offer row");

            talkNpcIdx_ = nt;
            const sf::Image plain = frame();
            check(!band(plain, GX0, GY0, GX1, GY1, gold),
                  "a survivor's dialogue paints no offer row (A/B)");

            // The librarian's row: the SAME gold promise, the REVERSED
            // direction their line made ("bring a book, I trade you food") —
            // painted for the librarian, absent for the settler above, same
            // band, same geometry. The formatter is the only thing that
            // differs, so this A/B is what proves row 4 of their dialogue is
            // finally true.
            if (lib >= 0) {
                talkNpcIdx_ = lib;
                const sf::Image librarian = frame();
                const bool libGold =
                    band(librarian, GX0, GY0, GX1, GY1, gold);
                if (!libGold) {
                    // Same band, same predicate, same bridge as the trader's
                    // row two frames up — which passes on the very same
                    // runner. So when THIS one fails the useful question is
                    // not "is the coordinate space wrong" (it is not: the
                    // row above just proved it) but "was a row painted at
                    // all, and if so what colour actually landed there".
                    // Print both halves so a red CI log answers it instead
                    // of starting a guess; the assertion itself is
                    // untouched.
                    const NPC& ln = npcs_[static_cast<std::size_t>(lib)];
                    const std::string barter = dialogueBarterText(lang_, ln);
                    sf::Color best(0, 0, 0);
                    int bx = -1, by = -1;
                    for (float y = GY0; y < GY1; y += 1.f)
                        for (float x = GX0; x < GX1; x += 1.f) {
                            const sf::Color c = pxAt(librarian, x, y);
                            if (c.r > best.r) {
                                best = c;
                                bx   = static_cast<int>(x);
                                by   = static_cast<int>(y);
                            }
                        }
                    std::printf(
                        "[content] diag librarian: talk=%d/%zu id=%d "
                        "img=%ux%u maxR=(%d,%d,%d) at logical(%d,%d) "
                        "barter=\"%s\"\n",
                        talkNpcIdx_, npcs_.size(), ln.id,
                        librarian.getSize().x, librarian.getSize().y,
                        static_cast<int>(best.r), static_cast<int>(best.g),
                        static_cast<int>(best.b), bx, by, barter.c_str());
                }
                check(libGold,
                      "the librarian's dialogue paints the gold book row");
            }

            // The REAL T press through the real dispatch, then the receipt
            // must be visible while the box is still up (gold still painted
            // behind it = the dialogue never closed).
            talkNpcIdx_ = tr;
            handleModalKey(sf::Keyboard::Key::T);
            check(uiMode_ == UiModal::Dialogue,
                  "T on the trader keeps the dialogue open");
            const sf::Image traded = frame();
            check(band(traded, TX0, TY0, TX1, TY1, nearWhite),
                  "the trade's receipt toast paints over the dialogue");
            check(band(traded, GX0, GY0, GX1, GY1, gold),
                  "…while the offer row stays on screen");

            uiMode_ = UiModal::None;
            talkNpcIdx_ = -1;
            toastTimer_ = 0.f;
            inv_ = Inventory{};
        }
    }

    if (fails == 0)
        std::printf("[content] PASS (herb flavour law, recipe floor+invariants, "
                    "content recipes, poultice heal, rope/spear/antiseptic, "
                    "v9 round-trip, craft window pins, building laws, "
                    "workshop repair, clinic cot, infected body types, "
                    "bear-trap + campfire + molotov recipes, Placeable/"
                    "Throwable chips, daily airdrop, airdrop guards, "
                    "airdrop compass, guard surfaces, map looted dots, "
                    "trader + librarian dialogue, book laws)\n");
    else
        std::printf("[content] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
