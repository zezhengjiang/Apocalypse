#include "game.hpp"

#include "district.hpp"
#include "save.hpp"
#include "sprite_selftest.hpp"
#include "survival.hpp"
#include "text_cache.hpp"
#include "ui.hpp"

#include <SFML/System/Err.hpp> // sf::err() — item-texture load failures

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

// ── Input: event pump, key routing, modal keys and clicks ──────────────────
// handleEvents() polls SFML events; onKeyPressed() owns every keyboard
// transition (menus, pause, gameplay flags); the save-system modals take
// EVERY key first while open (focus trap). Mouse clicks are wired ONLY to
// the modals — gameplay clicks stay untouched.

// Shorthand for the SFX hook call sites below (Audio::Sfx is a nested enum).
using Sfx = Audio::Sfx;


void Game::handleEvents() {
    // Eat at most one mouse click: it belongs to the activation that just
    // opened a modal (a double-click's second press at the same screen spot),
    // and must not act on the surface that just opened.
    inputLock_ = false;
    while (const auto event = window_.pollEvent()) {
        if (event->is<sf::Event::Closed>()) {
            // SFML has no separate CloseRequested event: Closed IS the close
            // request (the window stays open until close() runs below).
            // Checkpoint a live run first so quitting mid-game loses nothing;
            // Menu/Dead frames are skipped by autoSaveIfInRun().
            //
            // A stack on the cursor (held_) is NOT in any slot yet, so drop it
            // back into the bag / container / floor BEFORE the close checkpoint
            // writes the slot — otherwise it vanishes from the save.
            dropHeld();
            autoSaveIfInRun();
            window_.close();
        }

        // Keep the fixed 800x800 view aspect-correct on resize/fullscreen.
        if (const auto* rs = event->getIf<sf::Event::Resized>())
            fitView({rs->size.x, rs->size.y});

        // APOC_SHOTS runs mute INPUT (not this event loop): resize/close
        // must still work, but a key or click during a screenshot run can
        // only ever be noise from whatever else shares the seat — see
        // Game::inputMuted_ for the measured baseline poisoning this kills.
        if (const auto* kp = event->getIf<sf::Event::KeyPressed>())
            if (!inputMuted_)
                onKeyPressed(kp->code);

        // Mouse: the pointer is the only selection everywhere it matters —
        // main/pause menus, the container and bag screens, the browser and the
        // confirm box. onModalClick() ignores clicks while no modal is up.

        // Eating the activation click: a menu row opens a modal on the PRESS
        // itself, so the second press of a double-click would land on the new
        // surface at the same spot/flip something in it. The first mouse press
        // after an opener runs is therefore swallowed (one press per queue,
        // reset each call above).
        if (const auto* mb = event->getIf<sf::Event::MouseButtonPressed>())
            if (!inputMuted_ && !inputLock_) {
                inputLock_ = true; // this click is consumed by the opener
                onModalClick(mb->button, mb->position);
            }
    }
}


