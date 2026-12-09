// ── Craft + debug panel LIFECYLES (Game side; split from game_ui.cpp) ──────
// ui_craft.cpp draws these panels, game_ui.cpp ROUTES their keys/clicks, and
// this TU owns what happens BETWEEN: open/close/execute. Same batch split as
// the draw side — game_ui.cpp had crossed the ~600-line ceiling once debugAction
// landed. Members declared in game.hpp, bodies moved VERBATIM (pixels/keys
// untouched; draw input and hover already gate on inputMuted_ for shots).

#include "game.hpp"

#include "items.hpp"   // ItemType / Inventory helpers (stock action)
#include "save.hpp"    // SaveState-independent run fields (none serialized)
#include "survival.hpp"// MC_* meters the fill rows write
#include "ui.hpp"      // DEBUG_UI_COUNT / CL_* geometry the panel rows use

#include <string>

using Sfx = Audio::Sfx; // audio_.play shorthand, same alias as game_ui.cpp

// ── Craft panel lifecycle (step D) ─────────────────────────────────────────
// Opens ONLY from the live run (state → Pause freezes the world behind the
// panel — same pattern as the browser over the pause list, so a zombie can't
// bite you while you're reading a recipe). Esc returns to Game; closing via
// craftSelected's own success keeps the panel OPEN (batch crafting is a
// single visit — you craft, the list re-filters, you craft again) and only
// Esc/empty selection ever returns to the field.
void Game::openCraftModal() {
    inputLock_ = true; // see Game::handleEvents' double-click guard
    if (uiMode_ != UiModal::None)
        return; // focus trap: one modal at a time
    state_   = GameState::Pause;
    uiMode_  = UiModal::Craft;
    craftSel_ = 0; // first craftable row
    dblClickCell_ = -1; // pairs belong to the bag/chest only — never cross
}

// ── World map (Tab): a reference screen, not a game state ─────────────────
// Same freeze contract as every other modal (state → Pause behind it, one
// modal at a time, any key or click closes — see handleModalKey/onModalClick).
// No cursor to reset: nothing on the map is clickable, it is read-only.
void Game::openMapModal() {
    inputLock_ = true;
    if (uiMode_ != UiModal::None)
        return; // focus trap: one modal at a time
    state_  = GameState::Pause;
    uiMode_ = UiModal::Map;
}

// ── Story modal (the door to a new run) ────────────────────────────────
// Opened from the menu's New Game row. Closing it IS starting the run:
// `startRun` is the only exit, whether the player read all pages or skipped
// with Esc — so the story can never leave the game in a half-entered state
// (menu with the narration gone but no run started).
// ── Container cells: Minecraft semantics ────────────────────────────────
// A click picks up / places / merges / swaps ONE stack, and the stack being
// carried lives on the cursor (held_) so it can be dropped anywhere in either
// half. The panel does NOT close when the chest empties: the player is
// mid-gesture and may be about to put something in.

// ── The OTHER half of 开箱方式: 一键全取 (the default) ─────────────────────
// E on a container with the setting at its default loots the box in ONE
// press — no panel, no per-stack gesture. This is not a shortcut past the
// transfer screen: it IS the shipped behaviour, and the screen is what
// 打开面板 selects (both are one setting, see options.hpp). The rules are
// the panel's own, minus the cursor: items move one at a time through
// Inventory::add (so a partial stack merges and a weapon keeps its own
// durability), whatever does NOT fit stays in the box — a full bag leaves
// the container partly looted exactly like a manual transfer would — and an
// emptied interior box marks the building cleared, the same bookkeeping the
// panel's exit does.
// Returns the ITEMS moved (0 = the box was empty or the bag was full).
int Game::takeAllFromChest() {
    std::vector<Chest>& list = activeChests();
    if (chestIdx_ < 0 || chestIdx_ >= static_cast<int>(list.size()))
        return 0;
    Chest& ch = list[static_cast<std::size_t>(chestIdx_)];
    int moved = 0;
    for (ItemStack& st : ch.slots) {
        while (st.count > 0) {
            if (!inv_.add(st.type, st.durability))
                break; // bag full: this stack (and the rest) stays put
            --st.count;
            ++moved;
        }
        if (st.count == 0)
            st = ItemStack{}; // tidy: the slot reads empty to the world
    }
    if (moved > 0)
        refreshBuildingCleared(); // the SAME mark closeChestPanel() makes
    return moved;
}

