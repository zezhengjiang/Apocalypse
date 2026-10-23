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

    // The 读取存档 row exists only while a slot does (never a greyed row —
    // it is hidden), so a cursor left on it by death/new-game (which clears
    // the store) clamps to 开始游戏 before anything is drawn or navigated.
    const bool has = anySaves();
    if (!has && menuSel_ == MENU_LOAD)
        menuSel_ = MENU_NEW_RUN;
    // (No clamp needed for the debug row: it is UNCONDITIONAL — always
    // drawn, always reachable, so a cursor can never sit on blank pixels.)

    // The row prints unconditionally; debugMode_ gates ONLY the F1 footer
    // hint — a key that does nothing must not be advertised.
    drawMainMenu(window_, uiFont_, uiFontOk_, lang_, menuSel_, has,
                 debugMode_, modalHover());
    // Opening narration sits ON TOP of the menu (that is why it is a modal
    // over Menu rather than a new GameState: the world behind it keeps
    // drawing, nothing has to be initialized before the run exists).
    if (uiMode_ == UiModal::Story)
        drawStoryPage(window_, uiFont_, uiFontOk_, lang_, storyPage_);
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
    // differed across 37k px of panel rows — the keyboard-leak family again).
    // inputMuted_ gates the click already; this is its read twin, so a shot
    // frames the KEYBOARD state (cursor row), which is reproducible.
    if (inputMuted_)
        return -1;
    const sf::Vector2f p = logicalMouse();
    // No modal open: the main menu and the pause list are clickable too, so
    // hover works there as well (drawn as a dim-gold row, distinct from the
    // yellow keyboard selection).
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
    return confirmButtonAt(p.x, p.y);
}

void Game::loadBrowserSlot() {
    if (browser_.empty())
        return;
    const int i = std::clamp(browserSel_, 0,
                             static_cast<int>(browser_.size()) - 1);
    const std::string path = browser_[i].slotPath; // copy: closed below
    if (loadSlot(path)) {
        audio_.play(Sfx::Confirm);
        closeBrowser(); // applySaveState already put us in GameState::Game
        std::cout << "[ui] load-browser loaded: "
                  << std::filesystem::path(path).filename().string()
                  << " -> Game" << std::endl;
        toast_      = lang_ == Lang::ZH ? "已读取" : "Loaded";
        toastTimer_ = 1.6f;
    } else {
        // listSaves() already dropped every corrupt slot, so this is the
        // rare "vanished between open and Enter" path: keep the browser up
        // and say why instead of dumping the player back to the menu.
        audio_.play(Sfx::Fail);
        toast_      = lang_ == Lang::ZH ? "存档无法读取" : "Can't load";
        toastTimer_ = 1.8f;
    }
}

void Game::activateConfirm() {
    audio_.play(Sfx::Confirm);
    uiMode_ = UiModal::None;
    // Deliberate and unchanged: PAUSE_MAIN_MENU never saved, and this
    // dialog only WARNS — 确认 still writes nothing (the periodic autosave
    // and the window-close checkpoint remain the data-loss policy).
    state_   = GameState::Menu;
    menuSel_ = MENU_LOAD; // first entry; renderMenu clamps if no saves
}

void Game::cancelConfirm() {
    audio_.play(Sfx::MenuMove);
    uiMode_ = UiModal::None; // pauseSel_ untouched → cursor stays put
}