void Game::onKeyPressed(sf::Keyboard::Key key) {
    using K = sf::Keyboard::Key;

    // ── Modals own EVERY key while open (focus trap). It sits above the
    //    Esc→pause toggle, so Esc inside the browser closes the browser and
    //    inside the confirm dialog cancels it — neither can fall through to
    //    the list underneath and flip the game's state. Mute (M) is handled
    //    inside handleModalKey so it keeps working everywhere, like it does
    //    outside. ──
    if (uiMode_ != UiModal::None) {
        handleModalKey(key);
        return;
    }

    // ── Pause toggle (Esc) — also the way back from the death screen ──
    if (key == K::Escape) {
        if (state_ == GameState::Game) {
            state_ = GameState::Pause;
            attackNow_ = false; // a Space in this batch must not survive the pause
        } else if (state_ == GameState::Pause) {
            state_ = GameState::Game;        } else if (state_ == GameState::Dead) {
            state_ = GameState::Menu;
        } else if (state_ == GameState::Won) {
            state_ = GameState::Menu;
        }
        return;
    }

    // ── Mute toggle (M) — works in every state; Escape stays silent ──
    if (key == K::M) {
        audio_.setMuted(!audio_.muted());
        // Mute silences the ambient bed TOO — and unmuting must bring it
        // back. ambience() restarts from 0 after a stop, which is the
        // honest behaviour for "I turned the world back on"; the same-bed
        // no-op rule only applies to the every-frame driver in
        // updateHudTimers, which never runs while the flag was down.
        if (audio_.muted())
            audio_.ambience(Audio::Amb::Count);
        return;
    }

    // Capture the state ONCE and route to exactly one handler (else-if).
    // A Pause->Menu transition on this event must not also be handled as a
    // main-menu key press — the only state CHANGING keys reach here are the
    // any-key ones (Won starts a run, Dead respawns, Esc walks back), and a
    // Menu branch that also ran would re-enter via openBrowser()/startRun()
    // on the same event. Menus themselves are pointer-only: no key activates
    // a row any more, so there is no menuSel_ to double-fire (it went with
    // the keyboard cursor in 9975a80).
    dblClickCell_ = -1; // a key that changes SCREEN ends any pending pair
    const GameState s = state_;

    if (s == GameState::Dead) {
        // The overlay has always said "any key: respawn" while only Esc did
        // anything; now it is true. Esc (handled above) still returns to the
        // menu for a player who has read enough of the epilogue.
        audio_.play(Sfx::Confirm, 1.f);
        startRun();
        return;
    }

    if (s == GameState::Won) {
        // ANY key starts another run ("press any key"); Esc (handled above)
        // returns to the menu instead.
        audio_.play(Sfx::Confirm, 1.f); // new run counts as an activation
        startRun();
    } else if (s == GameState::Pause) {
        // Pause list is MOUSE-ONLY now: the row under the pointer is the
        // selection, and a click runs it (onModalClick). Only Esc, handled
        // above, stays on the keyboard.
    } else if (s == GameState::Menu) {
        // Main menu is MOUSE-ONLY: hover highlights, a click activates
        // (activateMainMenuEntry). The visible-row maths lives in
        // mainMenuRowAt, so a hidden row can never be hit.
    } else if (s == GameState::Game) {
        // ── Inventory: hotbar select 1..9, use with E ──
        // Hotbar keys sit AFTER the else-if chain so a Menu→Game transition
        // on this same event can't also fire (same trap as the pause bug
        // noted above). A Pause state never reaches here: Escape returns
        // before this block and Pause's other keys are swallowed earlier.
        if (key == K::Num0) {
            // The bag. Focus-trapped like every other modal: opening freezes
            // the run, and the same key closes it again (see handleModalKey).
            uiMode_   = UiModal::Inventory;
            state_    = GameState::Pause;
            dblClickCell_ = -1; // fresh key: the next pair starts on-screen
            invCursor_ = inv_.selected; // start on the slot you were using
            audio_.play(Sfx::MenuMove, 1.f);
            return;
        }
        if (key >= K::Num1 && key <= K::Num9) {
            inv_.selected = static_cast<int>(key) - static_cast<int>(K::Num1);
        } else if (key == K::Space) {
            // One swing per press (KeyPressed never auto-repeats here);
            // the cooldown gate lives in updateGame so this stays a flag.
            attackNow_ = true;
        } else if (key == K::F1) {
            // Task 6: the debug panel, AVAILABLE ONLY in a debug session
            // (the row that set debugMode_ is the only way in). state flips
            // to Pause inside — same freeze contract as the craft panel.
            if (debugMode_) {
                openDebugModal();
                audio_.play(Sfx::MenuMove, 1.f);
            }
            // not a debug session: F1 is not in the controls list either
            // (the menu prints "F1 debug" only while debugMode_)
        } else if (key == K::C) {
            // Step D: the craft panel. state flips to Pause inside, so this
            // is the freeze point — same as opening the save browser from
            // the pause list, just one keystroke closer to the action.
            openCraftModal();
            audio_.play(Sfx::MenuMove, 1.f);
        } else if (key == K::Tab) {
            // The world map: where you are in the 25×25-room world, which
            // districts are Safe/Hazard, where the buildings are. Read-only
            // and it FREEZES the run exactly like the craft panel (you can
            // be killed while reading a map otherwise). Any key closes.
            openMapModal();
            audio_.play(Sfx::MenuMove, 1.f);
        } else if (key == K::R) {
            // Sleep through the night in a Safe district, or in a HOME /
            // CLINIC interior (canRest gates it; the HUD hint appears only
            // where it works).
            restUntilDawn();
        } else if (key == K::E) {
            // Indoors: E on the exit mat walks you back out. It sits ABOVE
            // the containers so the way home is never ambiguous.
            if (inBuilding_ >= 0 && onExitMat()) {
                exitBuilding();
                return;
            }
            if (pickupIdx_ >= 0) {
                // Standing on loot: the polled pickup in updateGame owns E
                // this frame — don't also burn the held item.
            } else if (chestIdx_ >= 0) {
                // A container under the player: OPEN it. Priority above the
                // held item (using a medkit by accident while reaching for a
                // chest would be the worst possible verb), below loot/NPC so
                // the fast interactions never change meaning.
                //
                // …unless 开箱方式 says 一键全取 (the DEFAULT): then E IS the
                // looting — one press, everything that fits, one toast, no
                // panel. 打开面板 keeps the Minecraft transfer screen, so the
                // setting picks between two live behaviours, not between a
                // feature and its absence.
                if (opts_.chestMode == CHEST_MODE_AUTO) {
                    const int got = takeAllFromChest();
                    const std::vector<Chest>& l = activeChests();
                    const bool boxLeft =
                        chestIdx_ >= 0 &&
                        chestIdx_ < static_cast<int>(l.size()) &&
                        !l[static_cast<std::size_t>(chestIdx_)].empty();
                    if (got > 0) {
                        char buf[64];
                        std::snprintf(buf, sizeof buf,
                                      lang_ == Lang::ZH ? "拿走了 %d 件"
                                                        : "Took %d items",
                                      got);
                        toast_      = buf;
                        toastTimer_ = 1.6f;
                        audio_.play(Sfx::Pickup, 1.f);
                    } else {
                        // Say WHICH failure: an empty box and a full bag are
                        // opposite problems with opposite fixes.
                        toast_ =
                            boxLeft ? (lang_ == Lang::ZH ? "背包已满"
                                                         : "Inventory full")
                                    : (lang_ == Lang::ZH ? "箱子已经空了"
                                                         : "The box is empty");
                        toastTimer_ = 1.2f;
                        audio_.play(Sfx::Fail, 1.f);
                    }
                    return;
                }
                uiMode_   = UiModal::Chest;
                state_    = GameState::Pause;
                dblClickCell_ = -1; // fresh key: pairs never cross screens
                audio_.play(Sfx::Confirm, 1.f);
            } else if (workbenchNear_) {
                // A workshop bench under the player: E repairs the selected
                // weapon. Above the held-item fallback because a refusal at
                // the bench must never turn into eating a medkit by accident.
                useWorkbench();
                return;
            } else if (shopNear_) {
                // A shop counter under the player: E barters. Same rule as
                // the bench — a refusal is still an answer, never a reason
                // to fall through and eat the selected item.
                useShopCounter();
                return;
            } else if (salvageNear_) {
                // A warehouse press: E scraps the selected weapon. Same
                // "refusal still consumes the keypress" rule as the other
                // stations.
                useSalvagePress();
                return;
            } else if (vigilNear_) {
                // A chapel altar: E keeps a vigil (meters for health). Same
                // rule again — a refusal is an answer, not a fall-through.
                useChapelVigil();
                return;
            } else if (triageNear_) {
                // A clinic cot: E treats a bleeding wound for meters. The
                // clinic's second verb, same refusal rule as the others.
                useClinicTriage();
                return;
            } else if (buildingIdx_ >= 0) {
                // A door under the player: step inside. Below the fast verbs
                // (loot, containers, survivors) for the same reason they rank
                // above each other — the deliberate action goes last.
                enterBuilding(buildingIdx_);
                return;
            } else if (talkNpcIdx_ >= 0) {
                // Standing on a survivor: TALK (the body lives in
                // startTalk() so the screenshot hook can knock on the same
                // door). Below loot/containers for the same reason they
                // rank above each other — the deliberate action goes last.
                startTalk();
            } else if (inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS &&
                       itemPlaceable(inv_.slots[inv_.selected].type)) {
                // A placeable in hand: E sets it down (outdoors). Below the
                // world verbs because looting/entering/talking are all more
                // specific targets than "the floor at my feet".
                placeTrap();
                return;
            } else if (inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS &&
                       itemThrowable(inv_.slots[inv_.selected].type)) {
                // A Throwable in hand: E throws it the way you FACE
                // (outdoors). Same rank as the placeable — the floor verb —
                // because both spend a crafted tool on where you are
                // standing. The TYPE picks the verb: the molotov bursts
                // where it lands, the rattle rings and turns the room.
                if (inv_.slots[inv_.selected].type == ItemType::Rattle)
                    throwRattle();
                else
                    throwMolotov();
                return;
            } else if (useSelected(inv_, survival_)) {
                audio_.play(Sfx::Use, 1.f); // consumable actually applied
                const ItemDef& d = itemDef(inv_.slots[inv_.selected].type);
                const char* nm = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
                toast_ = (lang_ == Lang::ZH
                              ? std::string("使用 ") + nm
                              : std::string("Used ") + nm);
                toastTimer_ = 1.6f;
            } else {
                audio_.play(Sfx::Fail, 1.f); // nothing usable in this slot
                // Split the message by WHY (task 6): a craftable-only item
                // (materials/weapons) gets actionable advice — the failure
                // the debug panel exists to fix — while consumables-at-full
                // keep the classic line.
                const ItemDef& d = itemDef(inv_.slots[inv_.selected].type);
                const bool craftInput =
                    d.category == ItemCategory::Material ||
                    d.category == ItemCategory::Weapon;
                toast_ = lang_ == Lang::ZH
                    ? (craftInput ? "无法使用 — 可在 C 制作"
                                  : "无法使用")
                    : (craftInput ? "Can't use it - craft with C"
                                  : "Can't use that");
                toastTimer_ = 1.2f;
            }
        }
    }
}