void Game::containerSlotClick(int cell, bool rightButton) {
    std::vector<Chest>& list = activeChests();
    if (chestIdx_ < 0 || chestIdx_ >= static_cast<int>(list.size()))
        return;
    if (cell < 0 || cell >= 2 * CT_SLOTS)
        return;
    Chest& ch = list[static_cast<std::size_t>(chestIdx_)];
    ItemStack& slot = (cell < CT_SLOTS)
                          ? ch.slots[static_cast<std::size_t>(cell)]
                          : inv_.slots[static_cast<std::size_t>(
                                bagSlotForCell(cell))];
    const ItemStack before = slot;
    const ItemStack heldBefore = held_;
    slotClick(slot, held_, rightButton);
    if (slot == before && held_ == heldBefore)
        return; // nothing moved: no sound, no toast
    audio_.play(Sfx::MenuMove, 1.f);
}

// The bag screen: the same gesture, with the whole 36-slot bag as the board.
void Game::bagSlotClick(int slot, bool rightButton) {
    if (slot < 0 || slot >= INV_SLOTS)
        return;
    ItemStack& st = inv_.slots[static_cast<std::size_t>(slot)];
    const ItemStack before = st;
    const ItemStack heldBefore = held_;
    slotClick(st, held_, rightButton);
    if (st == before && held_ == heldBefore)
        return;
    audio_.play(Sfx::MenuMove, 1.f);
}

// ── Double-click gather (MC: "grabs up to a full stack") ──────────────────
// A second LEFT click on the SAME cell within DBL_CLICK_MAX_SEC spends the
// pair and gathers the clicked item's scattered stacks onto the cursor
// instead of running a second slotClick. RIGHT clicks and clicks on a
// different cell re-arm the window (MC pairs per slot, not per screen).
//
// `cell` is the screen-native index the caller just resolved: 0..71 for the
// container (bag half and chest half are DISTINCT cells there, so a bag cell
// and a chest cell at the same index cannot pair), 0..35 for the bag. It is
// keyed by uiMode_ — this is called from inside the branch that already
// matched the screen, so there is no ambiguity to pass down.
//
// Session UI: never saved — save.hpp's omit list keeps the loader
// re-deriving a reopen from scratch, and this is nothing but transient.
// The clock is a member (not the loop's) so a self-test can pair two calls
// that happen microseconds apart; the WINDOW is the only thing that matters,
// not where the time came from.
bool Game::dblClickSecond(int cell, bool rightButton) {
    if (rightButton || cell < 0)
        return false; // only LEFT-click pairs, and only ON a slot
    const int key = (uiMode_ == UiModal::Chest) ? cell : DBL_KEY_BAG + cell;
    const sf::Time now = dblClickClock_.getElapsedTime();
    const bool paired =
        dblClickCell_ == key &&
        (now - dblClickAt_).asSeconds() <= DBL_CLICK_MAX_SEC;
    dblClickCell_ = key; // ALWAYS re-arm: the next click pairs with THIS one
    dblClickAt_   = now; // (a third click becomes pair-two of a new pair)
    return paired;
}

bool Game::gatherOnCursor(ItemType type) {
    // Both halves of an open container are ONE screen (MC gathers across the
    // whole inventory), so the chest path sweeps bag + chest, the bag path
    // only the bag.
    bool moved = false;
    moved = gatherSameType(inv_, 0, INV_SLOTS, type, held_) || moved;
    if (uiMode_ == UiModal::Chest) {
        std::vector<Chest>& list = activeChests();
        if (chestIdx_ >= 0 && chestIdx_ < static_cast<int>(list.size()))
            moved = gatherSameType(list[static_cast<std::size_t>(chestIdx_)],
                                   0, CHEST_SLOTS, type, held_) || moved;
    }
    return moved;
}

