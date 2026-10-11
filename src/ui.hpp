#pragma once

#include "config.hpp"  // Lang, GameState
#include "district.hpp" // DistrictTag (BrowserSlot's location chip)
#include "items.hpp"   // Inventory (hotbar)
#include "survival.hpp" // Survival (HUD reads the bars from it)

#include <SFML/Graphics.hpp>

#include <string>
#include <vector>

// ── Menu entry indices ──────────────────────────────────────────────
// Single source of truth for BOTH the item arrays drawn below and the
// onKeyPressed handlers in game_input.cpp — reorder an entry here and you must
// reorder the handler to match (the *_COUNT values keep the arrays and
// the modulo arithmetic honest).
//
// The main menu's first entry is CONDITIONAL: 读取存档 / Load Saves only
// exists while there is at least one slot (never a greyed-out row — it is
// hidden instead), so navigation runs over the VISIBLE set via
// stepMainMenuEntry() rather than a plain modulo of MENU_COUNT.
enum MainMenuEntry {
    MENU_LOAD     = 0, // 读取存档 / Load Saves → opens the slot browser
    MENU_NEW_RUN  = 1, // 开始游戏 / New Game
    MENU_LANGUAGE = 2,
    MENU_DEBUG    = 3, // 调试模式 / Debug Mode → new run + debug panel (task 6)
    MENU_EXIT     = 4,
    MENU_COUNT    = 5,
};

// Debug entry exists ONLY when the session asked for it (debugMode_, the
// Game-side flag the row itself sets): the flag is process-lifetime, so
// renderMenu passes debugUiOpen(debugMode_) and drawMainMenu prints BOTH
// the row and the F1 footer hint conditionally — never for a plain session.
bool debugUiOpen(bool debugMode);
enum PauseMenuEntry {
    PAUSE_LANGUAGE  = 0,
    PAUSE_CONTINUE  = 1,
    PAUSE_SAVE      = 2, // saveRun() + toast, STAY in Pause (no exit)
    PAUSE_LOAD      = 3, // → slot browser (greyed like MENU_LOAD if none)
    PAUSE_MAIN_MENU = 4, // deliberately does NOT save — ask first (confirm)
    PAUSE_COUNT     = 5,
};

// ── Modal layers (main menu / pause stay mounted underneath) ────────
// The two NEW surfaces are modal on top of an existing state instead of
// new GameStates: the frame keeps rendering whatever is behind them and
// onKeyPressed routes ALL keys here first while one is open (focus trap —
// the pause entries underneath must not react).
enum class UiModal { None, Browser, Confirm, Craft, Debug };

// One browser row: a SaveMeta localized ONCE when the browser opens, so
// drawing a frame costs no parsing, no formatting and no string building
// (and the district NAME is resolved while the file is being read anyway).
// `thumb` holds a screenshot downscaled to ≤ BR_THUMB_MAX px; thumbOk=false
// (no PNG / load failed) draws a placeholder panel instead.
struct BrowserSlot {
    sf::Texture  thumb;
    bool         thumbOk  = false;
    std::string  slotPath;  // the .apoc payload loadSlot() takes
    std::string  district;  // localized district NAME ("" ⇒ tag label only)
    DistrictTag  tag       = DistrictTag::Normal;
    int          day       = 1;
    float        timeOfDay = 0.f;
    float        health    = 0.f;
    float        hunger    = 0.f;
    long long    epoch     = 0;
};

// Next/previous VISIBLE main-menu entry (wraps) — the nav half of the
// conditional list above: `hasSave` gates MENU_LOAD and `hasDebug` gates
// MENU_DEBUG, so the navigator and drawMainMenu agree on what EXISTS (a
// cursor landing on never-printed pixels is the bug class this dual-gate
// kills — probe-caught in task 6: Language ↓ could stop on the hidden row).
int stepMainMenuEntry(int cur, int dir, bool hasSave, bool hasDebug);

// ── Main menu (full-screen, clears the frame) ───────────────────────
// `hasSave` shows/hides the 读取存档 row: with a save it is FIRST and
// 开始游戏 second; without it the load row does not exist at all.
// `debugOpen` = debugMode_ (debugUiOpen): gates BOTH the 调试 row and the
// F1 footer hint — a key that does nothing must not be advertised, and the
// flag is session-only so the row can't linger after the process restarts.
void drawMainMenu(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, int menuSel, bool hasSave, bool debugOpen);

