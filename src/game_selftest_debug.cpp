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
#include <fstream>
#include <sstream>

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
    // Selection is mouse-only now: a click on the row calls this function.
    activateMainMenuEntry(MENU_DEBUG);
    // MY assertion bug (the harness caught IT, not the product): openDebugModal
    // flips state → Pause — the freeze contract every panel shares — so the
    // correct post-condition is Pause + panel up, not Game.
    check(uiMode_ == UiModal::Debug && state_ == GameState::Pause,
          "a menu row click starts the run, panel up over the FROZEN run");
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

    // ── The ENTRY is unconditional on the NAV side (the DRAW side is
    //    pinned by drawMainMenu reading the SAME MENU_ROW_Y0/PITCH constants
    //    this hit-test uses — one source, two consumers). One order, both
    //    save-states, both directions — the deadlock regression pin lives in
    //    the flag-OFF cases below. ──
    // Navigation is gone, so the old stepMainMenuEntry pins became the
    // HIT-TEST pins: the row under a y is the row a click would activate, and
    // the hidden Load row is skipped by construction (hasSave=false shifts
    // the ids by one).
    // With a save: Load(0) New(1) Lang(2) Debug(3) Help(4) Settings(5) Exit(6)
    //              → index 3.
    // Without:     New(0)  Lang(1) Debug(2) Help(3) Settings(4) Exit(5)
    //              → index 2.
    check(mainMenuRowAt(256.f + 3.f * MENU_ROW_PITCH, true) == MENU_DEBUG &&
              mainMenuRowAt(256.f + 2.f * MENU_ROW_PITCH, false) == MENU_DEBUG,
          "the Debug row hit-tests at its DRAWN row with and without a save");
    check(mainMenuRowAt(256.f, true) == MENU_LOAD &&
              mainMenuRowAt(256.f, false) == MENU_NEW_RUN,
          "row 0 is Load with a save, New Game without (the hidden-row shift)");
    check(mainMenuRowAt(10.f, true) == -1, "above the list hits nothing");
    // The Controls row was appended BEFORE Exit, so Debug (index 3) and every
    // pin above stay put: with a save Help is row 4, without it row 3.
    check(mainMenuRowAt(256.f + 4.f * MENU_ROW_PITCH, true) == MENU_HELP &&
              mainMenuRowAt(256.f + 3.f * MENU_ROW_PITCH, false) == MENU_HELP,
          "the Controls row hit-tests at its DRAWN row in both save states");
    // 设置/Settings is appended the same way (before Exit), for the same
    // reason: Help keeps index 4 with a save and only Exit moves.
    check(mainMenuRowAt(256.f + 5.f * MENU_ROW_PITCH, true) ==
              MENU_SETTINGS &&
              mainMenuRowAt(256.f + 4.f * MENU_ROW_PITCH, false) ==
                  MENU_SETTINGS,
          "the Settings row hit-tests at its DRAWN row in both save states");
    check(mainMenuRowAt(256.f + 6.f * MENU_ROW_PITCH, true) == MENU_EXIT &&
              mainMenuRowAt(256.f + 5.f * MENU_ROW_PITCH, false) == MENU_EXIT,
          "Exit stays the LAST row (the appended entries did not push it off)");
    check(mainMenuRowAt(256.f + 7.f * MENU_ROW_PITCH, true) == -1,
          "one row below the seven-entry menu list hits nothing");
    // Pause list: Controls is the 5th of seven, Settings the 6th, Main Menu
    // the last — and the hint below them stays at 690 because the pitch
    // (PAUSE_ROW_PITCH) packs row 6 into 642..670 (band ends 688).
    check(pauseRowAt(PAUSE_ROW_Y0 + 4.f * PAUSE_ROW_PITCH) == PAUSE_HELP &&
              pauseRowAt(PAUSE_ROW_Y0 + 5.f * PAUSE_ROW_PITCH) ==
                  PAUSE_SETTINGS &&
              pauseRowAt(PAUSE_ROW_Y0 + 6.f * PAUSE_ROW_PITCH) ==
                  PAUSE_MAIN_MENU,
          "pause rows 5/6/7 are Controls, Settings and Main Menu "
          "(order matches the draw)");
    check(pauseRowAt(PAUSE_ROW_Y0 + 7.f * PAUSE_ROW_PITCH) == -1,
          "one row below the seven-entry pause list hits nothing");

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
    for (ItemType t : fill) inv_.add(t, -1);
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
        // Keyboard activation is gone: a click on the row is the entry.
        activateMainMenuEntry(MENU_NEW_RUN);
        check(uiMode_ == UiModal::Story && state_ == GameState::Menu &&
                  storyPage_ == 0,
              "New Game opens the narration over the MENU (run not started yet)");

        // ANY key turns the page now ("press any key to continue"): a stray
        // letter must not leak into the run, but it does advance the story.
        handleModalKey(K::A);
        check(uiMode_ == UiModal::Story && storyPage_ == 1,
              "any key turns the page (not just Enter)");
        check(uiMode_ == UiModal::Story && state_ == GameState::Menu,
              "…and the run is still NOT started mid-narration");

        // Walk to the last page, then any key must start the run. The loop is
        // BOUNDED: a test that spins forever when a key stops working is
        // worse than one that fails — this exact loop hung the debug gate
        // because Enter no longer opened the story, so storyPage_ never moved.
        for (int guard = 0; guard < pages + 2 && storyPage_ < pages - 1;
             ++guard) {
            handleModalKey(K::A);
        }
        handleModalKey(K::A);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "any key on the LAST page starts the run");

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
            handleModalKey(K::A); // ANY key advances ("press any key")
            check(count > 0 && npcs_[0].line == before + 1,
                  "any key advances the survivor's line");

            // The LAST line ENDS the conversation (it does not wrap — a
            // survivor who repeats themselves forever reads as broken, and
            // it contradicted the footer's own "Enter: end").
            npcs_[0].line = count - 1;
            handleModalKey(K::Space);
            check(uiMode_ == UiModal::None && state_ == GameState::Game,
                  "any key on the LAST line ENDS the dialogue");
            check(npcs_[0].line == 0,
                  "…and the cursor resets so the next chat starts at line 1");

            // A stray letter now ADVANCES instead of being inert — that is
            // the "press any key" contract, and it must not leak into the
            // world (still Pause, still in the dialogue).
            uiMode_ = UiModal::Dialogue;
            state_  = GameState::Pause;
            npcs_[0].line = 0;
            handleModalKey(K::A);
            check(uiMode_ == UiModal::Dialogue && state_ == GameState::Pause &&
                      npcs_[0].line == 1,
                  "any key advances and stays trapped in the dialogue");

            handleModalKey(K::Escape);
            check(uiMode_ == UiModal::None && state_ == GameState::Game,
                  "Esc closes the dialogue back to the live run");
        }
    }

    // ── The trader's T: a real barter inside the dialogue ─────────────────
    // The gold offer row PROMISES "T trades", so T must execute exactly one
    // atomic trade (receipt toast, same line, box stays up), a refusal must
    // still leave a receipt, and on anyone else T must keep the any-key
    // advance contract the footer still advertises (rule 1: every key the
    // screen names does the one thing it says, and nothing else changes
    // meaning). ──
    {
        generateNPCs(npcs_);
        groundItems_.clear(); // no loot competing for the talk target
        int tr = -1;
        for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
            if (npcs_[static_cast<std::size_t>(i)].id == NPC_TRADER) {
                tr = i;
                break;
            }
        check(tr >= 0, "the deterministic world generates a trader");
        if (tr >= 0) {
            player_.x = npcs_[static_cast<std::size_t>(tr)].x;
            player_.y = npcs_[static_cast<std::size_t>(tr)].y;
            updateNPCTalk();
            check(talkNpcIdx_ == tr, "standing on the trader targets them");

            const ShopTrade offer = npcTradeOffer(npcs_[static_cast<std::size_t>(tr)]);
            check(offer.valid, "the trader publishes an offer to press T on");

            // Happy path: stock price + 2 so the Ok branch must spend
            // exactly payCount and leave the +2 behind.
            inv_ = Inventory{};
            for (int i = 0; i < offer.payCount + 2; ++i)
                inv_.add(offer.pay, -1);
            uiMode_ = UiModal::Dialogue;
            state_  = GameState::Pause;
            npcs_[static_cast<std::size_t>(tr)].line = 0;
            toastTimer_ = 0.f;
            handleModalKey(K::T);
            int payLeft = 0, got = 0;
            for (const ItemStack& st : inv_.slots) {
                if (st.type == offer.pay) payLeft += st.count;
                if (st.type == offer.get) got += st.count;
            }
            check(uiMode_ == UiModal::Dialogue && state_ == GameState::Pause,
                  "T trades WITHOUT closing the dialogue");
            check(npcs_[static_cast<std::size_t>(tr)].line == 0,
                  "T does not advance the line (one press, one action)");
            check(payLeft == 2 && got == offer.getCount,
                  "T spends exactly payCount and yields exactly getCount");
            check(toastTimer_ > 0.f, "T leaves a receipt toast to read");

            // Refusal: an empty bag → NoMaterials, receipt still painted,
            // bag untouched (atomic, same law B6 pins for the counter).
            inv_ = Inventory{};
            toastTimer_ = 0.f;
            handleModalKey(K::T);
            check(toastTimer_ > 0.f,
                  "a refusal still leaves a receipt to read");
            check(uiMode_ == UiModal::Dialogue &&
                      npcs_[static_cast<std::size_t>(tr)].line == 0,
                  "a refusal keeps the box up on the same line");

            // The LAST line: T still trades (barter on the last page is
            // legal) and must not END the conversation.
            inv_ = Inventory{};
            for (int i = 0; i < offer.payCount + 2; ++i)
                inv_.add(offer.pay, -1);
            npcs_[static_cast<std::size_t>(tr)].line =
                npcDialogue(npcs_[static_cast<std::size_t>(tr)].id).lineCount - 1;
            handleModalKey(K::T);
            got = 0;
            for (const ItemStack& st : inv_.slots)
                if (st.type == offer.get) got += st.count;
            check(got == offer.getCount && uiMode_ == UiModal::Dialogue,
                  "T on the LAST line trades and stays open");
            handleModalKey(K::Escape);
            check(uiMode_ == UiModal::None && state_ == GameState::Game,
                  "Esc still closes after a trade");

            // Anyone else: T is just a key — the footer's "any key" contract
            // must hold for non-dealers (recast row 0 so the check cannot
            // accidentally land on another trader, and RE-STAND on them so
            // the real scan retargets talkNpcIdx_ the way play would).
            npcs_[0].id = NPC_SETTLER;
            player_.x = npcs_[0].x;
            player_.y = npcs_[0].y;
            updateNPCTalk();
            check(talkNpcIdx_ == 0, "re-standing on row 0 retargets it");
            uiMode_ = UiModal::Dialogue;
            state_  = GameState::Pause;
            npcs_[0].line = 0;
            handleModalKey(K::T);
            check(uiMode_ == UiModal::Dialogue && npcs_[0].line == 1,
                  "T on a non-dealer ADVANCES like any other key");
            handleModalKey(K::Escape);
        }
    }

    // ── The librarian's T: the promise the fourth line made, executed ─────
    // Same key contract as the trader's (batch 9) with the direction
    // REVERSED — the line said "bring a book, I trade food", so the BOOK
    // leaves the bag and the BREAD arrives. One press = one atomic trade
    // with a receipt; the refusal path pays nothing; the box stays up. ──
    {
        int lib = -1;
        for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
            if (npcs_[static_cast<std::size_t>(i)].id == NPC_LIBRARIAN) {
                lib = i;
                break;
            }
        check(lib >= 0, "the deterministic world generates a librarian");
        if (lib >= 0) {
            player_.x = npcs_[static_cast<std::size_t>(lib)].x;
            player_.y = npcs_[static_cast<std::size_t>(lib)].y;
            updateNPCTalk();
            check(talkNpcIdx_ == lib, "standing on the librarian targets them");

            const ShopTrade offer = librarianTradeOffer(
                npcs_[static_cast<std::size_t>(lib)]);
            check(offer.valid && offer.pay == ItemType::Book &&
                      offer.payCount == 1 && offer.get == ItemType::Bread &&
                      offer.getCount == 2,
                  "the librarian quotes exactly the promised 1 book → 2 bread");

            // Happy path: two books in, one spent, two bread out.
            inv_ = Inventory{};
            inv_.add(ItemType::Book, -1);
            inv_.add(ItemType::Book, -1);
            uiMode_ = UiModal::Dialogue;
            state_  = GameState::Pause;
            npcs_[static_cast<std::size_t>(lib)].line = 0;
            toastTimer_ = 0.f;
            handleModalKey(K::T);
            int books = 0, bread = 0;
            for (const ItemStack& st : inv_.slots) {
                if (st.type == ItemType::Book) books += st.count;
                if (st.type == ItemType::Bread) bread += st.count;
            }
            check(books == 1 && bread == 2,
                  "T spends one book and pays the promised two bread");
            check(toastTimer_ > 0.f, "the librarian leaves a receipt to read");
            check(uiMode_ == UiModal::Dialogue &&
                      npcs_[static_cast<std::size_t>(lib)].line == 0,
                  "T neither advances the line nor closes the box");

            // Refusal: no book → nothing is spent and nothing is paid; the
            // receipt still paints (a refusal is an answer, never silence).
            inv_ = Inventory{};
            toastTimer_ = 0.f;
            handleModalKey(K::T);
            bread = 0;
            for (const ItemStack& st : inv_.slots)
                if (st.type == ItemType::Bread) bread += st.count;
            check(toastTimer_ > 0.f && bread == 0,
                  "without a book: refusal receipt, no bread minted");
            check(uiMode_ == UiModal::Dialogue,
                  "a refusal keeps the box up on the same line");

            handleModalKey(K::Escape);
            check(uiMode_ == UiModal::None && state_ == GameState::Game,
                  "Esc still closes after the librarian's trade");
        }
    }

    // ── NPC highlight geometry: the frame must cover the FIGURE. It used to
    //    be the 26 px interaction box, which framed only the survivor's legs
    //    (reported from play: "只有下半身有个方框"). ──
    {
        const float bx = 100.f, by = 200.f;
        const ScreenRect r = npcHighlightRect(bx, by, 27.f, SPRITE_PX, true);
        check(r.x + r.w * 0.5f == bx + ITEM_BOX * 0.5f &&
                  r.w >= 27.f,
              "the highlight is centred on the footprint and wider than the art");
        check(r.y <= by + ITEM_BOX - SPRITE_PX && r.y + r.h >= by + ITEM_BOX,
              "…and spans head to feet, not just the legs");
        const ScreenRect f = npcHighlightRect(bx, by, 0.f, 0.f, false);
        check(f.w == ITEM_BOX + 6.f && f.h == ITEM_BOX + 6.f,
              "the procedural figure keeps the small box");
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
        // This block pins the TRANSFER SCREEN, so it selects the setting's
        // panel half: 一键全取 (the default) would loot the box on this very
        // press and never open a screen. Its own contract is pinned in the
        // block right after this one.
        opts_.chestMode = CHEST_MODE_PANEL;
        onKeyPressed(K::E);
        check(uiMode_ == UiModal::Chest && state_ == GameState::Pause,
              "E opens the container screen over the FROZEN run");

        // Chest cell 0 holds Bread x2 (chestAdd merged them).
        check(chests_[0].slots[0].type == ItemType::Bread &&
                  chests_[0].slots[0].count == 2,
              "the chest merged two breads into ONE stack (36 cells, not 64)");

        // LEFT click carries the stack; LEFT click on a bag cell drops it.
        // This is Minecraft's model: the clicked cell and the cursor stack,
        // nothing auto-collected.
        const auto chestHave = [](const Chest& ch, ItemType t) {
            int k = 0;
            for (const ItemStack& st : ch.slots)
                if (st.count > 0 && st.type == t)
                    k += st.count;
            return k;
        };
        inv_   = Inventory{};
        held_  = ItemStack{};
        containerSlotClick(0, true);  // right: take HALF of Bread x2
        check(held_.count == 1 && chestHave(chests_[0], ItemType::Bread) == 1,
              "right click takes HALF (rounded up), the rest stays");
        containerSlotClick(0, true);  // right: put the one back
        check(held_.count == 0 &&
                  chestHave(chests_[0], ItemType::Bread) == 2,
              "right click places exactly ONE back");

        containerSlotClick(0, false);          // left: pick up Bread x2
        check(held_.type == ItemType::Bread && held_.count == 2,
              "left click picks the whole stack up onto the cursor");
        containerSlotClick(CT_SLOTS, false);   // left: drop it in bag cell 36
        check(have(inv_, ItemType::Bread) == 2 && held_.count == 0,
              "left click places it in the bag (cell 36 = backpack slot 9)");

        // Bag -> chest: pick up from the SAME cell and drop on a chest cell.
        containerSlotClick(CT_SLOTS, false);
        containerSlotClick(0, false);
        check(have(inv_, ItemType::Bread) == 0 &&
                  chestHave(chests_[0], ItemType::Bread) == 2,
              "the carried stack survives moving between the two halves");

        // The grid mapping is pinned: backpack rows first, hotbar last.
        check(bagSlotForCell(CT_SLOTS) == HOTBAR_SLOTS &&
                  bagSlotForCell(CT_SLOTS + CT_SLOTS - HOTBAR_SLOTS) == 0,
              "bag grid maps cell 36 -> backpack slot 9, cell 63 -> hotbar slot 0");

        // Emptying the chest does NOT auto-close (the player may still be
        // mid-gesture); Esc is the way out.
        containerSlotClick(0, false);           // bread -> cursor
        containerSlotClick(CT_SLOTS, false);    // -> bag cell 36
        containerSlotClick(1, false);           // water -> cursor
        containerSlotClick(CT_SLOTS + 1, false); // -> bag cell 37
        check(chests_[0].empty() && held_.count == 0,
              "both stacks moved out of the chest");
        check(uiMode_ == UiModal::Chest,
              "…and the screen stays open (no auto-close mid-gesture)");
        handleModalKey(K::Escape);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "Esc closes the container screen");
    }

    // ── 开箱方式 = 一键全取 (the DEFAULT): E loots, no screen ────────────
    // The very same press as the block above, with the shipped default:
    // everything that fits lands in the bag in ONE press, the box empties,
    // the run never freezes (no modal, no state change) and the toast says
    // how much moved. The transfer screen is the setting's OTHER value —
    // both are live, the setting picks between them.
    {
        chests_.clear();
        Chest c;
        c.x = 400.f;
        c.y = 400.f;
        chestAdd(c, ItemType::Bread, 1);
        chestAdd(c, ItemType::Bread, 1);
        chestAdd(c, ItemType::Water, 1);
        chests_.push_back(c);
        player_.x    = 400.f;
        player_.y    = 400.f;
        groundItems_.clear();
        npcs_.clear();
        inv_     = Inventory{};
        held_    = ItemStack{};
        updateChestTarget();
        check(chestIdx_ == 0, "standing on a chest sets the target");

        opts_.chestMode = CHEST_MODE_AUTO; // the DEFAULT value
        uiMode_     = UiModal::None;
        state_      = GameState::Game;
        toastTimer_ = 0.f;
        onKeyPressed(K::E);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "一键全取 opens no screen and never freezes the run");
        check(chests_[0].empty(), "…and the whole box is emptied");
        check(have(inv_, ItemType::Bread) == 2 &&
                  have(inv_, ItemType::Water) == 1,
              "every stack arrived intact (2 bread + 1 water)");
        check(toastTimer_ > 0.f && toast_.find('3') != std::string::npos,
              "the toast says HOW MUCH moved (3 items)");
    }

    // ── Bag screen: 0 opens it, the MOUSE does the moving (Minecraft's
    //    carried-stack model), 0/Esc close. ──
    {
        inv_ = Inventory{};
        inv_.slots[0] = {ItemType::Bat, 1, 40};              // hotbar
        inv_.slots[HOTBAR_SLOTS] = {ItemType::Medkit, 1, 0}; // first backpack
        inv_.selected = 0;
        held_    = ItemStack{};
        state_   = GameState::Game;
        uiMode_  = UiModal::None;
        onKeyPressed(K::Num0);
        check(uiMode_ == UiModal::Inventory && state_ == GameState::Pause,
              "0 opens the bag over the frozen run");
        check(invCursor_ == 0, "the cursor starts on the selected hotbar slot");

        // Hotbar keys are swallowed while the bag is up.
        handleModalKey(K::Num3);
        check(inv_.selected == 0, "hotbar keys swallowed while the bag is up");

        // Take the bat, put it in the backpack cell, take the medkit back.
        bagSlotClick(0, false);            // pick the bat up
        check(held_.type == ItemType::Bat && held_.durability == 40,
              "left click carries the bat WITH its durability");
        bagSlotClick(HOTBAR_SLOTS + 3, false); // drop into backpack slot 12
        check(inv_.slots[HOTBAR_SLOTS + 3].type == ItemType::Bat &&
                  inv_.slots[HOTBAR_SLOTS + 3].durability == 40 &&
                  inv_.slots[0].count == 0,
              "…and places it in the backpack cell unchanged");

        // Right click with a weapon onto a cell holding a DIFFERENT type does
        // nothing at all (MC rule): the medkit stays and the bat stays in hand.
        bagSlotClick(HOTBAR_SLOTS + 3, false); // pick the bat up again
        bagSlotClick(HOTBAR_SLOTS, true);      // right click the medkit cell
        check(inv_.slots[HOTBAR_SLOTS].type == ItemType::Medkit &&
                  held_.type == ItemType::Bat && held_.count == 1,
              "right click on a different type places nothing");

        held_ = ItemStack{}; // put the leftover back before closing
        handleModalKey(K::Num0);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "0 closes the bag back to the live run");
    }

      // Closing with a full bag must spill the held instance onto the floor,
      // preserving a worn weapon's life and only the front torch's fuel.
      {
            inv_ = Inventory{};
            for (ItemStack& st : inv_.slots)
                  st = {ItemType::Bread, STACK_MAX, 0};
            groundItems_.clear();
            chestIdx_ = -1;
            state_ = GameState::Game;
            uiMode_ = UiModal::None;
            held_ = {ItemType::Bat, 1, 7};
            onKeyPressed(K::Num0);
            handleModalKey(K::Num0);
            check(uiMode_ == UiModal::None && groundItems_.size() == 1 &&
                          groundItems_[0].type == ItemType::Bat &&
                          groundItems_[0].durability == 7,
                    "closing a full bag drops the worn weapon with its durability");

            groundItems_.clear();
            held_ = {ItemType::Torch, 2, 73};
            onKeyPressed(K::Num0);
            handleModalKey(K::Escape);
            check(uiMode_ == UiModal::None && groundItems_.size() == 2 &&
                          groundItems_[0].durability == 73 &&
                          groundItems_[1].durability == TORCH_START_DUR,
                    "closing a full bag drops the worn torch then a fresh one");
      }

    // ── Double-click gather (MC: "grabs up to a full stack") ──────────────
    // Pure-function invariants first, through items.hpp's public overloads,
    // so a break in the shared body fails here loudly and specifically.
    {
        {
            Inventory probe{};
            probe.slots[0] = {ItemType::Bread, 10, 0};
            probe.slots[3] = {ItemType::Bread, 40, 0};
            probe.slots[4] = {ItemType::Water, 5, 0}; // different type: inert
            ItemStack cursor = {ItemType::Bread, 20, 0};
            check(gatherSameType(probe, 0, INV_SLOTS, ItemType::Bread, cursor),
                  "gather reports true when it moved something");
            check(cursor.count == STACK_MAX,
                  "gather pulls matching stacks up to exactly STACK_MAX");
            check(probe.slots[0].count == 0 && probe.slots[3].count == 6 &&
                      probe.slots[4].count == 5,
                  "gather empties matching slots in order and never past "
                  "STACK_MAX (6 Bread stay behind), leaving other types inert");
        }
        {
            Inventory probe{};
            probe.slots[0] = {ItemType::Bread, STACK_MAX, 0};
            ItemStack cursor = {ItemType::Bread, STACK_MAX, 0};
            check(!gatherSameType(probe, 0, INV_SLOTS, ItemType::Bread, cursor),
                  "a full cursor gathers nothing (returns false, silent)");
            check(cursor.count == STACK_MAX && probe.slots[0].count == STACK_MAX,
                  "…and never moves anything past STACK_MAX");
        }
        {
            // TYPE guard: the carried stack is the TARGET. Water on the
            // cursor asking for Bread's sweep must abort whole, never
            // absorb (a mixed stack cannot be placed back — the one thing
            // slotClick's model forbids).
            Inventory probe{};
            probe.slots[0] = {ItemType::Bread, 10, 0};
            ItemStack cursor = {ItemType::Water, 3, 0};
            check(!gatherSameType(probe, 0, INV_SLOTS, ItemType::Bread, cursor),
                  "a foreign type on the cursor aborts the sweep");
            check(cursor.type == ItemType::Water && cursor.count == 3 &&
                      probe.slots[0].count == 10,
                  "…neither side changed");
        }
        {
            // Span clamp: a pure function the tests poke directly must
            // treat an out-of-range [begin,end) as empty, not UB.
            Inventory probe{};
            probe.slots[0] = {ItemType::Bread, 10, 0};
            ItemStack cursor{};
            check(!gatherSameType(probe, INV_SLOTS, INV_SLOTS + 4,
                                  ItemType::Bread, cursor),
                  "an out-of-range span gathers nothing (clamped, no UB)");
            check(cursor.count == 0 && probe.slots[0].count == 10,
                  "…the stack survives");
        }
        {
            Inventory probe{};
            probe.slots[0] = {ItemType::Bat, 1, 40};
            probe.slots[1] = {ItemType::Bat, 1, 30};
            ItemStack cursor{};
            check(!gatherSameType(probe, 0, INV_SLOTS, ItemType::Bat, cursor),
                  "weapons never gather (durability lives on the instance)");
            check(cursor.count == 0 && probe.slots[0].count == 1 &&
                      probe.slots[1].count == 1,
                  "…both bats stay exactly where they were");
        }
        {
            // Torch front rule: a worn incoming stack must NOT be promoted
            // to fresh fuel, but a fresh one may join a carried stack.
            Inventory probe{};
            probe.slots[0] = {ItemType::Torch, 1, 50};  // worn
            probe.slots[1] = {ItemType::Torch, 1, 60};  // worn
            probe.slots[2] = {ItemType::Torch, 1, TORCH_START_DUR}; // fresh
            ItemStack cursor = {ItemType::Torch, 2, TORCH_START_DUR};
            check(gatherSameType(probe, 0, INV_SLOTS, ItemType::Torch, cursor),
                  "the fresh torch joins the carried stack");
            check(cursor.count == 3 && cursor.durability == TORCH_START_DUR,
                  "…and the worn ones were skipped (no conjured fuel)");
            check(probe.slots[0].count == 1 && probe.slots[0].durability == 50,
                  "the worn torch keeps its burn where it lies");
        }
        {
            // Empty cursor: the FIRST source becomes the carried front as-is
            // (any wear is legal — it IS the front now).
            Inventory probe{};
            probe.slots[1] = {ItemType::Torch, 1, 50};
            ItemStack cursor{};
            check(gatherSameType(probe, 0, INV_SLOTS, ItemType::Torch, cursor) &&
                      cursor.count == 1 && cursor.durability == 50,
                  "an empty cursor takes the first source's front as-is");
        }

        // Game level: the pair logic. Calls mirror what onModalClick does
        // (classify → slot click / gather), because the window-geometry path
        // is already pinned by the shots harness, not here.
        inv_ = Inventory{};
        chests_[0].slots[0] = {ItemType::Bread, 2, 0};
        chests_[0].slots[5] = {ItemType::Bread, 3, 0};
        inv_.slots[10]      = {ItemType::Bread, 1, 0};
        held_      = ItemStack{};
        chestIdx_  = 0;
        state_     = GameState::Pause;
        uiMode_    = UiModal::Chest;
        dblClickCell_ = -1; // run start: nothing pending
        check(!dblClickSecond(0, false),
              "the FIRST left click only arms the window");
        containerSlotClick(0, false); // the same first click picks the stack up
        check(held_.type == ItemType::Bread && held_.count == 2 &&
                  chests_[0].slots[0].count == 0,
              "…and still performs its own slotClick (pick-up)");
        // The cell is empty NOW — the gather type was resolved BEFORE the
        // pick-up (Bread), which is exactly what the UI branch passes down.
        check(dblClickSecond(0, false),
              "a second LEFT click on the same cell within the window pairs");
        check(gatherOnCursor(ItemType::Bread) && held_.count == 6,
              "gather sweeps chest cells 0+5 AND the bag's stack onto the cursor");
        check(chests_[0].slots[5].count == 0 && have(inv_, ItemType::Bread) == 0,
              "…leaving the matching slots empty everywhere");
        dblClickCell_ = -1; // what onModalClick does after a SPENT pair
        check(!dblClickSecond(0, false),
              "a spent pair does not chain: the next click re-arms");
        check(!dblClickSecond(0, true),
              "RIGHT clicks never pair (and never re-arm either)");
        check(!dblClickSecond(7, false),
              "a different cell never pairs with the previous click");
        // Cross-screen: a chest cell and a bag slot with the same index are
        // DIFFERENT keys, so a pair can never straddle the two halves.
        dblClickSecond(0, false); // arms chest key 0
        uiMode_ = UiModal::Inventory;
        check(!dblClickSecond(0, false),
              "a bag slot never pairs with a chest cell of the same index");
        uiMode_ = UiModal::Chest; // restore what the arm saw
    }


    // ── 9. Controls page: one reference reachable from BOTH lists ────────
    // The page replaces the scattered footer hints as the complete key list
    // (0/背包, R/睡到天亮 and the mouse's right-click/double-click rules were
    // only in the README), so the contract is: it opens from the menu AND the
    // pause list, any key or a click closes it, M still mutes from inside it,
    // and it never changes the state it was opened over.
    {
        uiMode_ = UiModal::None;
        state_  = GameState::Menu;
        activateMainMenuEntry(MENU_HELP);
        check(uiMode_ == UiModal::Help && state_ == GameState::Menu,
              "menu Controls row opens the page over the menu it came from");
        handleModalKey(K::M); // the ONE key that must survive the any-key exit
        check(uiMode_ == UiModal::Help && audio_.muted(),
              "M mutes FROM the page instead of closing it");
        handleModalKey(K::M);
        handleModalKey(K::Num5);
        check(uiMode_ == UiModal::None && state_ == GameState::Menu,
              "any key closes it, back to the menu (no state change)");

        state_ = GameState::Pause;
        activatePauseEntry(PAUSE_HELP);
        check(uiMode_ == UiModal::Help && state_ == GameState::Pause,
              "pause Controls row opens the same page over the frozen run");
        onModalClick(sf::Mouse::Button::Left, {400, 300});
        check(uiMode_ == UiModal::None && state_ == GameState::Pause,
              "a click anywhere closes it to the pause list it came from");
        uiMode_ = UiModal::None;
        state_  = GameState::Game;
    }


    // ── 10. World map (Tab): a read-only reference that freezes the run ──
    //    Same contract as the craft panel (state → Pause behind it, focus
    //    trap, closes on any key / click) but with NOTHING clickable on it.
    //    It is only ever opened from the LIVE run (Tab lives in the Game
    //    branch), so closing always lands on Game — that asymmetry vs Help
    //    (which returns to whichever list opened it) is pinned here, not
    //    assumed.
    {
        state_  = GameState::Game;
        uiMode_ = UiModal::None;
        onKeyPressed(K::Tab);
        check(uiMode_ == UiModal::Map && state_ == GameState::Pause,
              "Tab opens the map over the FROZEN run (state → Pause)");
        handleModalKey(K::M);
        check(uiMode_ == UiModal::Map && audio_.muted(),
              "M mutes from the map instead of closing it");
        handleModalKey(K::M);
        handleModalKey(K::Tab); // any key: even the one that opened it
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "any key closes it back to the live Game state");

        onKeyPressed(K::Tab);
        check(uiMode_ == UiModal::Map, "reopened for the click test");
        onModalClick(sf::Mouse::Button::Left, {400, 300});
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "a click anywhere closes it too");

        // Focus trap: a key while the map is up must route to the map's
        // any-key CLOSE — never fall past the early-out into the state's own
        // branch (where the Pause list is mouse-only and the key would be a
        // dead no-op, leaving the panel up over a "live" game), and never
        // reach the Game branch's hotbar select.
        onKeyPressed(K::Tab);
        onKeyPressed(K::Num3);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "a key routes through the trap: the map closes, back to Game");
        check(inv_.selected == 0, "...and the hotbar never moved underneath");

        // Same route for Esc: the any-key close, not the pause toggle that
        // sits BESIDE the early-out (bypassing the trap leaves the map up
        // over a toggled state instead of closing it).
        onKeyPressed(K::Tab);
        onKeyPressed(K::Escape);
        check(uiMode_ == UiModal::None && state_ == GameState::Game,
              "Esc reaches the map's any-key close, never the pause toggle");
    }


    // ── 11. Settings screen: both doors, both inputs, and the file ────────
    // A modal over the menu OR the pause list (the state behind it never
    // changes), a SELECTION surface — so keys navigate and stray keys are
    // swallowed, the opposite of the Controls page's any-key contract — and
    // every change is committed immediately, because there is no OK button.
    // The options file is backed up first: a test run must never be able to
    // rewrite a player's real settings (the harness itself runs on factory
    // defaults, so this block is the only thing here that writes).
    {
        const std::filesystem::path optPath = optionsPath();
        std::error_code             ec;
        std::string                 saved;
        const bool hadFile = std::filesystem::exists(optPath, ec);
        if (hadFile) {
            std::ifstream in(optPath);
            std::stringstream ss;
            ss << in.rdbuf();
            saved = ss.str();
        }
        const Options before = opts_;
        const auto clickAt = [&](float vx, float vy) {
            onModalClick(sf::Mouse::Button::Left,
                         window_.mapCoordsToPixel({vx, vy}, baseView_));
        };
        const auto rowY = [](int i) {
            return SET_ROW_Y0 + static_cast<float>(i) * SET_ROW_PITCH + 14.f;
        };

        // Both doors, and neither one moves the state behind it.
        state_  = GameState::Menu;
        uiMode_ = UiModal::None;
        activateMainMenuEntry(MENU_SETTINGS);
        check(uiMode_ == UiModal::Settings && state_ == GameState::Menu,
              "the menu's 设置 row opens the screen over the menu");
        handleModalKey(K::Escape);
        check(uiMode_ == UiModal::None && state_ == GameState::Menu,
              "Esc closes it back to the menu it came from");

        state_  = GameState::Pause;
        uiMode_ = UiModal::None;
        activatePauseEntry(PAUSE_SETTINGS);
        check(uiMode_ == UiModal::Settings && state_ == GameState::Pause,
              "the pause list's 设置 row opens the same screen over the run");

        // Keys: a selection surface, not a page you read past. Up/Down move
        // the fallback cursor (the pointer wins when it is on a row), a
        // stray letter must NOT close it, and hotbar keys must not fall
        // through the focus trap into the run underneath.
        check(setRow_ == 0, "the screen opens on the first row");
        handleModalKey(K::Down);
        check(setRow_ == 1, "Down moves the cursor one row");
        handleModalKey(K::Up);
        handleModalKey(K::Up);
        check(setRow_ == SET_ROWS - 1, "Up wraps to the LAST row");
        handleModalKey(K::Down);
        check(setRow_ == 0, "…and Down wraps back to the first row");
        handleModalKey(K::A);
        check(uiMode_ == UiModal::Settings,
              "a stray letter does NOT close it (unlike the Help page)");
        inv_.selected = 0;
        onKeyPressed(K::Num3);
        check(uiMode_ == UiModal::Settings && inv_.selected == 0,
              "hotbar keys are swallowed by the focus trap, not the run");

        // Row 0 is a fader: Left steps it, and the step reaches AUDIO —
        // measured on the live voice, so a fader that only moved a number
        // would fail here.
        handleModalKey(K::Left);
        check(opts_.master == 95, "Left steps the master fader down by 5");
        if (audio_.available()) {
            audio_.play(Audio::Sfx::Confirm, 1.f);
            const float vol95 = audio_.voiceVolume(Audio::Sfx::Confirm);
            settingsAdjust(0, +1); // 95 → 100
            check(opts_.master == 100, "…and back up to the default");
            audio_.play(Audio::Sfx::Confirm, 1.f);
            const float vol100 = audio_.voiceVolume(Audio::Sfx::Confirm);
            check(vol100 > vol95 && vol100 > 0.f,
                  "the fader reaches the AUDIO (a louder play is louder)");
        }

        // The four toggles, through the same key path a player uses.
        handleModalKey(K::Down);
        handleModalKey(K::Down);
        handleModalKey(K::Down); // → row 3, language
        handleModalKey(K::Right);
        check(lang_ == Lang::EN && opts_.lang == Lang::EN,
              "the language row flips the UI AND its persisted copy");
        handleModalKey(K::Left);
        check(lang_ == Lang::ZH && opts_.lang == Lang::ZH, "…and back");

        handleModalKey(K::Down); // → row 4, screen shake
        handleModalKey(K::Right);
        check(!opts_.shake, "the screen-shake toggle flips off");
        shakeMag_ = shakeDur_ = shakeTime_ = 0.f;
        addShake(SHAKE_HIT_MAG, SHAKE_HIT_TIME);
        check(shakeMag_ == 0.f,
              "…and a shake request is REFUSED while it is off");
        handleModalKey(K::Right);
        addShake(SHAKE_HIT_MAG, SHAKE_HIT_TIME);
        check(shakeMag_ == SHAKE_HIT_MAG,
              "back on: the shake runs again (one gate, not a per-shake edit)");
        shakeMag_ = shakeDur_ = shakeTime_ = 0.f;

        handleModalKey(K::Down); // → row 5, walk-over pickup
        handleModalKey(K::Right);
        check(!opts_.autoPickup, "the walk-over pickup toggle flips off");
        handleModalKey(K::Right);
        check(opts_.autoPickup, "…and back on (the shipped default)");

        handleModalKey(K::Down); // → row 6, chest looting
        handleModalKey(K::Right);
        check(opts_.chestMode == CHEST_MODE_PANEL,
              "chest looting flips to 打开面板 (the transfer screen)");
        handleModalKey(K::Right);
        check(opts_.chestMode == CHEST_MODE_AUTO,
              "…and back to the default 一键全取");

        // Clicks: the row under the pointer IS the action, and it becomes
        // the keyboard cursor. Coordinates go through the view mapping so
        // the test is the same in a scaled or letterboxed window.
        clickAt(100.f, rowY(5));
        check(!opts_.autoPickup && setRow_ == 5,
              "a click flips the row it lands on (and takes the cursor)");
        clickAt(100.f, rowY(5));
        check(opts_.autoPickup, "…a second click flips it back");
        clickAt(400.f, rowY(6));
        check(opts_.chestMode == CHEST_MODE_PANEL,
              "the last row is clickable too (开箱方式)");
        clickAt(400.f, 760.f); // below every row
        check(uiMode_ == UiModal::None && state_ == GameState::Pause,
              "a click on NO row closes the screen (click-away exit)");
        check(opts_.chestMode == CHEST_MODE_PANEL,
              "…and the value it set is still there");

        // Persistence: the screen has no OK button, so the file IS the
        // proof. Leave ONE deliberate non-default first — a check that only
        // ever compared defaults with defaults would pass even if
        // saveOptions() wrote nothing at all.
        state_  = GameState::Pause;
        uiMode_ = UiModal::Settings;
        settingsAdjust(0, -1);
        settingsAdjust(0, -1);
        check(opts_.master == 90, "two steps leave a known non-default");
        const Options onDisk = loadOptions(optPath);
        check(onDisk.master == 90 && onDisk.lang == opts_.lang &&
                  onDisk.shake == opts_.shake &&
                  onDisk.autoPickup == opts_.autoPickup &&
                  onDisk.chestMode == opts_.chestMode,
              "every changed value is already on disk (commit per change)");

        // Put the player's file back EXACTLY as it was — a test run must
        // not be able to rewrite somebody's settings.
        opts_ = before;
        lang_ = opts_.lang;
        applyOptions();
        if (hadFile) {
            std::ofstream out(optPath, std::ios::trunc);
            out << saved;
        } else {
            std::filesystem::remove(optPath, ec);
        }
        uiMode_ = UiModal::None;
        state_  = GameState::Game;
        inv_.selected = 0;
    }

    if (fails == 0)
        std::printf("[debug] PASS (menu-row contract, freeze+trap, 8 actions, "
                    "session-only flag, materials x4, dbl-click gather, "
                    "controls page, world map, trader T barter, "
                    "librarian book trade, settings screen)\n");
    else
        std::printf("[debug] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