// Closing a screen with something on the cursor must not delete it: the stack
// goes back where it fits, else into the container, else onto the floor as a
// real (pickable) ground item. Never into the void.
void Game::dropHeld() {
    if (held_.count <= 0) {
        held_ = ItemStack{};
        return;
    }
    ItemStack back = held_;
    held_ = ItemStack{};
    if (invMoveIn(inv_, back) && back.count == 0)
        return;
    if (chestIdx_ >= 0 && chestIdx_ < static_cast<int>(activeChests().size()) &&
        chestMoveIn(activeChests()[static_cast<std::size_t>(chestIdx_)], back) &&
        back.count == 0)
        return;
    if (back.count > 0) {
        // Ground items are single-type entries; the remainder is pushed out
        // one by one so nothing silently disappears.
        for (int i = 0; i < back.count; ++i) {
            groundItems_.push_back({back.type, player_.x,
                                    player_.y + sprites_.drawHeight() * 0.5f,
                                    i == 0 ? back.durability
                                           : itemDef(back.type).durability});
        }
        toast_      = lang_ == Lang::ZH ? "已丢在地上" : "Dropped on the floor";
        toastTimer_ = 1.4f;
    }
}

// ── Chest panel exit ───────────────────────────────────────────────────
// One place for the three ways out (Esc, Enter on an empty chest, and the
// last stack leaving), so the cursor reset can never be forgotten on one of
// them.
void Game::closeChestPanel() {
    dropHeld(); // a stack on the cursor goes back / onto the floor, never void
    refreshBuildingCleared(); // emptied interior chests mark the building done
    uiMode_   = UiModal::None;
    dblClickCell_ = -1; // forget the pending pair: next open starts fresh
    state_    = GameState::Game;
}

// ── NPC dialogue exit ──────────────────────────────────────────────────
// Both exits (Esc, and Enter on the last line) land here. Resetting the
// cursor is part of the contract: lines advance LINEARLY and the last one
// ENDS the conversation, so leaving `line` on the last page would make every
// later chat open on "press Enter to end" and say nothing.
void Game::closeDialogue() {
    if (talkNpcIdx_ >= 0 && talkNpcIdx_ < static_cast<int>(npcs_.size()))
        npcs_[talkNpcIdx_].line = 0;
    uiMode_ = UiModal::None;
    state_  = GameState::Game;
    audio_.play(Sfx::MenuMove, 1.f);
}

void Game::closeStory(bool startRunNow) {
    storyPage_ = 0;              // next time starts at page 1
    uiMode_    = UiModal::None;
    if (startRunNow)
        startRun();
}

void Game::closeCraftModal() {
    audio_.play(Sfx::MenuMove, 1.f);
    uiMode_  = UiModal::None;
    dblClickCell_ = -1; // a stale pair must not survive the close
    state_   = GameState::Game; // back to the field, exactly where we froze
}

void Game::craftSelected(int nth) {
    const int idx = recipeVisibleNth(inv_, nth);
    if (idx < 0)
        return; // stale row (materials spent) — panel re-filters next frame
    const Recipe& r = recipeAt(idx);
    if (craftRecipe(inv_, r)) {
        audio_.play(Sfx::Confirm, 1.f);
        const ItemDef& od = itemDef(r.out);
        const char* nm = lang_ == Lang::ZH ? od.nameZh : od.nameEn;
        toast_ = (lang_ == Lang::ZH
                      ? std::string("已制作 ") + nm
                      : std::string("Crafted ") + nm);
        toastTimer_ = CRAFT_TOAST_SEC;
        // HAND-OFF (task 4): the cursor lands on the fresh output, so a
        // crafted torch is SELECTED the instant it exists — in hand, ready
        // for tonight (and for its first burn tick), instead of hunting it
        // in slots 5..9. For every other output the cursor simply parks on
        // the new item: harmless, and the same rule in both cases.
        for (int i = 0; i < HOTBAR_SLOTS; ++i)
            if (inv_.slots[i].count > 0 && inv_.slots[i].type == r.out) {
                inv_.selected = i;
                break;
            }
        // STAY open: craftSel_ clamps against the re-filtered list in the
        // key handler, so a re-craft of the same row (now missing) steps to
        // the next one instead of dead-air. The panel is the batch's unit.
        const int avail = recipeVisibleCount(inv_);
        if (craftSel_ >= avail)
            craftSel_ = avail > 0 ? avail - 1 : 0;
        if (avail == 0)
            closeCraftModal(); // nothing left to make — the point is reached
        return;
    }
    // Both failure reasons get their OWN bilingual line (spec: never a
    // silent refusal). canCraftRecipe re-reads the inventory AFTER the
    // failed attempt — inputs are untouched by design, so this is faithful.
    audio_.play(Sfx::Fail, 1.f);
    const bool full = canCraftRecipe(inv_, r); // materials OK ⇒ the bar is full
    toast_ = full ? (lang_ == Lang::ZH ? "背包已满" : "Inventory full")
                  : (lang_ == Lang::ZH ? "材料不足" : "Need more materials");
    toastTimer_ = 1.4f;
}