void Game::handleModalKey(sf::Keyboard::Key key) {
    using K = sf::Keyboard::Key;

    // Mute keeps working inside a modal, exactly as it does outside.
    if (key == K::M) {
        audio_.setMuted(!audio_.muted());
        return;
    }

    // ── Opening narration (UiModal::Story): focus-trapped like every other
    //    modal. Enter/Space turns the page; on the LAST page the same key
    //    starts the run (so "one more Enter" is the whole contract). Esc
    //    skips the whole thing and starts the run immediately — a returning
    //    player must never be trapped in an unskippable cutscene.
    if (uiMode_ == UiModal::Story) {
        const int last = introPageCount() - 1;
        if (key == K::Escape) {
            closeStory(true); // skip → run begins now
            return;
        }
        if (key == K::Enter || key == K::Space) {
            if (storyPage_ >= last) {
                closeStory(true);
            } else {
                storyPage_ = storyAdvance(storyPage_, introPageCount());
                audio_.play(Sfx::MenuMove);
            }
            return;
        }
        return; // every other key is inert while the narration is up
    }

    // ── Inventory (the bag): focus-trapped. Arrows walk the 36 slots, Enter
    //    SWAPS the cursor slot with the SELECTED hotbar slot (the one move
    //    the design needs: bring something down to use it, or put it away),
    //    0/Esc close. `selected` never leaves 0..8, so a backpack weapon
    //    cannot be swung until the player moves it down on purpose.
    if (uiMode_ == UiModal::Inventory) {
        if (key == K::Escape || key == K::Num0) {
            uiMode_ = UiModal::None;
            state_  = GameState::Game;
            audio_.play(Sfx::MenuMove);
            return;
        }
        const int total = INV_SLOTS;
        int c = std::clamp(invCursor_, 0, total - 1);
        if (key == K::Left || key == K::A) {
            c = (c > 0) ? c - 1 : total - 1;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Right || key == K::D) {
            c = (c + 1) % total;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Up || key == K::W) {
            c = (c - HOTBAR_SLOTS + total) % total;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S) {
            c = (c + HOTBAR_SLOTS) % total;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Enter || key == K::Space) {
            std::swap(inv_.slots[static_cast<std::size_t>(c)],
                      inv_.slots[static_cast<std::size_t>(inv_.selected)]);
            audio_.play(Sfx::Confirm);
            invCursor_ = c;
            return;
        }
        invCursor_ = std::clamp(c, 0, total - 1);
        return; // every other key is inert while the bag is open
    }

    // ── Container screen: chest above, bag below, one cursor over both
    //    halves (0..71). Arrows move it, Enter transfers the stack in the
    //    direction its half implies; clicking does the same thing directly
    //    (see onModalClick). Esc closes.
    if (uiMode_ == UiModal::Chest) {
        if (key == K::Escape) {
            closeChestPanel();
            return;
        }
        if (chestIdx_ < 0 || chestIdx_ >= static_cast<int>(chests_.size())) {
            closeChestPanel();
            return; // stale target: never a dead end
        }
        const int total = 2 * CT_SLOTS;
        int c = std::clamp(chestSel_, 0, total - 1);
        if (key == K::Left || key == K::A) {
            c = (c % CT_COLS == 0) ? c + CT_COLS - 1 : c - 1;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Right || key == K::D) {
            c = (c % CT_COLS == CT_COLS - 1) ? c - (CT_COLS - 1) : c + 1;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Up || key == K::W) {
            c = (c - CT_COLS + total) % total;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S) {
            c = (c + CT_COLS) % total;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Enter || key == K::Space) {
            transferChestCell(c);
            return;
        }
        chestSel_ = std::clamp(c, 0, total - 1);
        return; // every other key is inert while the container is open
    }

    // ── NPC dialogue: focus-trapped. Lines advance LINEARLY and the LAST one
    //    ENDS the conversation — Enter on it closes, exactly as the hint says.
    //    (The first version wrapped with `% count`, so a survivor repeated
    //    themselves forever while the footer promised "Enter: end" — the
    //    behaviour contradicted its own prompt.) Esc closes at any time.
    //    Both exits go through closeDialogue(), which resets the cursor so the
    //    next conversation starts from the first line.
    if (uiMode_ == UiModal::Dialogue) {
        if (key == K::Escape) {
            closeDialogue();
            return;
        }
        if (key == K::Enter || key == K::Space) {
            if (talkNpcIdx_ < 0 ||
                talkNpcIdx_ >= static_cast<int>(npcs_.size())) {
                closeDialogue(); // stale target: never a dead end
                return;
            }
            NPC& n = npcs_[talkNpcIdx_];
            const int count = npcDialogue(n.id).lineCount;
            if (count <= 0 || n.line >= count - 1) {
                closeDialogue(); // last line: the survivor is done
            } else {
                ++n.line;
                n.talked = true;
                audio_.play(Sfx::MenuMove);
            }
        }
        return; // every other key is inert while someone is talking
    }

    // ── Debug panel (task 6): focus-trapped like every modal. Rows are
    //    ACTIONS: executing never leaves the panel (fire repeatedly — that
    //    is the whole point of a console). F1 closes (the key that opened
    //    it toggles), Esc closes like every other modal. ──
    if (uiMode_ == UiModal::Debug) {
        if (key == K::Escape || key == K::F1) {
            closeDebugModal();
            return;
        }
        if (key == K::Up || key == K::W || key == K::Left || key == K::A) {
            debugSel_ = (debugSel_ + DEBUG_UI_COUNT - 1) % DEBUG_UI_COUNT;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S || key == K::Right ||
                   key == K::D) {
            debugSel_ = (debugSel_ + 1) % DEBUG_UI_COUNT;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Enter || key == K::Space) {
            debugAction(debugSel_);
        }
        return;
    }

    // ── Craft panel: focus-trapped like every modal. Cursor arithmetic runs
    //    over the VISIBLE (craftable) rows and clamps BEFORE use — crafting
    //    re-filters the list under you, so a stale craftSel_ can't index a
    //    row that vanished. ──
    if (uiMode_ == UiModal::Craft) {
        if (key == K::Escape) {
            closeCraftModal();
            return;
        }
        // Craft with Space TOO (Enter stays primary): the input layer
        // already treats Space as Enter-equivalent on every other surface
        // (menus, pause, browser), so here it must not slip through to the
        // out-of-modal chain and fire a blind swing at the frozen world
        // the very frame the panel closes. Craft success → panel
        // (auto-closes when empty); fail → the panel stays and Space is
        // consumed like any other key.
        if (key == K::Space) {
            const int nSp = recipeVisibleCount(inv_);
            if (nSp == 0) {
                audio_.play(Sfx::Fail);
                return;
            }
            if (craftSel_ >= nSp)
                craftSel_ = nSp - 1;
            craftSelected(craftSel_);
            return;
        }
        const int n = recipeVisibleCount(inv_);
        if (n == 0) {
            // Nothing craftable: keep the panel (its empty-state line is the
            // feedback) and let only Esc leave.
            if (key == K::Enter || key == K::Space)
                audio_.play(Sfx::Fail);
            return;
        }
        if (craftSel_ >= n)
            craftSel_ = n - 1; // recipe vanished since the last craft
        if (key == K::Up || key == K::W || key == K::Left || key == K::A) {
            craftSel_ = (craftSel_ + n - 1) % n;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S || key == K::Right ||
                   key == K::D) {
            craftSel_ = (craftSel_ + 1) % n;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Enter || key == K::Space) {
            craftSelected(craftSel_);
        }
        return;
    }

    if (uiMode_ == UiModal::Browser) {
        const int n = static_cast<int>(browser_.size());
        if (key == K::Escape) {
            audio_.play(Sfx::MenuMove); // back to whichever list opened us
            closeBrowser();
            return;
        }
        if (n == 0)
            return; // empty state: Esc above is the only way out
        if (key == K::Up || key == K::W || key == K::Left || key == K::A) {
            browserSel_ = (browserSel_ + n - 1) % n;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S || key == K::Right ||
                   key == K::D) {
            browserSel_ = (browserSel_ + 1) % n;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Enter || key == K::Space) {
            loadBrowserSlot();
        }
        return;
    }

    // ── Confirm dialog: Esc always cancels, arrows pick the button,
    //    Enter activates the one on screen (确认 is the default). ──
    if (key == K::Escape) {
        cancelConfirm();
        return;
    }
    if (key == K::Up || key == K::Down || key == K::Left || key == K::Right ||
        key == K::W || key == K::S || key == K::A || key == K::D) {
        confirmSel_ = 1 - confirmSel_; // two buttons: a toggle IS the move
        audio_.play(Sfx::MenuMove);
    } else if (key == K::Enter || key == K::Space) {
        if (confirmSel_ == 0)
            activateConfirm();
        else
            cancelConfirm();
    }
}

