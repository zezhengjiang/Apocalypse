#include "game.hpp"

#include "story.hpp"   // opening narration pages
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

// ── Menus, save-slot browser, confirm dialog, autosave badge ───────────────
// renderMenu() draws the main menu + modal toast; the browser builds its
// localized row views ONCE on open (disk I/O happens only there, not per
// frame); the autosave badge rides here too — it is UI chrome, drawn in the
// HUD phase straight to the window on BOTH render paths.

// Shorthand for the SFX hook call sites below (Audio::Sfx is a nested enum).
using Sfx = Audio::Sfx;


void Game::renderMenu(float dt) {
    // Menus never run updateGame, so a toast raised INSIDE a modal (the
    // load-failure path) would hang forever: tick it here instead.
    if (uiMode_ != UiModal::None && toastTimer_ > 0.f)
        toastTimer_ = std::max(0.f, toastTimer_ - dt);

    // No world on the menu → no world sounds. The ambient bed belongs to
    // the run (it is driven by updateHudTimers in Game); a death → menu
    // would otherwise leave the night crickets chirping over the title
    // forever. ambience(Count) is a no-op when nothing plays.
    audio_.ambience(Audio::Amb::Count);

    // The 读取存档 row exists only while a slot does (never a greyed row —
    // it is hidden), so a cursor left on it by death/new-game (which clears
    // the store) clamps to 开始游戏 before anything is drawn or navigated.
    const bool has = anySaves();
    // (No clamp needed for the debug row: it is UNCONDITIONAL — always
    // drawn, always reachable, so a cursor can never sit on blank pixels.)

    // The row prints unconditionally; debugMode_ gates ONLY the F1 footer
    // hint — a key that does nothing must not be advertised.
    drawMainMenu(window_, uiFont_, uiFontOk_, lang_, has, debugMode_,
                 modalHover());
    // Opening narration sits ON TOP of the menu (that is why it is a modal
    // over Menu rather than a new GameState: the world behind it keeps
    // drawing, nothing has to be initialized before the run exists).
    if (uiMode_ == UiModal::Story)
        drawStoryPage(window_, uiFont_, uiFontOk_, lang_, storyPage_);
    if (uiMode_ == UiModal::Help)
        drawHelpPanel(window_, uiFont_, uiFontOk_, lang_, debugMode_);
    if (uiMode_ == UiModal::Settings)
        drawSettings(window_, uiFont_, uiFontOk_, lang_, opts_, modalHover(),
                     setRow_);
    if (uiMode_ == UiModal::Browser)
        drawLoadBrowser(window_, uiFont_, uiFontOk_, lang_, browser_,
                        browserSel_, modalHover());
    if (uiMode_ != UiModal::None && toastTimer_ > 0.f)
        drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
}

// ── Save-slot browser ───────────────────────────────────────────────────
// Opens over whichever state asked for it (main menu or pause), builds the
// localized row views ONCE, then logs the evidence line. Everything that
// touches the disk happens here — not per frame.

// Box-average downscale. sf::Image::resize() is NEAREST, which turns a
// 960×579 screenshot into blocky mush at the 96 px row size; averaging the
// source region each destination pixel covers keeps it readable. Raw
// getPixelsPtr() reads (no per-pixel bounds checks) — this runs once per
// slot at open.
// static: used ONLY inside this TU (one call site below) — internal linkage
// states that intent and silences -Wmissing-declarations (external linkage
// with no prior declaration was an ODR/undefined-ref trap waiting for a
// second TU to spell it differently).
static sf::Image boxDownscale(const sf::Image& src, unsigned maxEdge) {
    const sf::Vector2u sz = src.getSize();
    if (sz.x == 0 || sz.y == 0 ||
        (sz.x <= maxEdge && sz.y <= maxEdge))
        return src;
    const unsigned dw = std::max(1u, static_cast<unsigned>(
        (static_cast<std::uint64_t>(sz.x) * maxEdge) / std::max(sz.x, sz.y)));
    const unsigned dh = std::max(1u, static_cast<unsigned>(
        (static_cast<std::uint64_t>(sz.y) * maxEdge) / std::max(sz.x, sz.y)));
    const std::uint8_t* sp = src.getPixelsPtr(); // RGBA8, row-major
    std::vector<std::uint8_t> px(static_cast<std::size_t>(dw) * dh * 4);
    for (unsigned y = 0; y < dh; ++y) {
        const unsigned sy0 = static_cast<unsigned>(
            (static_cast<std::uint64_t>(y) * sz.y) / dh);
        const unsigned sy1 = std::max(
            sy0 + 1u, static_cast<unsigned>(
                          (static_cast<std::uint64_t>(y + 1) * sz.y) / dh));
        for (unsigned x = 0; x < dw; ++x) {
            const unsigned sx0 = static_cast<unsigned>(
                (static_cast<std::uint64_t>(x) * sz.x) / dw);
            const unsigned sx1 = std::max(
                sx0 + 1u, static_cast<unsigned>(
                              (static_cast<std::uint64_t>(x + 1) * sz.x) / dw));
            unsigned r = 0, g = 0, b = 0, a = 0, n = 0;
            for (unsigned yy = sy0; yy < sy1; ++yy) {
                const std::size_t row = static_cast<std::size_t>(yy) * sz.x;
                for (unsigned xx = sx0; xx < sx1; ++xx) {
                    const std::size_t i = (row + xx) * 4;
                    r += sp[i]; g += sp[i + 1]; b += sp[i + 2]; a += sp[i + 3];
                    ++n;
                }
            }
            const std::size_t o = (static_cast<std::size_t>(y) * dw + x) * 4;
            px[o]     = static_cast<std::uint8_t>(r / n);
            px[o + 1] = static_cast<std::uint8_t>(g / n);
            px[o + 2] = static_cast<std::uint8_t>(b / n);
            px[o + 3] = static_cast<std::uint8_t>(a / n);
        }
    }
    return sf::Image({dw, dh}, px.data());
}