// ── Debug panel lifecycle (task 6) ─────────────────────────────────────────
// Opens ONLY from the live run (state → Pause, the craft/browser contract);
// F1 or Esc closes back to Game. debugAction NEVER closes (fire repeatedly)
// and only writes fields the save already carries — no format rides on it.
void Game::openDebugModal() {
    inputLock_ = true; // see Game::handleEvents' double-click guard
    if (uiMode_ != UiModal::None)
        return; // focus trap: one modal at a time
    state_    = GameState::Pause;
    uiMode_   = UiModal::Debug;
    debugSel_ = 0;
    dblClickCell_ = -1; // pairs belong to the bag/chest only — never cross
}

void Game::closeDebugModal() {
    audio_.play(Sfx::MenuMove, 1.f);
    uiMode_  = UiModal::None;
    dblClickCell_ = -1; // session-UI reset, same as every other screen close
    state_   = GameState::Game; // back to the field where we froze
}

void Game::debugAction(int row) {
    // Row order IS drawDebugPanel's label table — one source, listed here
    // (the switch is the only execution path; the panel never branches).
    audio_.play(Sfx::Confirm, 1.f);
    const bool zh = (lang_ == Lang::ZH);
    // `msg` starts EMPTY on purpose: every case (and only a case) writes
    // it, so the tail below cannot flash a stale/default toast for a row
    // that did nothing.
    const char* msg = nullptr;
    switch (row) {
    case 0: // Time −1 h (wraps; days_ deliberately UNTOUCHED — a debug step
            // is not a day skip, same contract as APOC_TOD, so the counter
            // and every day-keyed rule stay exactly as the player left them.
            timeOfDay_ -= 1.f / 24.f;
            if (timeOfDay_ < 0.f)
                timeOfDay_ += 1.f;
        msg = zh ? "时间 −1 小时" : "Time -1 h";
        break;
    case 1: timeOfDay_ += 1.f / 24.f;
            if (timeOfDay_ >= 1.f)
                timeOfDay_ -= 1.f;
        msg = zh ? "时间 +1 小时" : "Time +1 h";
        break;
    case 2: timeOfDay_ = 0.f;   // midnight: night systems engage immediately
        msg = zh ? "已跳到午夜" : "Jumped to midnight";
        break;
    case 3: timeOfDay_ = 0.5f;  // noon: full day, dark = 0
        msg = zh ? "已跳到正午" : "Jumped to noon";
        break;
    case 4: survival_.health = MC_HP_MAX;
        msg = zh ? "生命已回满" : "Health full";
        break;
    case 5: survival_.hunger.level = MC_FOOD_MAX;
            survival_.hunger.saturation = MC_FOOD_MAX;
            survival_.hunger.exhaustion = 0.f;
        msg = zh ? "饥饿已回满" : "Hunger full";
        break;
    case 6: survival_.thirst.level = MC_FOOD_MAX;
            survival_.thirst.saturation = MC_FOOD_MAX;
            survival_.thirst.exhaustion = 0.f;
        msg = zh ? "口渴已回满" : "Thirst full";
        break;
    case 7: { // ×4 of every material — Inventory::add is best-effort (a full
              // or 9-stack bag keeps what it has; no partials), BUT the
              // toast must not LIE: count what landed and say the truth when
              // it was nothing (the harness caught the happy-path-only
              // version: fill-the-bag → all adds refused → "已补给" still
              // flashed). Repeated fires top up stacks the bag can take.
        static constexpr ItemType kMats[5] = {
            ItemType::Cloth, ItemType::Plank, ItemType::MetalParts,
            ItemType::Alcohol, ItemType::Herb};
        int landed = 0;
        for (ItemType t : kMats)
            for (int k = 0; k < 4; ++k)
                if (inv_.add(t, -1))
                    ++landed;
        if (landed == 0) {
            msg = zh ? "背包已满" : "Inventory full";
            break;
        }
        msg = zh ? "材料已补给 ×4" : "Stocked materials ×4";
        break;
    }
    default:
        return; // out of range: no toast, no state change (harness pins it)
    }
    toast_      = msg; // every case above wrote it; no default can reach here
    toastTimer_ = 1.6f;
}