// ── Save-slot browser (modal over the main menu or the pause overlay) ─
// Rows on the left (thumbnail · location · status · save time), a larger
// preview of the SELECTED slot on the right, empty state when the list is
// empty. `hover` is the row under the cursor (-1 = none), `sel` the
// keyboard selection — both index `slots`.
void drawLoadBrowser(sf::RenderWindow& window, const sf::Font& font,
                     bool fontOk, Lang lang,
                     const std::vector<BrowserSlot>& slots, int sel, int hover);

// ── Return-to-title confirm (modal over the pause overlay) ──────────
// `sel`/`hover`: 0 = 确认/Confirm, 1 = 取消/Cancel (-1 = no hover).
void drawConfirmDialog(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang, int sel, int hover);

// Row under a logical-space point (or -1). Shared by the draw code and the
// click handling so hover, selection and pixels always agree. The PITCH is
// used for hit-testing, so the 6 px gap between rows still selects the row
// above it (clicking between two rows is never a dead zone).
inline int browserRowAt(float y) {
    if (y < BR_ROW_Y0 || y >= BR_ROW_Y0 + BR_MAX_ROWS * BR_ROW_H)
        return -1;
    return static_cast<int>((y - BR_ROW_Y0) / BR_ROW_H);
}
inline int browserRowAt(float x, float y) {
    const int r = browserRowAt(y);
    if (r < 0 || x < BR_ROW_X || x >= BR_ROW_X + BR_ROW_W)
        return -1;
    return r;
}
// ── Craft panel rows (step D): hit-test shaped exactly like the browser's ─
// Pitch-hit (the 6 px gap still belongs to the row ABOVE it): returns the
// SCREEN-ROW (0..CL_ROWS-1); the caller converts with
// `panelRowFirst(sel, avail) + screenRow` and clamps against
// recipeVisibleCount(inv) — hover, keyboard selection and click all derive
// from that sum, so the highlight can never point at a different recipe
// than Enter crafts (and a windowed bottom row maps to its ABSOLUTE index,
// not to `bottom + 0`).
// First VISIBLE row for a given cursor — THE sliding-window rule, shared by
// every row-list panel (craft, debug): the window FOLLOWS the cursor
// (bottom-anchored past page 1) so the SELECTED row is always drawn, then
// tail-clamps so a stale/overshot cursor lands on the LAST page, never an
// empty one. Pure: draw, hover, click and the key hint all take `first`
// from this ONE function — they can never disagree (it killed the latent
// >CL_ROWS craft bug: sel on an unpainted row, hover mapping to another
// recipe's screen row). Pinned numerically in game_selftest_content.cpp.
//   sel < avail ≤ CL_ROWS → 0 (one page, nothing to scroll)
//   else → clamp(sel - CL_ROWS + 1, 0, avail - CL_ROWS)
inline int panelRowFirst(int sel, int avail) {
    if (sel < 0 || avail <= CL_ROWS)
        return 0;
    const int first = sel - CL_ROWS + 1;
    const int maxFirst = avail - CL_ROWS; // tail-anchored
    if (first < 0)
        return 0;
    return first > maxFirst ? maxFirst : first;
}

// debugUiOpen() = the session flag, verbatim: ONE rule for both places the
// debug entry shows (the menu row itself and the F1 footer hint). The craft
// panel deliberately does NOT need such a rule — it lists ONLY sufficient
// recipes and its empty-state footer points at F1 (its stock action flips
// `visible` to non-zero, which is the real unblock).
inline bool debugUiOpen(bool debugMode) { return debugMode; }

inline int craftRowAt(float y) {
    if (y < CL_ROW_Y0 || y >= CL_ROW_Y0 + CL_ROWS * CL_ROW_H)
        return -1;
    return static_cast<int>((y - CL_ROW_Y0) / CL_ROW_H);
}
inline int craftRowAt(float x, float y) {
    const int r = craftRowAt(y);
    if (r < 0 || x < CL_ROW_X || x >= CL_ROW_X + CL_ROW_W)
        return -1;
    return r;
}