void Game::openBrowser() {
    // Eat the activation click's twin: a double-click's second press arrives
    // in this same event queue and must not land on the browser that just
    // opened (see Game::handleEvents' inputLock_).
    inputLock_ = true;
    uiFromPause_ = (state_ != GameState::Menu);
    uiMode_      = UiModal::Browser;
    browser_.clear();

    const std::vector<SaveMeta> metas = listSaves(); // newest first, read-only
    browser_.reserve(metas.size());
    int thumbs = 0;
    for (const SaveMeta& m : metas) {
        BrowserSlot b;
        b.slotPath  = m.slotPath;
        b.tag       = m.district;
        b.day       = m.day;
        b.timeOfDay = m.timeOfDay;
        b.health    = m.health;
        b.hunger    = m.hunger;
        b.epoch     = m.epoch;

        // Location: SaveMeta::district is only the district TAG, which 8 of
        // the 25 districts share — the NAME needs the saved position, so the
        // slot is parsed once here (parse-only saveRead, ZERO mutation —
        // exactly the derivation slots::list() itself used) and named via
        // districtAtRoom(). Falls back to the tag label if it ever fails.
        SaveState st;
        if (saveRead(m.slotPath, st)) {
            const District& d = districtAtRoom(
                static_cast<int>(st.playerY / ROOM_PX),
                static_cast<int>(st.playerX / ROOM_PX));
            b.district = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
            b.tag      = d.tag;
        }

        // Screenshot: downscaled ONCE to ≤ BR_THUMB_MAX px, so 8 rows plus
        // the preview stay a few MB instead of tens. No PNG / failed load
        // ⇒ thumbOk stays false and the UI draws its placeholder panel.
        if (!m.pngPath.empty()) {
            sf::Image img;
            if (img.loadFromFile(m.pngPath)) {
                const sf::Image small = boxDownscale(img, BR_THUMB_MAX);
                if (b.thumb.loadFromImage(small)) {
                    b.thumb.setSmooth(true); // minified in both boxes
                    b.thumbOk = true;
                    ++thumbs;
                }
            }
        }
        browser_.push_back(std::move(b));
    }
    browserSel_ = 0; // newest slot is row 0
    std::cout << "[ui] load-browser open: " << browser_.size() << " slot(s), "
              << thumbs << " thumbnail(s), from "
              << (uiFromPause_ ? "pause" : "menu") << std::endl;
}

void Game::closeBrowser() {
    uiMode_ = UiModal::None;
    dblClickCell_ = -1; // session-UI reset, same as every other screen close
    browser_.clear();
    browser_.shrink_to_fit(); // every thumbnail texture is freed here —
                              // nothing is cached while the browser is closed
}

sf::Vector2f Game::logicalMouse() const {
    // Letterboxed 800×800 view → the cursor in the same space the UI draws
    // in (baseView_ is what window_ holds in every state).
    return window_.mapPixelToCoords(sf::Mouse::getPosition(window_), baseView_);
}