void Game::onModalClick(sf::Mouse::Button button, sf::Vector2i pos) {
    if (button != sf::Mouse::Button::Left || inputMuted_)
        return; // plain gameplay clicks are untouched
    const sf::Vector2f p = window_.mapPixelToCoords(pos, baseView_);

    // ── No modal: the main menu and the pause list accept clicks ──
    // A click both SELECTS and activates, by re-entering the keyboard path
    // (onKeyPressed(Enter)) instead of duplicating the activation logic —
    // one behaviour, two input devices, so they cannot drift.
    if (uiMode_ == UiModal::None) {
        if (state_ == GameState::Menu) {
            const int row = mainMenuRowAt(p.y, anySaves());
            if (row < 0)
                return;
            menuSel_ = row;
            onKeyPressed(sf::Keyboard::Key::Enter);
        } else if (state_ == GameState::Pause) {
            const int row = pauseRowAt(p.y);
            if (row < 0)
                return;
            pauseSel_ = row;
            onKeyPressed(sf::Keyboard::Key::Enter);
        }
        return;
    }

    // ── Container screen: a click moves that stack, the same action Enter
    //    performs on the cursor. Chest cells go INTO the bag, bag cells go
    //    INTO the chest (transferChestCell decides by half).
    if (uiMode_ == UiModal::Chest) {
        const int cell = containerCellAt(p.x, p.y);
        if (cell < 0)
            return;
        chestSel_ = cell;
        transferChestCell(cell);
        return;
    }

    // ── Bag: click selects the cell; clicking the SELECTED cell swaps it with
    //    the hotbar's active slot (the same move Enter makes).
    if (uiMode_ == UiModal::Inventory) {
        const int slot = invCellAt(p.x, p.y);
        if (slot < 0)
            return;
        if (invCursor_ == slot)
            handleModalKey(sf::Keyboard::Key::Enter);
        else {
            invCursor_ = slot;
            audio_.play(Sfx::MenuMove);
        }
        return;
    }

    // ── Story / dialogue: a click is the Enter key (advance or end) ──
    if (uiMode_ == UiModal::Story || uiMode_ == UiModal::Dialogue) {
        handleModalKey(sf::Keyboard::Key::Enter);
        return;
    }
    if (uiMode_ == UiModal::Debug) {
        // Mouse = keyboard (the craft panel's exact contract): click selects,
        // click the SELECTED row again runs it.
        const int scr = craftRowAt(p.x, p.y);
        if (scr < 0)
            return;
        const int r = panelRowFirst(debugSel_, DEBUG_UI_COUNT) + scr;
        if (r >= DEBUG_UI_COUNT)
            return;
        if (r == debugSel_)
            debugAction(r);
        else {
            debugSel_ = r;
            audio_.play(Sfx::MenuMove);
        }
        return;
    }
    if (uiMode_ == UiModal::Craft) {
        // Mouse = keyboard: a click SELECTS the row; clicking the SELECTED
        // row crafts it — so the panel is fully operable without arrow keys.
        // Same window → absolute mapping as modalHover (one rule, one sum).
        const int scr = craftRowAt(p.x, p.y);
        const int n = recipeVisibleCount(inv_);
        if (scr < 0)
            return; // outside the list
        const int r = panelRowFirst(craftSel_, n) + scr;
        if (r >= n)
            return; // below the last recipe (short last page) → no-op
        if (r == craftSel_)
            craftSelected(r);
        else {
            craftSel_ = r;
            audio_.play(Sfx::MenuMove);
        }
        return;
    }
    if (uiMode_ == UiModal::Confirm) {
        const int b = confirmButtonAt(p.x, p.y);
        if (b < 0)
            return; // outside the buttons → no-op (the dialog stays up)
        confirmSel_ = b;
        if (b == 0)
            activateConfirm();
        else
            cancelConfirm();
        return;
    }
    // Browser: a click selects the row; clicking the SELECTED row again (or
    // its thumbnail/preview) loads it — so the mouse is a full substitute
    // for ↑↓ + Enter.
    const int r = browserRowAt(p.x, p.y);
    if (r < 0 || r >= static_cast<int>(browser_.size()))
        return;
    if (r == browserSel_)
        loadBrowserSlot();
    else {
        browserSel_ = r;
        audio_.play(Sfx::MenuMove);
    }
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
    sf::VertexArray ring(sf::PrimitiveType::TriangleStrip, (kSeg + 1) * 2);
    for (int i = 0; i <= kSeg; ++i) {
        const float deg = start + BADGE_ARC_DEG *
                                     (static_cast<float>(i) / kSeg);
        const float rad = deg * 3.14159265f / 180.f;
        const float cs  = std::cos(rad), sn = std::sin(rad);
        ring[2 * i].position     = {BADGE_CX + cs * r0, BADGE_CY + sn * r0};
        ring[2 * i].color        = ringCol;
        ring[2 * i + 1].position = {BADGE_CX + cs * r1, BADGE_CY + sn * r1};
        ring[2 * i + 1].color    = ringCol;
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
