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
    while (const auto event = window_.pollEvent()) {
        if (event->is<sf::Event::Closed>()) {
            // SFML has no separate CloseRequested event: Closed IS the close
            // request (the window stays open until close() runs below).
            // Checkpoint a live run first so quitting mid-game loses nothing;
            // Menu/Dead frames are skipped by autoSaveIfInRun().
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

        // Mouse: wired ONLY for the save-system modals — there were no
        // clickable surfaces anywhere before this batch, and onModalClick()
        // is a no-op whenever uiMode_ is None, so gameplay and the existing
        // menus keep behaving exactly as before.
        if (const auto* mb = event->getIf<sf::Event::MouseButtonPressed>())
            if (!inputMuted_)
                onModalClick(mb->button, mb->position);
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
            pauseSel_ = PAUSE_CONTINUE; // default on Continue
            attackNow_ = false; // a Space in this batch must not survive the pause
        } else if (state_ == GameState::Pause) {
            state_ = GameState::Game;
        } else if (state_ == GameState::Dead) {
            state_ = GameState::Menu;
            menuSel_ = MENU_LOAD; // first entry — clamped in renderMenu if none
        } else if (state_ == GameState::Won) {
            state_ = GameState::Menu;
            menuSel_ = MENU_NEW_RUN; // another run — same greeting door
        }
        return;
    }

    // ── Mute toggle (M) — works in every state; Escape stays silent ──
    if (key == K::M) {
        audio_.setMuted(!audio_.muted());
        return;
    }

    // Capture the state ONCE and route to exactly one handler (else-if).
    // A Pause→Menu transition on this event must not also be handled as a
    // main-menu key press — it would instantly re-enter the game via
    // menuSel_==MENU_LOAD (the browser) or MENU_NEW_RUN (startRun).
    const GameState s = state_;

    if (s == GameState::Won) {
        // Enter/Space = start another run; Esc (handled above) = menu.
        if (key == K::Enter || key == K::Space) {
            audio_.play(Sfx::Confirm); // new run counts as an activation
            startRun();
        }
    } else if (s == GameState::Pause) {
        // Pause entries — see PAUSE_* in ui.hpp: 0=language, 1=continue,
        // 2=save, 3=load, 4=main menu (pauseSel_ defaults to Continue).
        if (key == K::Up || key == K::W) {
            pauseSel_ = (pauseSel_ + PAUSE_COUNT - 1) % PAUSE_COUNT;
            audio_.play(Sfx::MenuMove); // navigation only, not language flips
        } else if (key == K::Down || key == K::S) {
            pauseSel_ = (pauseSel_ + 1) % PAUSE_COUNT;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Left || key == K::Right || key == K::A || key == K::D) {
            if (pauseSel_ == PAUSE_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        }
        else if (key == K::Enter || key == K::Space) {
            audio_.play(Sfx::Confirm); // every pause entry is an activation
            if (pauseSel_ == PAUSE_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
            else if (pauseSel_ == PAUSE_CONTINUE)
                state_ = GameState::Game;
            else if (pauseSel_ == PAUSE_SAVE) {
                // Save ONLY — STAY in Pause (保存并退出 was split: exiting is
                // Main Menu's job and that entry deliberately does not save;
                // the periodic autosave + window-close checkpoint cover data
                // loss instead). Toast ticks in updateGame, so it's frozen
                // visible for as long as the player stays paused. Writes a
                // NEW rolling slot (auto/manual saves are equal citizens).
                writeNewSlot();
                toast_ = lang_ == Lang::ZH ? "已保存" : "Saved";
                toastTimer_ = 1.6f;
            }
            else if (pauseSel_ == PAUSE_LOAD) {
                // Disabled (greyed) without any save slot → no-op, exactly
                // the way the main-menu 读取存档 entry stays quiet when the
                // store is empty. With saves: open the slot browser (a modal
                // over THIS pause list — Esc returns to it with the cursor
                // untouched, Enter/click on a row loads that slot).
                if (anySaves())
                    openBrowser();
            }
            else { // "Main Menu" → return-to-title confirm (no save here)
                // PAUSE_MAIN_MENU still never writes a slot: the dialog only
                // WARNS. Opening it instead of jumping straight to the menu
                // is what makes the unsaved-progress policy visible.
                uiMode_      = UiModal::Confirm;
                uiFromPause_ = true;
                confirmSel_  = 0; // 确认 is the default (Enter accepts)
            }
        }
    } else if (s == GameState::Menu) {
        // Main-menu entries — see MENU_* in ui.hpp: 0=load (HIDDEN without
        // a save, never greyed), 1=new run, 2=language, 3=debug (HIDDEN
        // unless debugMode_), 4=exit. Navigation
        // runs over the VISIBLE set via stepMainMenuEntry(), so the hidden
        // 读取存档 row can never be selected (and a cursor left on it clamps
        // in renderMenu before anything is drawn).
        const bool has = anySaves();
        if (key == K::Up || key == K::W) {
            menuSel_ = stepMainMenuEntry(menuSel_, -1, has);
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S) {
            menuSel_ = stepMainMenuEntry(menuSel_, +1, has);
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Left || key == K::Right || key == K::A || key == K::D) {
            if (menuSel_ == MENU_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        }
        else if (key == K::Enter || key == K::Space) {
            audio_.play(Sfx::Confirm); // load/new/language/exit alike
            if (menuSel_ == MENU_LOAD) {
                // The row only exists while anySaves(), but re-check: the
                // store can be emptied between frames (death / new run).
                if (anySaves())
                    openBrowser(); // modal — Enter/click picks the SLOT
            }
            else if (menuSel_ == MENU_NEW_RUN) {
                // The story is the DOOR to a new run, not a cutscene bolted
                // on: the run starts when the last page is dismissed (or when
                // Esc skips), so a returning player never has to sit through
                // it twice. APOC_AUTOSTART and the harnesses call startRun()
                // directly and are unaffected.
                storyPage_ = 0;
                uiMode_    = UiModal::Story;
            }
            else if (menuSel_ == MENU_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
            else if (menuSel_ == MENU_DEBUG) {
                // Task 6: the debug entry starts a run WITH the panel
                // already up — spec's "select it, then adjust time/resources
                // in game". debugMode_ flags the SESSION: from now on F1
                // re-opens the panel (the row itself always exists — an
                // entry may not depend on the flag only it can set).
                debugMode_ = true;
                startRun();
                openDebugModal();
            }
            else
                window_.close();
        }
    } else if (s == GameState::Game) {
        // ── Inventory: hotbar select 1..9, use with E ──
        // Hotbar keys sit AFTER the else-if chain so a Menu→Game transition
        // on this same event can't also fire (same trap as the pause bug
        // noted above). A Pause state never reaches here: Escape returns
        // before this block and Pause's other keys are swallowed earlier.
        if (key == K::Num0) {
            // The bag. Focus-trapped like every other modal: opening freezes
            // the run, and the same key closes it again (see handleModalKey).
            uiMode_    = UiModal::Inventory;
            state_     = GameState::Pause;
            invCursor_ = inv_.selected; // start on the slot you were using
            audio_.play(Sfx::MenuMove);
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
                audio_.play(Sfx::MenuMove);
            }
            // not a debug session: F1 is not in the controls list either
            // (the menu prints "F1 debug" only while debugMode_)
        } else if (key == K::C) {
            // Step D: the craft panel. state flips to Pause inside, so this
            // is the freeze point — same as opening the save browser from
            // the pause list, just one keystroke closer to the action.
            openCraftModal();
            audio_.play(Sfx::MenuMove);
        } else if (key == K::E) {
            if (pickupIdx_ >= 0) {
                // Standing on loot: the polled pickup in updateGame owns E
                // this frame — don't also burn the held item.
            } else if (chestIdx_ >= 0) {
                // A container under the player: OPEN it. Priority above the
                // held item (using a medkit by accident while reaching for a
                // chest would be the worst possible verb), below loot/NPC so
                // the fast interactions never change meaning.
                uiMode_   = UiModal::Chest;
                state_    = GameState::Pause;
                chestSel_ = 0; // cursor starts on the first stack
                audio_.play(Sfx::Confirm);
            } else if (talkNpcIdx_ >= 0) {
                // Standing on a survivor: TALK. Priority is deliberate —
                // loot is the fast verb, conversation is the deliberate one,
                // and using an item by accident mid-sentence would burn a
                // medkit for nothing. state_ = Pause freezes the run so the
                // world cannot act while the box is up (same contract as the
                // craft panel).
                uiMode_ = UiModal::Dialogue;
                state_  = GameState::Pause;
                if (talkNpcIdx_ < static_cast<int>(npcs_.size()))
                    npcs_[talkNpcIdx_].talked = true;
                audio_.play(Sfx::Confirm);
            } else if (useSelected(inv_, survival_)) {
                audio_.play(Sfx::Use); // consumable actually applied
                const ItemDef& d = itemDef(inv_.slots[inv_.selected].type);
                const char* nm = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
                toast_ = (lang_ == Lang::ZH
                              ? std::string("使用 ") + nm
                              : std::string("Used ") + nm);
                toastTimer_ = 1.6f;
            } else {
                audio_.play(Sfx::Fail); // nothing usable in this slot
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