int Game::modalHover() const {
    // Screenshot runs read NO pointer: the highlighted row IS a mouse read
    // (measured: two APOC_UI=debug shots with the cursor parked differently
    // differed across 37k px of panel rows — that was the pointer, not a
    // keyboard state). inputMuted_ gates the click already; this is its read
    // twin, so a shot with the pointer parked frames the SAME row-free UI a
    // frozen shot should, and two captures of the same state are identical.
    if (inputMuted_)
        return -1;
    const sf::Vector2f p = logicalMouse();
    // No modal open: the main menu and the pause list are clickable too, so
    // hover works there as well — and there is exactly ONE highlight: the
    // yellow row under the pointer (the second, keyboard-driven highlight was
    // removed with the keyboard cursor in 9975a80).
    if (uiMode_ == UiModal::None) {
        if (state_ == GameState::Menu)
            return mainMenuRowAt(p.y, anySaves());
        if (state_ == GameState::Pause)
            return pauseRowAt(p.y);
        return -1;
    }
    if (uiMode_ == UiModal::Browser) {
        const int r = browserRowAt(p.x, p.y);
        if (r < 0 || r >= static_cast<int>(browser_.size()))
            return -1;
        return r;
    }
    if (uiMode_ == UiModal::Craft) {
        // Screen-row + THE SAME window the drawer used → absolute visible
        // index (hit-testing and pixels share panelRowFirst, so a hovered
        // line is always the recipe drawn there — the >CL_ROWS mismatch).
        const int r = craftRowAt(p.x, p.y);
        const int n = recipeVisibleCount(inv_);
        if (r < 0)
            return -1;
        const int abs = panelRowFirst(craftSel_, n) + r;
        return abs < n ? abs : -1;
    }
    if (uiMode_ == UiModal::Chest)
        return containerCellAt(p.x, p.y); // 0..71 or -1
    if (uiMode_ == UiModal::Inventory)
        return invCellAt(p.x, p.y);       // bag slot index or -1
    if (uiMode_ == UiModal::Debug) {
        // Same window → absolute rule as craft: hover is the DRAW's row.
        const int r = craftRowAt(p.x, p.y);
        if (r < 0 || r >= DEBUG_UI_COUNT)
            return -1;
        const int abs = panelRowFirst(debugSel_, DEBUG_UI_COUNT) + r;
        return abs < DEBUG_UI_COUNT ? abs : -1;
    }
    if (uiMode_ == UiModal::Settings)
        return settingsRowAt(p.y); // 0..SET_ROWS-1 or -1 (outside the rows)
    if (uiMode_ == UiModal::Help)
        return -1; // no rows: the page has nothing to highlight or click
    return confirmButtonAt(p.x, p.y);
}

void Game::loadBrowserSlot() {
    if (browser_.empty())
        return;
    const int i = std::clamp(browserSel_, 0,
                             static_cast<int>(browser_.size()) - 1);
    const std::filesystem::path path = browser_[i].slotPath; // copy: used below
    if (loadSlot(path)) {
        audio_.play(Sfx::Confirm, 1.f);
        closeBrowser(); // applySaveState already put us in GameState::Game
        std::cout << "[ui] load-browser loaded: "
                  << path.filename().string()
                  << " -> Game" << std::endl;
        toast_      = lang_ == Lang::ZH ? "已读取" : "Loaded";
        toastTimer_ = 1.6f;
    } else {
        // listSaves() already dropped every corrupt slot, so this is the
        // rare "vanished between open and Enter" path: keep the browser up
        // and say why instead of dumping the player back to the menu.
        audio_.play(Sfx::Fail, 1.f);
        toast_      = lang_ == Lang::ZH ? "存档无法读取" : "Can't load";
        toastTimer_ = 1.8f;
    }
}

void Game::activateConfirm() {
    audio_.play(Sfx::Confirm, 1.f);
    uiMode_ = UiModal::None;
    // Deliberate and unchanged: PAUSE_MAIN_MENU never saved, and this
    // dialog only WARNS — 确认 still writes nothing (the periodic autosave
    // and the window-close checkpoint remain the data-loss policy).
    state_   = GameState::Menu;
}

void Game::cancelConfirm() {
    audio_.play(Sfx::MenuMove, 1.f);
    uiMode_ = UiModal::None;
}

