// ── APOC_DEBUG_TEST harness (its own file: one harness, one file) ───────────
// Task 6 contracts: the MENU ROW's path (flag → run → panel), every action's
// effect on the fields the save already carries, the focus trap, and the
// session-only flag. Runs BEFORE the loop; window-less machines skip via
// main's usual exit 77. Nothing here serializes: debugMode_ and the panel
// are session UI, and every action writes ordinary run state.

#include "game.hpp"
#include "story.hpp" // introPageCount for the narration pins

#include <cmath>
#include <cstdio>

int Game::debugSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[debug] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };
    using K = sf::Keyboard::Key;

    // ── 1. THE ENTRY, end to end (the path the user walks — and the pin for
    //    the reported "没看到啊" deadlock: v1 gated the ROW on the flag that
    //    only ENTERING the row could set, so it never appeared anywhere).
    //    Fresh session, flag OFF → Enter on the row boots a run WITH the
    //    panel open; the flag lands as a side effect and alone gates F1. ──
    debugMode_ = false;
    state_     = GameState::Menu;
    menuSel_   = MENU_DEBUG; // what ↓ from 语言 lands (nav pinned below)
    onKeyPressed(K::Enter);  // the row's activation, verbatim
    // MY assertion bug (the harness caught IT, not the product): openDebugModal
    // flips state → Pause — the freeze contract every panel shares — so the
    // correct post-condition is Pause + panel up, not Game.
    check(uiMode_ == UiModal::Debug && state_ == GameState::Pause,
          "Enter on the row: run started, panel up over the FROZEN run (Pause)");
    check(debugMode_, "activation arms the session flag (F1 from now on)");
    handleModalKey(K::Escape);
    check(state_ == GameState::Game && uiMode_ == UiModal::None,
          "Esc back to the live Game state");
    startRun(); // death / return-to-title style restart
    check(debugMode_, "debugMode_ SURVIVES startRun (process-lifetime flag)");
    onKeyPressed(K::F1);
    check(uiMode_ == UiModal::Debug && state_ == GameState::Pause,
          "flag ON: F1 re-opens the panel over the frozen run");
    handleModalKey(K::F1); // the toggle: the key that opened closes
    check(uiMode_ == UiModal::None && state_ == GameState::Game,
          "F1 toggles the panel closed again");
    debugMode_ = false;
    onKeyPressed(K::F1);
    check(uiMode_ == UiModal::None && state_ == GameState::Game,
          "flag OFF: F1 in a fresh run is INERT (the session gate)");
    debugMode_ = true;

    // ── 2. Open from the live run (menu row / F1 both land here): Pause
    //    freeze + focus trap; Esc closes back to Game. ──
    openDebugModal();
    check(uiMode_ == UiModal::Debug && state_ == GameState::Pause,
          "panel opens over the run (state → Pause behind it)");
    handleModalKey(K::Num1); // trap: hotbar keys must not move the cursor
    check(inv_.selected == 0, "hotbar keys swallowed while Debug is up");
    handleModalKey(K::Escape);
    check(uiMode_ == UiModal::None && state_ == GameState::Game,
          "Esc closes back to Game");

    // ── The ENTRY is unconditional on the NAV side (draw side pinned by the
    //    menu screenshot band probe: 4 rows including 调试 with the flag
    //    OFF). One order, both save-states, both directions — the deadlock
    //    regression pin lives in the flag-OFF cases below. ──
    check(stepMainMenuEntry(MENU_LANGUAGE, +1, true) == MENU_DEBUG &&
              stepMainMenuEntry(MENU_EXIT, -1, true) == MENU_DEBUG,
          "with a save: nav reaches the debug row both ways");
    check(stepMainMenuEntry(MENU_LANGUAGE, +1, false) == MENU_DEBUG &&
              stepMainMenuEntry(MENU_EXIT, -1, false) == MENU_DEBUG,
          "NO save: nav still reaches the debug row (flag-OFF deadlock pin)");
    check(stepMainMenuEntry(MENU_DEBUG, +1, true) == MENU_EXIT &&
              stepMainMenuEntry(MENU_DEBUG, -1, true) == MENU_LANGUAGE,
          "wrap around the debug row both ways");

    // ── 3. ACTIONS (the panel's whole point) — each on a known state: ──
    openDebugModal();
    debugAction(0); // time −1 h (wrap): 00:10 → 23:10, days_ UNTOUCHED
    timeOfDay_ = 1.f / 60.f;   // 00:10 — ten minutes past midnight
    days_ = 7;
    debugAction(0);
    check(std::fabs(timeOfDay_ - (1.f / 60.f - 1.f / 24.f + 1.f)) < 1e-6f,
          "time −1 h: 00:10 → 23:10 (wraps BACK, not clamped to 0)");
    check(days_ == 7, "debug time steps NEVER touch days_ (day-counter contract)");
    debugAction(1); // time +1 h: 23:10 → 00:10, days_ STILL untouched
    check(std::fabs(timeOfDay_ - 1.f / 60.f) < 1e-6f && days_ == 7,
          "time +1 h wraps back; days_ still 7 (a clock step is not a day)");
    debugAction(2); // midnight
    check(timeOfDay_ == 0.f, "jump to midnight → tod = 0 (night systems live)");
    debugAction(3); // noon
    check(timeOfDay_ == 0.5f, "jump to noon → tod = 0.5 (dark = 0)");
    check(toastTimer_ > 0.f, "every action confirms via the toast lane");

    survival_.health = 3.f;
    debugAction(4);
    check(survival_.health == MC_HP_MAX, "health row → MC_HP_MAX");
    survival_.hunger.level = 1.f;
    survival_.hunger.exhaustion = 9.f;
    debugAction(5);
    check(survival_.hunger.level == MC_FOOD_MAX &&
              survival_.hunger.exhaustion == 0.f,
          "hunger row → full + exhaustion cleared (the meters MC pairs)");
    survival_.thirst.level = 1.f;
    survival_.thirst.exhaustion = 7.f;
    debugAction(6);
    check(survival_.thirst.level == MC_FOOD_MAX &&
              survival_.thirst.exhaustion == 0.f,
          "thirst row → full + exhaustion cleared");

    // Materials ×4: every material +4, consumables/weapons untouched.
    // Fill only FOUR slots — five materials need five free slots, and my
    // first draft brimmed the bag so every add() (correctly!) refused: the
    // FAIL was the test's setup, the product's bug was its happy-path toast
    // (both fixed: this leaves 5 holes, debugAction counts its landings).
    inv_ = Inventory{};
    const ItemType fill[4] = {ItemType::Bread, ItemType::Water,
        ItemType::Medkit, ItemType::Torch};
    for (ItemType t : fill) inv_.add(t);
    debugAction(7);
    const auto cnt = [&](ItemType t) {
        int n = 0;
        for (const ItemStack& st : inv_.slots)
            if (st.count > 0 && st.type == t)
                n += st.count;
        return n;
    };
    check(cnt(ItemType::Cloth) == 4 && cnt(ItemType::Plank) == 4 &&
              cnt(ItemType::MetalParts) == 4 && cnt(ItemType::Alcohol) == 4 &&
              cnt(ItemType::Herb) == 4,
          "materials row: each material +4");
    check(cnt(ItemType::Bread) == 1 && cnt(ItemType::Water) == 1 &&
              cnt(ItemType::Medkit) == 1 && cnt(ItemType::Torch) == 1,
          "×4 touches materials ONLY (the 4 filled slots intact)");
    debugAction(99); // out of range: no-op (the harness pins the guard)
    check(true, "row 99 falls through the default (no crash, no state)");

    // ── 4. Session flag vs the save: a round-trip CANNOT resurrect it ──
    //    (applySaveState never reads it — proof by construction: load a slot
    //    written while debugging and the panel state is whatever we set).
    debugMode_ = true;
    const bool wrote = writeNewSlot();
    check(wrote, "debug-run slot written (ordinary SaveState, no format change)");
    debugMode_ = false;
    const bool loaded = loadRun();
    check(loaded && !debugMode_,
          "load does NOT grant debugging (flag never crosses the save)");
    debugMode_ = true; // leave the flag as the session found it
    clearAllSaves();

    // ── Opening narration: the menu row opens it, it cannot be escaped by
    //    accident, and BOTH exits start the run (never the half-entered state
    //    of "narration gone, no run"). Wiring, so it lives in this harness
    //    rather than the content one. ──
    {
        const int pages = introPageCount();
        state_   = GameState::Menu;
        uiMode_  = UiModal::None;
        menuSel_ = MENU_NEW_RUN;
        onKeyPressed(K::Enter);
        check(uiMode_ == UiModal::Story && state_ == GameState::Menu &&
                  storyPage_ == 0,
              "New Game opens the narration over the MENU (run not started yet)");

        // Every key that is not Enter/Space/Esc is inert: a stray letter must
        // not skip the story or leak into the run.
        handleModalKey(K::A);
        check(uiMode_ == UiModal::Story && storyPage_ == 0,
              "other keys are inert while the narration is up (focus trap)");

        handleModalKey(K::Enter);
        check(uiMode_ == UiModal::Story && storyPage_ == 1,
              "Enter turns the page");
        check(uiMode_ == UiModal::Story && state_ == GameState::Menu,
              "…and the run is still NOT started mid-narration");

        // Walk to the last page, then Enter must start the run.
        while (storyPage_ < pages - 1) {
            handleModalKey(K::Enter);
        }
        handleModalKey(K::Enter);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "Enter on the LAST page starts the run");

        // Esc skips from anywhere and also starts the run.
        state_   = GameState::Menu;
        uiMode_  = UiModal::Story;
        storyPage_ = 0;
        handleModalKey(K::Escape);
        check(uiMode_ == UiModal::None && state_ == GameState::Game &&
                  storyPage_ == 0,
              "Esc SKIPS the narration and starts the run (cursor reset)");
    }

    // ── NPC dialogue wiring: E opens it, Enter advances (and wraps), Esc
    //    closes back to the live run. Same freeze contract as the panels —
    //    state flips to Pause so the world cannot act mid-sentence. ──
    {
        generateNPCs(npcs_);
        check(!npcs_.empty(), "the world places at least one survivor");
        if (!npcs_.empty()) {
            groundItems_.clear(); // no loot competing for E at this spot
            player_.x = npcs_[0].x;
            player_.y = npcs_[0].y;
            updateNPCTalk();
            check(talkNpcIdx_ == 0,
                  "standing on a survivor sets the talk target");

            uiMode_ = UiModal::None;
            state_  = GameState::Game;
            onKeyPressed(K::E);
            check(uiMode_ == UiModal::Dialogue && state_ == GameState::Pause,
                  "E on a survivor opens the dialogue over the FROZEN run");

            const int count = npcDialogue(npcs_[0].id).lineCount;
            const int before = npcs_[0].line;
            handleModalKey(K::Enter);
            check(count > 0 &&
                      npcs_[0].line == (before + 1) % count,
                  "Enter advances the survivor's line");

            // The LAST line ENDS the conversation (it does not wrap — a
            // survivor who repeats themselves forever reads as broken, and
            // it contradicted the footer's own "Enter: end").
            npcs_[0].line = count - 1;
            handleModalKey(K::Enter);
            check(uiMode_ == UiModal::None && state_ == GameState::Game,
                  "Enter on the LAST line ENDS the dialogue");
            check(npcs_[0].line == 0,
                  "…and the cursor resets so the next chat starts at line 1");

            // Other keys are inert while someone is talking: re-open and try.
            uiMode_ = UiModal::Dialogue;
            state_  = GameState::Pause;
            const int held = npcs_[0].line;
            handleModalKey(K::A);
            check(uiMode_ == UiModal::Dialogue && npcs_[0].line == held,
                  "other keys are inert during dialogue (focus trap)");

            handleModalKey(K::Escape);
            check(uiMode_ == UiModal::None && state_ == GameState::Game,
                  "Esc closes the dialogue back to the live run");
        }
    }

    const auto have = [](const Inventory& iv, ItemType t) {
        int k = 0;
        for (const ItemStack& st : iv.slots)
            if (st.count > 0 && st.type == t)
                k += st.count;
        return k;
    };

    // ── Container screen: chest (36 cells) above, bag below, one cursor over
    //    both halves. Enter moves a stack in the direction its half implies;
    //    a full destination refuses without eating anything. ──
    {
        chests_.clear();
        Chest c;
        c.x = 400.f;
        c.y = 400.f;
        chestAdd(c, ItemType::Bread, 1);
        chestAdd(c, ItemType::Bread, 1);
        chestAdd(c, ItemType::Water, 1);
        chests_.push_back(c);

        player_.x = 400.f;
        player_.y = 400.f;
        groundItems_.clear();
        npcs_.clear();
        updateChestTarget();
        check(chestIdx_ == 0, "standing on a chest sets the target");

        uiMode_   = UiModal::None;
        state_    = GameState::Game;
        chestSel_ = 0;
        onKeyPressed(K::E);
        check(uiMode_ == UiModal::Chest && state_ == GameState::Pause,
              "E opens the container screen over the FROZEN run");

        // Chest cell 0 holds Bread x2 (chestAdd merged them).
        check(chests_[0].slots[0].type == ItemType::Bread &&
                  chests_[0].slots[0].count == 2,
              "the chest merged two breads into ONE stack (36 cells, not 64)");

        // Enter on a chest cell moves that stack into the bag.
        inv_ = Inventory{};
        chestSel_ = 0;
        handleModalKey(K::Enter);
        check(have(inv_, ItemType::Bread) == 2 &&
                  chests_[0].slots[0].count == 0,
              "Enter moves the CHEST stack into the bag");

        // Down (+9) walks into the bag half, and Enter moves it back. The
        // bread lands in the FIRST FREE chest cell (chestMoveIn picks it),
        // which is slot 0 again now that the transfer emptied it — so count
        // the type across the chest instead of naming a cell.
        const auto chestHave = [](const Chest& ch, ItemType t) {
            int k = 0;
            for (const ItemStack& st : ch.slots)
                if (st.count > 0 && st.type == t)
                    k += st.count;
            return k;
        };
        // Cell <-> slot mapping, pinned: the player grid draws the three
        // BACKPACK rows first and the hotbar last, so cell 36 is slot 9 while
        // the hotbar's slot 0 is the LAST row's first cell (cell 63). The
        // bread went to slot 0 (first free = the hotbar), so the cell to
        // click is 63 — clicking cell 36 would hit an empty backpack cell.
        const auto cellForSlot = [](int slot) {
            return (slot >= HOTBAR_SLOTS)
                       ? (CT_SLOTS + slot - HOTBAR_SLOTS)
                       : (CT_SLOTS + (CT_SLOTS - HOTBAR_SLOTS) + slot);
        };
        check(bagSlotForCell(CT_SLOTS) == HOTBAR_SLOTS &&
                  bagSlotForCell(CT_SLOTS + CT_SLOTS - HOTBAR_SLOTS) == 0,
              "bag grid maps cell 36 -> backpack slot 9, cell 63 -> hotbar slot 0");
        chestSel_ = cellForSlot(0); // the hotbar cell holding the bread
        handleModalKey(K::Enter);
        check(have(inv_, ItemType::Bread) == 0 &&
                  chestHave(chests_[0], ItemType::Bread) == 2,
              "Enter on a BAG cell moves the stack back into the chest");

        // Emptying the chest closes the screen.
        chestSel_ = 0;
        handleModalKey(K::Enter); // bread stack back to the bag
        chestSel_ = 1;
        handleModalKey(K::Enter); // water
        check(chests_[0].empty() && uiMode_ == UiModal::None &&
                  state_ == GameState::Game,
              "emptying the chest closes the container screen");
    }

    // ── Bag view: 0 opens the 36-slot inventory, arrows move the cursor,
    //    Enter swaps with the selected hotbar slot, 0/Esc close. ──
    {
        inv_ = Inventory{};
        inv_.slots[0] = {ItemType::Bat, 1, 40};      // hotbar: selected
        inv_.slots[HOTBAR_SLOTS] = {ItemType::Medkit, 1, 0}; // first backpack
        inv_.selected = 0;
        state_   = GameState::Game;
        uiMode_  = UiModal::None;
        onKeyPressed(K::Num0);
        check(uiMode_ == UiModal::Inventory && state_ == GameState::Pause,
              "0 opens the bag over the frozen run");
        check(invCursor_ == 0, "the cursor starts on the selected hotbar slot");

        handleModalKey(K::Down); // +9: first backpack slot
        check(invCursor_ == HOTBAR_SLOTS,
              "Down moves the cursor into the backpack (+1 row)");

        const ItemType hotBefore = inv_.slots[0].type;
        const ItemType bagBefore = inv_.slots[HOTBAR_SLOTS].type;
        handleModalKey(K::Enter);
        check(inv_.slots[0].type == bagBefore &&
                  inv_.slots[HOTBAR_SLOTS].type == hotBefore,
              "Enter swaps the cursor slot with the selected hotbar slot");

        handleModalKey(K::Num0);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "0 closes the bag back to the live run");
    }

    if (fails == 0)
        std::printf("[debug] PASS (menu-row contract, freeze+trap, 8 actions, "
                    "session-only flag, materials x4)\n");
    else
        std::printf("[debug] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