// ── Craft panel (step D; modal over the frozen run) ──────────────────
// Only recipes with ENOUGH materials are listed (`avail` =
// recipeVisibleCount(inv) — the strict, advertised rule; the empty state's
// footer points at F1's stock action, which is the real unblock, rather
// than diluting rows with un-affordable greys).
// `sel`/`hover` are VISIBLE-row indices, same contract as the browser.
void drawCraftPanel(sf::RenderWindow& window, const sf::Font& font,
                    bool fontOk, Lang lang, const Inventory& inv,
                    int sel, int hover, int avail);

// ── Debug panel (task 6; modal over the frozen run, F1/Esc to leave) ──
// The rows debugAction() executes (same order, one source): time ±1 h /
// midnight / noon / health / hunger / thirst / materials ×4. Session-only
// tools — every action writes fields the save ALREADY carries, so no format
// change and the flag itself never serializes.
inline constexpr int DEBUG_UI_COUNT = 8;
void drawDebugPanel(sf::RenderWindow& window, const sf::Font& font,
                    bool fontOk, Lang lang, int sel, int hover);

// Confirm-dialog button under a point: 0 = 确认, 1 = 取消, -1 = neither.
inline int confirmButtonAt(float x, float y) {
    if (y < CF_BTN_Y || y >= CF_BTN_Y + CF_BTN_H)
        return -1;
    if (x >= CF_BTN_0X && x < CF_BTN_0X + CF_BTN_W)
        return 0;
    if (x >= CF_BTN_1X && x < CF_BTN_1X + CF_BTN_W)
        return 1;
    return -1;
}

// ── Pause overlay (drawn on top of the frozen game frame, no clear) ─
// The dim backdrop is drawn FIRST so pausing still has visible feedback
// even if the UI font failed to load.
// `hasSave` dims the 读取/Load entry when there is no slot to read —
// the same affordance the main menu uses for 继续/Continue.
void drawPauseOverlay(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                      Lang lang, int pauseSel, bool hasSave);

// ── HUD: status bars (top-left, bilingual labels) ───────────────────
// Bars display on a 0..100 scale (STAT_DISPLAY_SCALE × the 0..20 MC model).
struct HudParams {
    Lang         lang;
    bool         fontOk;
    float        alpha;   // 0..255 HUD opacity (fades when the player overlaps)
    const Survival* stats; // four bars read live from here (must outlive draw)
    int          days;    // survival-days counter (第 N 天 / Day N)
    float        timeOfDay; // 0..1, 0 = midnight → the day row's HH:MM clock
                            // (display only; the caller owns the clock)
};

void drawHud(sf::RenderWindow& window, const sf::Font& font,
             const sf::View& baseView, const HudParams& p);

// ── Death overlay (GameState::Dead; drawn last, no clear) ────────────
void drawDeathOverlay(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang);

// ── Hotbar: 9 slots, bottom-centre, selected slot highlighted ────────
// Drawn in the caller's current view (baseView). `alpha` fades it with the
// rest of the HUD. `itemTex`/`itemTexOk` are the Game's item-artwork arrays
// (models/things/<ItemType>.png, loaded once at init): a slot whose
// texture failed to load falls back to the ItemDef colour square — the
// same graceful pattern as `fontOk`.
void drawHotbar(sf::RenderWindow& window, const sf::Font& font,
                bool fontOk, Lang lang, const Inventory& inv, float alpha,
                const std::array<sf::Texture,
                                 static_cast<std::size_t>(ItemType::Count)>& itemTex,
                const std::array<bool,
                                 static_cast<std::size_t>(ItemType::Count)>& itemTexOk);

// ── Toast: short-lived message above the hotbar (pickup / use / full) ─
// `timer` in seconds; caller fades it out. No-op when timer ≤ 0.
void drawToast(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
               const std::string& text, float timer);

// ── District banner (top-centre; fades in when entering a new area) ──
// `name` and `tagLine` are already localized by the caller (tagLine may be
// null/empty → the generic "—— 区域 ——" line); alpha 0..255 hides it.
void drawDistrictBanner(sf::RenderWindow& window, const sf::Font& font,
                        Lang lang, bool fontOk, const char* name,
                        const char* tagLine, float alpha);

// Overlap test + alpha fade step. Returns the new alpha; only advances the
// fade while `running` is true — a paused (frozen) frame must not lerp.
float updateHudAlpha(float alpha, bool running,
                     float playerX, float playerY,
                     float halfWidth, float drawHeight, float dt);