// ── Menu activations (mouse-driven) ───────────────────────────────────
// Extracted from the old Enter branches so the ONE copy of each action can be
// called by a click. Selection itself is now a mouse thing: the cursor row is
// the highlighted row (see modalHover), there is no keyboard cursor to keep
// in sync, so nothing can activate a row that is not the one under the mouse.
void Game::activateMainMenuEntry(int id) {
    using K = sf::Keyboard::Key;
    (void)sizeof(K);
    audio_.play(Sfx::Confirm, 1.f); // load/new/language/exit alike
    if (id == MENU_LOAD) {
        // The row only exists while anySaves(), but re-check: the store can
        // be emptied between frames (death / new run).
        if (anySaves())
            openBrowser(); // modal — click picks the SLOT
    } else if (id == MENU_NEW_RUN) {
        // The story is the DOOR to a new run, not a cutscene bolted on: the
        // run starts when the last page is dismissed (or when Esc skips).
        inputLock_ = true; // see Game::handleEvents' double-click guard
        storyPage_ = 0;
        uiMode_    = UiModal::Story;
    } else if (id == MENU_LANGUAGE) {
        lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        opts_.lang = lang_; // the language row persists like every setting
        commitOptions();
    } else if (id == MENU_DEBUG) {
        // Starts a run WITH the panel already up (the session flag arms F1).
        debugMode_ = true;
        startRun();
        openDebugModal();
    } else if (id == MENU_HELP) {
        // Reference page OVER the menu: nothing to initialize and nothing to
        // tear down, so the menu behind it keeps its hover state untouched.
        uiMode_ = UiModal::Help;
    } else if (id == MENU_SETTINGS) {
        // Same layering as Help — a modal over the menu, no state change —
        // but a selection surface, so it takes a keyboard cursor with it.
        setRow_ = 0;
        uiMode_ = UiModal::Settings;
    } else {
        window_.close();
    }
}

void Game::activatePauseEntry(int id) {
    audio_.play(Sfx::Confirm, 1.f); // every pause entry is an activation
    if (id == PAUSE_LANGUAGE) {
        lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        opts_.lang = lang_; // same persistence contract as the menu row
        commitOptions();
    } else if (id == PAUSE_CONTINUE)
        state_ = GameState::Game;
    else if (id == PAUSE_SAVE) {
        // Save ONLY — STAY in Pause (exiting is Main Menu's job and that
        // entry deliberately does not save; the periodic autosave +
        // window-close checkpoint cover data loss instead).
        writeNewSlot();
        toast_      = lang_ == Lang::ZH ? "已保存" : "Saved";
        toastTimer_ = 1.6f;
    } else if (id == PAUSE_LOAD) {
        if (anySaves())
            openBrowser();
    } else if (id == PAUSE_HELP) {
        // The same page the main menu opens; state_ stays Pause underneath.
        uiMode_ = UiModal::Help;
    } else if (id == PAUSE_SETTINGS) {
        // Same contract as Help: a modal over the frozen run, Esc/click-away
        // returns to THIS list. state_ stays Pause, so nothing resumes.
        setRow_ = 0;
        uiMode_ = UiModal::Settings;
    } else { // Main Menu → return-to-title confirm (no save here)
        inputLock_ = true; // see Game::handleEvents' double-click guard
        uiMode_      = UiModal::Confirm;
        uiFromPause_ = true;
    }
}

// ── Settings: one row, one action ─────────────────────────────────────────
// The ONLY place a setting changes. Both input paths land here (Left/Right/
// Enter from the keyboard, a click from the pointer side), every branch ends
// in commitOptions() — the faders reach Audio::setVolumes immediately (which
// re-volumes the bed already playing, so the move is heard at once) and the
// file is rewritten, so there is no OK button to forget and a crash between
// two clicks loses nothing.
void Game::settingsAdjust(int row, int dir) {
    if (row == 0 || row == 1 || row == 2) {
        int& f = (row == 0) ? opts_.master : (row == 1) ? opts_.sfx : opts_.amb;
        f = std::clamp(f + (dir < 0 ? -5 : 5), 0, 100);
    } else if (row == 3) {
        lang_     = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        opts_.lang = lang_; // the menu's own language row persists identically
    } else if (row == 4) {
        opts_.shake = !opts_.shake;
    } else if (row == 5) {
        opts_.autoPickup = !opts_.autoPickup;
    } else if (row == 6) {
        // Two states, so `dir` only picks the direction of the wrap — a
        // toggle either way, but the same function serves both keys.
        opts_.chestMode =
            (opts_.chestMode == CHEST_MODE_AUTO) ? CHEST_MODE_PANEL
                                                 : CHEST_MODE_AUTO;
    } else {
        return; // stale cursor (SET_ROWS shrank): do nothing, never crash
    }
    commitOptions();
    audio_.play(Sfx::Confirm, 1.f);
}

// ── Modal keys: ONLY the ways out ─────────────────────────────────────
// Standing on a survivor: TALK. Priority in game_input's E chain is
// deliberate — loot is the fast verb, conversation is the deliberate one,
// and using an item by accident mid-sentence would burn a medkit for
// nothing. state_ = Pause freezes the run so the world cannot act while
// the box is up (same contract as the craft panel). Extracted from that
// chain so the APOC_UI=dialogue screenshot presses the SAME door.
void Game::startTalk() {
    if (talkNpcIdx_ < 0 || talkNpcIdx_ >= static_cast<int>(npcs_.size()))
        return;
    uiMode_ = UiModal::Dialogue;
    state_  = GameState::Pause;
    npcs_[static_cast<std::size_t>(talkNpcIdx_)].talked = true;
    audio_.play(Sfx::Confirm, 1.f);
}

// Every list in this game is now mouse-driven (the pointer row IS the
// selection), so a modal's key handler is down to Esc — plus the "press any
// key" contracts of the narration and of dialogue, where a key is not a
// selection but a "yes, continue".
void Game::handleModalKey(sf::Keyboard::Key key) {
    using K = sf::Keyboard::Key;

    // Mute keeps working inside a modal, exactly as it does outside.
    if (key == K::M) {
        audio_.setMuted(!audio_.muted());
        return;
    }

    // ── World map: ANY key closes it (the Help/any-key contract — a
    //    reference screen can never trap the player). M was consumed above,
    //    so muting still works from it. ──
    if (uiMode_ == UiModal::Map) {
        uiMode_ = UiModal::None;
        state_  = GameState::Game;
        audio_.play(Sfx::MenuMove, 1.f);
        return;
    }

    // ── Settings: a real selection surface, so keys NAVIGATE it instead of
    //    closing it — the opposite of Help's any-key contract (Help is a
    //    page you read, this is a list you operate). Esc is the way out;
    //    Up/Down move the fallback cursor (the pointer still wins when it is
    //    on a row), Left/Right and Enter change that row. M was consumed
    //    above, so muting still works from here. ──
    if (uiMode_ == UiModal::Settings) {
        if (key == K::Escape) {
            uiMode_ = UiModal::None;
            audio_.play(Sfx::MenuMove, 1.f);
        } else if (key == K::Up) {
            setRow_ = (setRow_ + SET_ROWS - 1) % SET_ROWS;
            audio_.play(Sfx::MenuMove, 1.f);
        } else if (key == K::Down) {
            setRow_ = (setRow_ + 1) % SET_ROWS;
            audio_.play(Sfx::MenuMove, 1.f);
        } else if (key == K::Left) {
            settingsAdjust(setRow_, -1);
        } else if (key == K::Right || key == K::Enter || key == K::Space) {
            settingsAdjust(setRow_, 1);
        }
        return; // every other key is inert while the screen is up
    }

    // ── Help: ANY key closes it (the same any-key contract as the narration
    //    — that is why it can never trap the player). M was already consumed
    //    above, so muting still works from this page. ──
    if (uiMode_ == UiModal::Help) {
        uiMode_ = UiModal::None;
        audio_.play(Sfx::MenuMove, 1.f);
        return;
    }

    // ── Opening narration: ANY key turns the page; on the last page the same
    //    any-key starts the run. Esc still skips the whole thing. ──
    if (uiMode_ == UiModal::Story) {
        if (key == K::Escape) {
            closeStory(true); // skip → run begins now
            return;
        }
        if (storyPage_ >= introPageCount() - 1) {
            closeStory(true);
        } else {
            storyPage_ = storyAdvance(storyPage_, introPageCount());
            audio_.play(Sfx::MenuMove, 1.f);
        }
        return;
    }

    // ── Bag: Esc / 0 close. Clicks do the moving (see onModalClick). ──
    if (uiMode_ == UiModal::Inventory) {
        if (key == K::Escape || key == K::Num0) {
            dropHeld(); // never lose the carried stack to a keypress
            uiMode_ = UiModal::None;
            dblClickCell_ = -1; // forget the pending pair: next open is fresh
            state_  = GameState::Game;
            audio_.play(Sfx::MenuMove, 1.f);
        }
        return; // every other key is inert while the bag is open
    }

    // ── Container screen: Esc closes; clicks move stacks (MC semantics). ──
    if (uiMode_ == UiModal::Chest) {
        if (key == K::Escape)
            closeChestPanel();
        return;
    }

    // ── Dialogue: ANY key advances; the last line's any-key ENDS it. Esc
    //    closes at any time. Both exits reset the cursor (closeDialogue).
    //    EXCEPTION: T on a dealer TRADES — it is the offer row's own key,
    //    so it must not also advance the line (one press, one action) and
    //    never ends the conversation (you can barter on the last page).
    //    On anyone else T is just a key: the any-key contract holds.
    if (uiMode_ == UiModal::Dialogue) {
        if (key == K::Escape) {
            closeDialogue();
            return;
        }
        if (talkNpcIdx_ < 0 || talkNpcIdx_ >= static_cast<int>(npcs_.size())) {
            closeDialogue(); // stale target: never a dead end
            return;
        }
        NPC& n = npcs_[talkNpcIdx_];
        // T is the gold row's OWN key: valid only where dialogueBarterText
        // painted a row (trader's materials-out, librarian's book-out — the
        // SAME offers the formatter reads, so paint and press can't drift).
        // On anyone else T is just a key: the any-key contract holds.
        if (key == K::T &&
            (npcTradeOffer(n).valid || librarianTradeOffer(n).valid)) {
            useNpcTrade(); // receipt toast, same line, box stays up
            return;
        }
        const int count = npcDialogue(n.id).lineCount;
        if (count <= 0 || n.line >= count - 1) {
            closeDialogue(); // last line: the survivor is done
        } else {
            ++n.line;
            n.talked = true;
            audio_.play(Sfx::MenuMove, 1.f);
        }
        return;
    }

    if (uiMode_ == UiModal::Debug) {
        if (key == K::Escape || key == K::F1)
            closeDebugModal();
        return;
    }
    if (uiMode_ == UiModal::Craft) {
        if (key == K::Escape)
            closeCraftModal();
        return;
    }
    if (uiMode_ == UiModal::Browser) {
        if (key == K::Escape) {
            audio_.play(Sfx::MenuMove, 1.f);
            closeBrowser();
        }
        return;
    }
    if (key == K::Escape)
        cancelConfirm();
}

void Game::onModalClick(sf::Mouse::Button button, sf::Vector2i pos) {
    if ((button != sf::Mouse::Button::Left &&
         button != sf::Mouse::Button::Right) ||
        inputMuted_)
        return; // plain gameplay clicks are untouched
    const bool right = (button == sf::Mouse::Button::Right);
    const sf::Vector2f p = window_.mapPixelToCoords(pos, baseView_);

    // ── No modal: menu / pause rows act on a single click ──
    // There is no keyboard cursor any more, so the row under the pointer is
    // the only candidate — one click, one action, nothing to pre-select.
    if (uiMode_ == UiModal::None) {
        if (state_ == GameState::Menu) {
            const int row = mainMenuRowAt(p.y, anySaves());
            if (row >= 0)
                activateMainMenuEntry(row);
        } else if (state_ == GameState::Pause) {
            const int row = pauseRowAt(p.y);
            if (row >= 0)
                activatePauseEntry(row);
        }
        return;
    }

    // ── Container screen: Minecraft semantics. Left takes/places the whole
    //    stack, right takes half / places one; the carried stack follows the
    //    cursor and survives moving between the two halves. A second left
    //    click on the SAME cell within DBL_CLICK_MAX_SEC gathers that item's
    //    scattered stacks (both halves) onto the cursor instead (MC's
    //    double-click).
    //
    //    The TYPE is read BEFORE this click's slotClick, because that first
    //    click picks the stack up and empties the cell — resolving it after
    //    would see an empty slot and the second click would gather nothing.
    //    Same reason a resolve-after would break the swap case (clicking an
    //    already-carrying cursor onto Water makes Water the cell's content;
    //    gathering `type` from AFTER would then pick Water's peers while the
    //    player double-clicked on Bread).
    if (uiMode_ == UiModal::Chest) {
        const int cell = containerCellAt(p.x, p.y);
        if (cell >= 0) {
            std::vector<Chest>& list = activeChests();
            const bool chestLive = chestIdx_ >= 0 &&
                chestIdx_ < static_cast<int>(list.size());
            // By VALUE: the chest half may resolve to ItemStack{} below, and
            // a ternary over an lvalue + a prvalue yields a prvalue — binding
            // it by reference would alias a temporary. A copy is also the
            // honest semantic: this is the cell's content AT ENTRY, which is
            // exactly what the type resolution must see (slotClick runs after).
            const ItemStack pre =
                (cell < CT_SLOTS)
                    ? (chestLive
                           ? list[static_cast<std::size_t>(chestIdx_)].slots
                                 [static_cast<std::size_t>(cell)]
                           : ItemStack{})
                    : inv_.slots[static_cast<std::size_t>(
                          bagSlotForCell(cell))];
            // pre.count > 0 ⇒ gather THAT item. pre empty ⇒ the cell held
            // nothing (we are past the first pick-up of a pair), so fall back
            // to what the cursor now carries: same item, gathered to a full
            // stack. Empty cell AND empty cursor ⇒ nothing to gather; the
            // pairing below still runs and just falls through to a no-op.
            const ItemType t = pre.count > 0 ? pre.type : held_.type;
            const bool heldNonEmpty = held_.count > 0;
            if (dblClickSecond(cell, right)) {
                if ((pre.count > 0 || heldNonEmpty) && gatherOnCursor(t)) {
                    audio_.play(Sfx::MenuMove, 1.f);
                    dblClickCell_ = -1; // spent: a triple-click is two singles
                    return;
                }
                dblClickCell_ = -1; // paired but nothing to move: don't linger
                return;
            }
            containerSlotClick(cell, right);
        } else {
            dropHeld(); // a click outside the grids drops what you carry
        }
        return;
    }

    // ── Bag: the same drag model over the 36 slots, gather included ──
    if (uiMode_ == UiModal::Inventory) {
        const int slot = invCellAt(p.x, p.y);
        if (slot >= 0) {
            const ItemStack pre = inv_.slots[static_cast<std::size_t>(slot)];
            const ItemType t = pre.count > 0 ? pre.type : held_.type;
            const bool heldNonEmpty = held_.count > 0;
            if (dblClickSecond(slot, right)) {
                if ((pre.count > 0 || heldNonEmpty) && gatherOnCursor(t)) {
                    audio_.play(Sfx::MenuMove, 1.f);
                    dblClickCell_ = -1;
                    return;
                }
                dblClickCell_ = -1;
                return;
            }
            bagSlotClick(slot, right);
        }
        return;
    }

    // ── Map: a click anywhere is "close" (mirrors the any-key contract). ──
    if (uiMode_ == UiModal::Map) {
        uiMode_ = UiModal::None;
        state_  = GameState::Game;
        audio_.play(Sfx::MenuMove, 1.f);
        return;
    }

    // ── Settings: the clicked row IS the action, and it also becomes the
    //    keyboard cursor (so a keypress continues from where the mouse is).
    //    A click on NO row = back — the click-away exit every reference
    //    surface here has, minus the rows themselves. ──
    if (uiMode_ == UiModal::Settings) {
        const int r = settingsRowAt(p.y);
        if (r < 0) {
            uiMode_ = UiModal::None;
            audio_.play(Sfx::MenuMove, 1.f);
            return;
        }
        setRow_ = r;
        if (r <= 2) { // a fader: the track sets, the rest of the row nudges
            int& f =
                (r == 0) ? opts_.master : (r == 1) ? opts_.sfx : opts_.amb;
            if (p.x >= SET_TRACK_X0 && p.x <= SET_TRACK_X1) {
                const float t =
                    (p.x - SET_TRACK_X0) / (SET_TRACK_X1 - SET_TRACK_X0);
                f = std::clamp(static_cast<int>(std::lround(t * 100.f)), 0,
                               100);
            } else {
                // Off the track but inside the row (the label side): nudge
                // toward the click instead of doing nothing, so the whole
                // row is live — the same ±5 the Left/Right keys step.
                const float kx =
                    SET_TRACK_X0 +
                    (SET_TRACK_X1 - SET_TRACK_X0) *
                        (static_cast<float>(f) / 100.f);
                f = std::clamp(f + (p.x < kx ? -5 : 5), 0, 100);
            }
            commitOptions(); // applied to Audio and written out, right here
            audio_.play(Sfx::Confirm, 1.f);
            return;
        }
        settingsAdjust(r, 1); // the four toggles: one click, one flip
        return;
    }

    // ── Help: a click anywhere is "back" (mirrors the any-key contract). ──
    if (uiMode_ == UiModal::Help) {
        uiMode_ = UiModal::None;
        audio_.play(Sfx::MenuMove, 1.f);
        return;
    }

    // ── Story / dialogue: a click is "continue" (same as any key) ──
    if (uiMode_ == UiModal::Story || uiMode_ == UiModal::Dialogue) {
        handleModalKey(sf::Keyboard::Key::Enter);
        return;
    }

    // ── One-click lists: the clicked row IS the action ──
    if (uiMode_ == UiModal::Debug) {
        const int r = craftRowAt(p.x, p.y);
        if (r < 0)
            return;
        const int abs = panelRowFirst(debugSel_, DEBUG_UI_COUNT) + r;
        if (abs < DEBUG_UI_COUNT) {
            debugSel_ = abs;
            debugAction(abs);
        }
        return;
    }
    if (uiMode_ == UiModal::Craft) {
        const int r = craftRowAt(p.x, p.y);
        const int n = recipeVisibleCount(inv_);
        if (r < 0)
            return;
        const int abs = panelRowFirst(craftSel_, n) + r;
        if (abs < n) {
            craftSel_ = abs;
            craftSelected(abs);
        }
        return;
    }
    if (uiMode_ == UiModal::Confirm) {
        const int b = confirmButtonAt(p.x, p.y);
        if (b < 0)
            return;
        if (b == 0)
            activateConfirm();
        else
            cancelConfirm();
        return;
    }
    // Browser
    const int r = browserRowAt(p.x, p.y);
    if (r < 0 || r >= static_cast<int>(browser_.size()))
        return;
    browserSel_ = r;
    loadBrowserSlot();
}

// ── Autosave badge ──────────────────────────────────────────────────────
// Bottom-left, raised ONLY by the periodic autosave: an open ring (the
// gap is what makes the spin visible) turning around a red "A" that stays
// upright — the letter is the message, the ring is the motion. Drawn in
// the HUD phase, straight to the window, so the postfx and APOC_NO_SHADER
// paths show byte-identical badges (it is UI, not world).
void Game::drawAutosaveBadge() {
    if (badgeTimer_ <= 0.f)
        return; // one compare on every frame that has no badge
    if (state_ != GameState::Game && state_ != GameState::Pause)
        return; // same gating as the autosave itself: never in menus/death
    // badgeTimer_ is ticked in updateGame (so it freezes while paused);
    // fxTime_ only drives the ring's rotation, which keeps turning.

    const float inA  = std::min(1.f, (BADGE_LIFE - badgeTimer_) / BADGE_FADE_IN);
    const float outA = std::min(1.f, badgeTimer_ / BADGE_FADE_OUT);
    const auto  A    = [&](sf::Color c) {
        c.a = static_cast<std::uint8_t>(
            std::clamp(255.f * std::min(inA, outA), 0.f, 255.f));
        return c;
    };

    // Backing disc: keeps the mark legible over any floor colour.
    sf::CircleShape disc(BADGE_R + 7.f);
    disc.setOrigin({BADGE_R + 7.f, BADGE_R + 7.f});
    disc.setPosition({BADGE_CX, BADGE_CY});
    disc.setFillColor(A(sf::Color(0, 0, 0, 145)));
    window_.draw(disc);

    // The ring: an annulus sector built as a triangle strip, rotated by
    // fxTime_ (the render clock) so it keeps turning while paused too.
    constexpr int kSeg = 40;
    const float start = fxTime_ * BADGE_SPIN_DPS;
    const float r0 = BADGE_R - BADGE_W * 0.5f;
    const float r1 = BADGE_R + BADGE_W * 0.5f;
    const sf::Color ringCol = A(sf::Color(240, 200, 80));
    sf::VertexArray ring(sf::PrimitiveType::TriangleStrip,
                         static_cast<std::size_t>((kSeg + 1) * 2));
    for (int i = 0; i <= kSeg; ++i) {
        const float deg = start + BADGE_ARC_DEG *
                                     (static_cast<float>(i) / kSeg);
        const float rad = deg * 3.14159265f / 180.f;
        const float cs  = std::cos(rad), sn = std::sin(rad);
        const std::size_t vi = static_cast<std::size_t>(2 * i);
        ring[vi].position     = {BADGE_CX + cs * r0, BADGE_CY + sn * r0};
        ring[vi].color        = ringCol;
        ring[vi + 1].position = {BADGE_CX + cs * r1, BADGE_CY + sn * r1};
        ring[vi + 1].color    = ringCol;
    }
    window_.draw(ring);

    if (uiFontOk_) {
        // The A stays UPRIGHT (legibility beats a spinning letter).
        CachedText ct = cachedText(uiFont_, std::string_view("A"),
                                   static_cast<unsigned>(BADGE_TEXT));
        ct.text.setFillColor(A(sf::Color(226, 64, 48)));
        placeText(ct, BADGE_CX - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
                  BADGE_CY - ct.bounds.size.y * 0.5f - ct.bounds.position.y);
        window_.draw(ct.text);

        const char* cap = lang_ == Lang::ZH ? "已自动保存" : "Autosaved";
        CachedText lt = cachedText(uiFont_, std::string_view(cap), 14);
        lt.text.setFillColor(A(sf::Color(215, 215, 225)));
        placeText(lt, BADGE_CX + BADGE_R + 12.f - lt.bounds.position.x,
                  BADGE_CY - lt.bounds.size.y * 0.5f - lt.bounds.position.y);
        window_.draw(lt.text);
    }
}
