#pragma once

#include "config.hpp"  // Lang, GameState
#include "district.hpp" // DistrictTag (BrowserSlot's location chip)
#include "items.hpp"   // Inventory (hotbar)
#include "options.hpp" // Options (the settings screen's values)
#include "survival.hpp" // Survival (HUD reads the bars from it)

#include <SFML/Graphics.hpp>

#include <cstdio> // snprintf (compact number formatting)
#include <filesystem> // BrowserSlot::slotPath — a path, not a narrow string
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
// mainMenuRowAt() rather than a plain modulo of MENU_COUNT — the pointer can
// only ever land on a drawn row.
enum MainMenuEntry {
    MENU_LOAD     = 0, // 读取存档 / Load Saves → opens the slot browser
    MENU_NEW_RUN  = 1, // 开始游戏 / New Game
    MENU_LANGUAGE = 2,
    MENU_DEBUG    = 3, // 调试模式 / Debug Mode → new run + debug panel (task 6)
    MENU_HELP     = 4, // 操作说明 / Controls → the Help modal (appended
                       // before Exit on purpose: MENU_DEBUG keeps index 3,
                       // so its hit-test pins and the debug entry itself do
                       // not move when a row is added)
    MENU_SETTINGS = 5, // 设置 / Settings → the settings modal (also appended
                       // BEFORE Exit, so Help keeps index 4 for the same
                       // reason and only Exit moves)
    MENU_EXIT     = 6,
    MENU_COUNT    = 7,
};

// The debug row is UNCONDITIONAL — always drawn, always navigable (the
// ENTRY may not depend on the flag that ENTERING it sets: the first version
// did, via debugUiOpen, and the row could never appear anywhere, reported
// as "没看到啊"). debugMode_ (Game-side) still gates the SESSION-only
// surfaces: the F1 key in game and the menu's F1 footer hint.
enum PauseMenuEntry {
    PAUSE_LANGUAGE  = 0,
    PAUSE_CONTINUE  = 1,
    PAUSE_SAVE      = 2, // saveRun() + toast, STAY in Pause (no exit)
    PAUSE_LOAD      = 3, // → slot browser (greyed like MENU_LOAD if none)
    PAUSE_HELP      = 4, // 操作说明 / Controls → the SAME Help modal the
                         // main menu opens (one screen, one source)
    PAUSE_SETTINGS  = 5, // 设置 / Settings → the settings modal (inserted
                         // BEFORE Main Menu so the confirm row stays last)
    PAUSE_MAIN_MENU = 6, // deliberately does NOT save — ask first (confirm)
    PAUSE_COUNT     = 7,
};

// ── Modal layers (main menu / pause stay mounted underneath) ────────
// The two NEW surfaces are modal on top of an existing state instead of
// new GameStates: the frame keeps rendering whatever is behind them and
// onKeyPressed routes ALL keys here first while one is open (focus trap —
// the pause entries underneath must not react).
// Story: the opening narration over the MAIN MENU (a new run's door). It is
// a modal so every key routes through handleModalKey like the others, and so
// the frame behind it keeps drawing the menu instead of a half-built run.
// Dialogue: talking to an NPC. A modal over the frozen run (state flips to
// Pause like the craft panel), so movement/combat stop while the survivor
// speaks and every key routes through handleModalKey.
// Chest: the container panel. A modal over the frozen run (state_ = Pause),
// listing what is still inside; Enter takes everything that fits.
// Inventory: the 36-slot bag view (hotbar + backpack), toggled with 0.
// Help: the full controls reference, opened from the main menu and the pause
// list. NOT a selection surface — any key or click closes it (the same
// any-key contract as the narration), so it can never trap the player.
// Settings: the options screen (volumes, language, gameplay toggles),
// opened from the main menu and the pause list. A modal over whichever
// asked for it — state stays Menu/Pause underneath, so the list that
// opened it is still there when Esc comes back.
enum class UiModal { None, Browser, Confirm, Craft, Debug, Story, Dialogue,
                     Chest, Inventory, Help, Map, Settings };

// One browser row: a SaveMeta localized ONCE when the browser opens, so
// drawing a frame costs no parsing, no formatting and no string building
// (and the district NAME is resolved while the file is being read anyway).
// `thumb` holds a screenshot downscaled to ≤ BR_THUMB_MAX px; thumbOk=false
// (no PNG / load failed) draws a placeholder panel instead.
struct BrowserSlot {
    sf::Texture  thumb;
    bool         thumbOk  = false;
    std::filesystem::path slotPath; // the .apoc payload loadSlot() takes
    std::string  district;  // localized district NAME ("" ⇒ tag label only)
    DistrictTag  tag       = DistrictTag::Normal;
    int          day       = 1;
    float        timeOfDay = 0.f;
    float        health    = 0.f;
    float        hunger    = 0.f;
    long long    epoch     = 0;
};

// Next/previous VISIBLE main-menu entry (wraps) — the nav half of the
// conditional list above: `hasSave` gates MENU_LOAD (the ONLY hidden row).
// MENU_DEBUG is now unconditional on both sides, so nav and draw agree BY
// CONSTRUCTION — no second gate to keep in sync (the dual-gate era left a
// cursor-on-blank-row bug behind; the row never being hidden removes the
// whole class).

// ── Main menu (full-screen, clears the frame) ───────────────────────
// `hasSave` shows/hides the 读取存档 row: with a save it is FIRST and
// 开始游戏 second; without it the load row does not exist at all.
// The 调试 row is printed UNCONDITIONALLY (it IS the entry — see
// MainMenuEntry). `debugMode` gates only the F1 footer HINT: a key that
// does nothing must not be advertised, and F1 lives for the process only.
// ── Row hit-tests (menus) ────────────────────────────────────────────────
// Same rule as the panels: the 6 px gap belongs to the row ABOVE it, and the
// label rows start where they are drawn. Draw, hover and click all take the
// answer from here, so a clickable row is always the row drawn at that y.
// Both lists are drawn from THESE numbers (drawMainMenu / drawPauseOverlay
// read the constants instead of restating them), so a row can never be
// drawn at one y and hit-tested at another. The pause pitch dropped 62 → 52
// when the seventh entry (设置/Settings) arrived: six rows used to end at
// 668 with the hint at 690, and a seventh at the old pitch would have run
// straight through it (row 6 would land at 702, its hit band at 756). At 52
// the seventh row sits at 642 and its band ends at 688 — the hint keeps its
// pixel, the rows pack tighter instead.
constexpr float MENU_ROW_Y0    = 256.f;
constexpr float MENU_ROW_PITCH = 52.f;
constexpr float PAUSE_ROW_Y0    = 330.f;
constexpr float PAUSE_ROW_PITCH = 52.f;

// MENU_* id at that y, or -1. `hasSave` decides whether the Load row exists
// (it is the only conditional entry, and it is FIRST).
inline int mainMenuRowAt(float y, bool hasSave) {
    const int rows = hasSave ? MENU_COUNT : MENU_COUNT - 1;
    for (int i = 0; i < rows; ++i) {
        const float top = MENU_ROW_Y0 + static_cast<float>(i) * MENU_ROW_PITCH - 6.f;
        if (y >= top && y < top + MENU_ROW_PITCH) {
            // Without a save the drawn order is NEW_RUN..EXIT = ids 1..5.
            return hasSave ? i : i + 1;
        }
    }
    return -1;
}

// PAUSE_* id at that y, or -1 (all seven entries are always drawn).
inline int pauseRowAt(float y) {
    for (int i = 0; i < PAUSE_COUNT; ++i) {
        const float top = PAUSE_ROW_Y0 + static_cast<float>(i) * PAUSE_ROW_PITCH - 6.f;
        if (y >= top && y < top + PAUSE_ROW_PITCH)
            return i;
    }
    return -1;
}

// ── Settings screen (modal over the menu or the pause list) ────────────────
// Seven rows: three volume faders, then four gameplay toggles. One
// definition for the DRAW, the hover test and the click test — the same
// rule the container grid follows, so a row can never highlight where a
// click would do something else.
//   0 master volume · 1 sfx · 2 ambience   (faders: click the track to set)
//   3 language · 4 screen shake · 5 walk-over pickup · 6 chest looting
constexpr int   SET_ROWS      = 7;
constexpr float SET_ROW_Y0    = 196.f;
constexpr float SET_ROW_PITCH = 54.f;
constexpr float SET_TRACK_X0  = 420.f; // fader track: x0 = 0, x1 = 100
constexpr float SET_TRACK_X1  = 640.f;

inline int settingsRowAt(float y) {
    for (int i = 0; i < SET_ROWS; ++i) {
        const float top = SET_ROW_Y0 + static_cast<float>(i) * SET_ROW_PITCH - 6.f;
        if (y >= top && y < top + SET_ROW_PITCH)
            return i;
    }
    return -1;
}

// ── NPC highlight (the "talk to me" frame) ──────────────────────────────
// Pure geometry, because it has to match what is DRAWN: the interaction box
// is the 26 px footprint at the feet while the figure is SPRITE_PX tall, and
// framing the footprint framed the legs (reported as "只有下半身有个方框").
struct ScreenRect {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
};

// `boxX/boxY` is the interaction box's top-left (world→screen already applied);
// `spriteW/spriteH` the DRAWN sprite size. With no sprite the procedural
// figure really is small, so the small box is correct there.
inline ScreenRect npcHighlightRect(float boxX, float boxY, float spriteW,
                                   float spriteH, bool hasSprite) {
    constexpr float PAD = 3.f; // the frame sits just outside the art
    if (!hasSprite)
        return {boxX - PAD, boxY - PAD, ITEM_BOX + PAD * 2.f,
                ITEM_BOX + PAD * 2.f};
    return {boxX + ITEM_BOX * 0.5f - spriteW * 0.5f - PAD,
            boxY + ITEM_BOX - spriteH - PAD, spriteW + PAD * 2.f,
            spriteH + PAD * 2.f};
}

// ── Container screen (chest on top, the player's bag below) ──────────────
// Geometry for the DRAW, the hover test and the click test: one definition,
// so a cell can never highlight where a click would land somewhere else.
//   0..35  = the chest's 36 cells (4 rows of 9)
//   36..71 = the player's 36 slots (3 backpack rows + the hotbar row)
constexpr int   CT_COLS  = 9;
constexpr int   CT_ROWS  = 4;
constexpr int   CT_SLOTS = CT_COLS * CT_ROWS; // 36 per grid
constexpr float CT_CELL  = 36.f;
constexpr float CT_GAP   = 4.f;
constexpr float CT_W     = CT_COLS * CT_CELL + (CT_COLS - 1) * CT_GAP;
constexpr float CT_TOP_Y = 168.f;  // chest grid top
constexpr float CT_BOT_Y = 386.f;  // player grid top

inline float ctX0() { return (WIN_W - CT_W) * 0.5f; }

// Cell under a logical point: 0..71, or -1. Gaps and the space between the
// two grids are dead, so a click there does nothing.
inline int containerCellAt(float x, float y) {
    const float x0 = ctX0();
    if (x < x0 || x >= x0 + CT_W)
        return -1;
    const int col = static_cast<int>((x - x0) / (CT_CELL + CT_GAP));
    if (col < 0 || col >= CT_COLS)
        return -1;
    if (x - x0 - static_cast<float>(col) * (CT_CELL + CT_GAP) >= CT_CELL)
        return -1; // the gap between columns
    for (int g = 0; g < 2; ++g) {
        const float gy = (g == 0) ? CT_TOP_Y : CT_BOT_Y;
        if (y < gy || y >= gy + CT_ROWS * (CT_CELL + CT_GAP))
            continue;
        const int row = static_cast<int>((y - gy) / (CT_CELL + CT_GAP));
        if (row < 0 || row >= CT_ROWS)
            return -1;
        if (y - gy - static_cast<float>(row) * (CT_CELL + CT_GAP) >= CT_CELL)
            return -1; // the gap between rows
        return g * CT_SLOTS + row * CT_COLS + col;
    }
    return -1;
}

// Player-grid cell (36..71) -> Inventory slot index (0..35), matching the
// drawing order: backpack first, hotbar last.
inline int bagSlotForCell(int cell) {
    const int i = cell - CT_SLOTS;
    return (i < CT_SLOTS - HOTBAR_SLOTS) ? (i + HOTBAR_SLOTS) : (i - (CT_SLOTS - HOTBAR_SLOTS));
}

// `hover` is the MENU_* id under the cursor (-1 = none) and it is the ONLY
// selection state: the hovered row is drawn yellow with the "> " marker,
// every other row plain. Nothing hovered = nothing highlighted.
void drawMainMenu(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, bool hasSave, bool debugMode, int hover);

// ── Help / controls reference (modal over the menu or the pause overlay) ──
// One page for the WHOLE control surface, opened from either list. `debugMode`
// gates only the F1 line: the panel must not teach a key this session does not
// have (the same promise rule as the menu footer). Closes on any key or click.
void drawHelpPanel(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                   Lang lang, bool debugMode);

// ── Settings screen (modal over the menu or the pause list) ────────────────
// Three volume faders + four gameplay toggles, every change applied AND
// persisted immediately (the caller's saveOptions() runs inside the
// click/key handlers, so there is no OK button to forget). `hover` is the
// row under the pointer (-1 = none) and `keyRow` the keyboard cursor — the
// pointer wins when both point at rows, so there is still exactly ONE
// highlighted row (the game's pointer-is-selection rule).
void drawSettings(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, const Options& o, int hover, int keyRow);

// ── World map (Tab, over the frozen run) ────────────────────────────────────
// One screen for the WHOLE 25×25-room world: every district super-block in
// its own floor colour, Safe/Hazard rings, buildings as dots, the player's
// room as a crosshair, the current district NAME + tag under the grid. Read
// from live state only (buildings are regenerable and never serialized), so
// nothing here can disagree with the world behind it. Closes on any key.
// `airdropDay` is the day whose supply crate is on the ground (0 = none):
// the crate's spot is a pure function of that day, so the marker needs no
// extra state and can never drift from the box the world actually holds.
// `crateLive` is the SAME verdict Game::airdropHudVisible hands the compass
// chip — the crate exists, is today's, and still holds loot. One gate on
// both surfaces: an emptied crate drops its amber square (and the red ring
// around it) exactly when the chip leaves the corner, so no surface can
// advertise a dead errand the other one already refused.
// `guardsLeft` is airdropGuardsLeft's count for that same day: above zero
// the crate grows a red ring (and the legend names the ring), so "still
// guarded" and "cleared" read on the map exactly as the compass says them.

// THE watch's red — the ring around a guarded crate on the Tab map, the
// legend key naming that ring, and the compass chip's edge while the pack
// stands. One constant on purpose: amber is the crate on every surface, so
// red must be the same fight everywhere, and a hue that drifts between the
// two surfaces would read as two different threats.
inline constexpr sf::Color AIRDROP_GUARD_RED(235, 70, 70);

void drawMapPanel(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, float playerX, float playerY,
                  const std::vector<Building>& buildings, int airdropDay,
                  bool crateLive, int guardsLeft);

// ── Save-slot browser (modal over the main menu or the pause overlay) ─
// Rows on the left (thumbnail · location · status · save time), a larger
// preview of the SELECTED slot on the right, empty state when the list is
// empty. `hover` is the row under the cursor (-1 = none), `sel` the last
// CLICKED row (kept as the preview when the pointer leaves the list) — both
// index `slots`.
void drawLoadBrowser(sf::RenderWindow& window, const sf::Font& font,
                     bool fontOk, Lang lang,
                     const std::vector<BrowserSlot>& slots, int sel, int hover);

// ── Return-to-title confirm (modal over the pause overlay) ──────────
// `sel`/`hover`: 0 = 确认/Confirm, 1 = 取消/Cancel (-1 = no hover).
void drawConfirmDialog(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang, int hover);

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
// recipeVisibleCount(inv) — hover, the scroll cursor and click all derive
// from that sum, so the row under the pointer can never be a different recipe
// than the one the highlight covers (and a windowed bottom row maps to its
// ABSOLUTE index, not to `bottom + 0`).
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

// (No visibility helper for the debug row: see MainMenuEntry — UNCONDITIONAL
// entry, session-gated F1. The craft panel likewise needs no rule here: it
// lists ONLY sufficient recipes, and its empty-state footer points at F1.)

// ── Craft panel footer: the OVERFLOW marker ──────────────────────────────
// The panel paints CL_ROWS = 6 rows, but there are now more craftable
// recipes than that (the table holds 10). A player who sees six rows must be
// told that more exist and in WHICH direction — otherwise the honest reading
// of the screen is "these six are all I can make", and the rest of the table
// is invisible content.
//
// The marker used to be a bare "……" appended to the key hint: it hinted at
// "something" without saying how much or which way. Counting is both
// clearer and testable.
//
// Pure (no window, no font) for the same reason panelRowFirst is pure: the
// strings can be pinned in game_selftest_content.cpp, so a future edit to the
// panel cannot quietly drop the marker back to a shrug.
struct CraftOverflow {
    int above = 0; // craftable rows scrolled off the top
    int below = 0; // craftable rows below the last painted row
    bool any() const { return above > 0 || below > 0; }
};

// Rows hidden above/below the current window. `first` comes from
// panelRowFirst (the one window rule), `avail` from recipeVisibleCount.
// `first` is clamped HERE as well, so a stale/overshot cursor still yields
// above + CL_ROWS + below == avail — the counts can never claim rows that
// the panel is not hiding.
inline CraftOverflow craftOverflow(int first, int avail) {
    CraftOverflow o;
    if (avail <= CL_ROWS)
        return o; // everything fits on one page: nothing hidden
    const int maxFirst = avail - CL_ROWS;
    const int f = first < 0 ? 0 : (first > maxFirst ? maxFirst : first);
    o.above = f;
    o.below = avail - f - CL_ROWS;
    return o;
}

// ── Craft row STAT CHIP ──────────────────────────────────────────────────
// The row already names the output and its inputs, which tells the player
// WHAT they can make but not WHY they would pick it over the row above:
// 长矛 and 铁管 both want plank-ish loot, so without "距 145" vs "距 120" the
// whole point of the new weapon is invisible. Content without numbers is
// content the player cannot choose between.
//
// One line per category, and only the numbers that actually decide:
//   Weapon     → damage · range · cadence (the three axes the weapons
//                differ on; a weapon winning all three would retire the rest)
//   Consumable → its primary effect (heal beats food beats thirst)
//   Material   → the torch's fuel in SECONDS (dur points are half-seconds);
//                other materials have no number and get no chip
// Pure, so the strings are pinned in game_selftest_content.cpp instead of
// being eyeballed in a screenshot.
inline std::string fmtNum(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%g", static_cast<double>(v));
    return std::string(b);
}

inline std::string craftRowStats(bool zh, const ItemDef& d) {
    if (d.category == ItemCategory::Weapon) {
        return (zh ? "伤 " : "dmg ") + fmtNum(d.damage) +
               (zh ? " · 距 " : " · rng ") + fmtNum(d.range) +
               (zh ? " · 速 " : " · ") + fmtNum(d.cooldown) + "s";
    }
    if (d.category == ItemCategory::Consumable) {
        if (d.heal > 0.f)
            return (zh ? "回复 " : "heal ") + fmtNum(d.heal);
        if (d.hungerRestore > 0.f)
            return (zh ? "饱食 " : "food ") + fmtNum(d.hungerRestore);
        if (d.thirstRestore > 0.f)
            return (zh ? "解渴 " : "water ") + fmtNum(d.thirstRestore);
        return {};
    }
    // Throwables are SPENT on E (the throw IS the use): the chip says the
    // verb, because E is also "use" for every consumable in the hotbar.
    if (d.category == ItemCategory::Throwable)
        return zh ? "E 投掷" : "E: throw";
    // Placeables are SET DOWN, not consumed: the chip has to say so, because
    // E is also "use" for every consumable in the hotbar. The campfire also
    // carries a burn lifetime in `dur`, so print it next to the verb the way
    // the torch prints its fuel — the number you are about to spend.
    if (d.category == ItemCategory::Placeable) {
        std::string verb = zh ? "E 放置" : "E: place";
        if (d.durability > 0)
            verb += (zh ? " · 燃 " : " · burn ") +
                    fmtNum(static_cast<float>(d.durability) *
                           CAMPFIRE_BURN_TICK_SEC) + "s";
        return verb;
    }
    // Material: the torch's durability is FUEL (1 dur = TORCH_BURN_TICK_SEC
    // of burning), the only material with a number worth printing.
    if (d.durability > 0)
        return (zh ? "燃烧 " : "fuel ") +
               fmtNum(static_cast<float>(d.durability) * TORCH_BURN_TICK_SEC) +
               "s";
    return {};
}

// The marker appended to the footer, or "" when everything fits.
inline std::string craftOverflowText(bool zh, const CraftOverflow& o) {
    if (!o.any())
        return {};
    std::string out;
    if (o.above > 0) {
        out += zh ? "↑ 上面 " + std::to_string(o.above) + " 条"
                  : "↑ " + std::to_string(o.above) + " more above";
    }
    if (o.above > 0 && o.below > 0)
        out += "  ·  ";
    if (o.below > 0) {
        out += zh ? "↓ 下面 " + std::to_string(o.below) + " 条"
                  : "↓ " + std::to_string(o.below) + " more below";
    }
    return out;
}


// ── Panel footers: the key hints, as PURE functions ────────────────────────
// These exist because a hint is a PROMISE. Both footers used to print
// `↑↓ 选择 / Up-Down: select · Enter: craft/run` while handleModalKey had no
// branch for Up, Down or Enter in these modals, and the item self-test asserts
// by name that Enter no longer crafts — the panels were advertising three
// keys that did nothing. There is no keyboard cursor in this game (README:
// "没有键盘光标", and commit 9975a80 deleted the default highlight on purpose),
// so the pointer is the only selection and the hint says CLICK.
//
// `debugSession` gates the F1 clause: F1 only opens the debug panel when
// debugMode_ is set (the menu row that arms it), so in a NORMAL run the empty
// craft state must not point at a key that cannot stock the bag — and the empty
// state is exactly when a player goes looking for help.
inline std::string craftHintText(bool zh, bool empty, bool debugSession) {
    if (empty) {
        std::string s = zh ? "没有可制作的配方（材料不足）"
                           : "No recipe is craftable (need more materials)";
        if (debugSession)
            s += zh ? " — 或先用 F1 调试补给"
                    : " - or stock via F1";
        return s;
    }
    return zh ? "点击制作   Esc 关闭" : "Click: craft   Esc: close";
}

// The debug panel is only reachable in a debug session (F1 is armed by the
// menu row), so its F1 clause is unconditionally TRUE — no gate needed.
inline std::string debugHintText(bool zh) {
    return zh ? "点击执行   F1/Esc 关闭" : "Click to run   F1/Esc close";
}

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

// ── Story page (opening narration; modal over the menu) ──────────────
// Draws one page of the intro: dimmed background, the page text centred, a
// page counter and the key hint. `page` is clamped by introPage(), so an
// out-of-range index can never draw a blank screen.
void drawStoryPage(sf::RenderWindow& window, const sf::Font& font,
                   bool fontOk, Lang lang, int page);

// ── Craft panel (step D; modal over the frozen run) ──────────────────
// Only recipes with ENOUGH materials are listed (`avail` =
// recipeVisibleCount(inv) — the strict, advertised rule; the empty state's
// footer offers F1's stock action, but ONLY when `debugSession` says F1 is
// actually armed — see craftHintText, which owns that promise).
// `sel`/`hover` are VISIBLE-row indices, same contract as the browser.
void drawCraftPanel(sf::RenderWindow& window, const sf::Font& font,
                    bool fontOk, Lang lang, const Inventory& inv,
                    int sel, int hover, int avail, bool debugSession);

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
                      Lang lang, bool hasSave, int hover);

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

// ── Airdrop compass (top-right): today's crate as bearing + distance ──────
// The one free HUD corner — bars own top-left, the district banner
// top-centre, the toast/hotbar the bottom — so the chip never lands on
// anything the player is already reading. The caller decides WHETHER to draw
// (Game::airdropHudVisible) and hands over the already-computed bearing:
// this function only paints, it owns no state of its own.
// `guards` (airdropGuardsLeft) only reaches the label: the line grows
// "· 2 守卫" while the sentries stand and shrinks back as they die, so the
// chip carries the map's threat in the same words the map does.
void drawAirdropIndicator(sf::RenderWindow& window, const sf::Font& font,
                          bool fontOk, Lang lang, float alpha,
                          const AirdropBearing& b, int guards);

// ── Death overlay (GameState::Dead; drawn last, no clear) ────────────
void drawDeathOverlay(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang);

// Bag panel geometry (draw + hit-test share it, so a cell cannot highlight
// somewhere a click would not land): 4 rows of 9, backpack first.
constexpr float INV_CELL = 46.f;
constexpr float INV_GAP  = 6.f;
inline float invX0() { return (WIN_W - (9.f * INV_CELL + 8.f * INV_GAP)) * 0.5f; }
inline float invY0() { return (WIN_H - (4.f * INV_CELL + 3.f * INV_GAP)) * 0.5f + 10.f; }

// Bag SLOT index (0..35) under a logical point, or -1. The drawing order is
// backpack rows first and the hotbar last, which is the same mapping
// bagSlotForCell uses for the container screen.
inline int invCellAt(float x, float y) {
    const float x0 = invX0(), y0 = invY0();
    const float pitch = INV_CELL + INV_GAP;
    if (x < x0 || x >= x0 + 9.f * pitch || y < y0 || y >= y0 + 4.f * pitch)
        return -1;
    const int col = static_cast<int>((x - x0) / pitch);
    const int row = static_cast<int>((y - y0) / pitch);
    if (col < 0 || col >= 9 || row < 0 || row >= 4)
        return -1;
    if (x - x0 - static_cast<float>(col) * pitch >= INV_CELL ||
        y - y0 - static_cast<float>(row) * pitch >= INV_CELL)
        return -1; // the gaps are dead
    const int i = row * 9 + col;
    return (i < CT_SLOTS - HOTBAR_SLOTS) ? (i + HOTBAR_SLOTS)
                                         : (i - (CT_SLOTS - HOTBAR_SLOTS));
}

// ── Inventory panel (the bag) ────────────────────────────────────────
// 27 backpack slots in three rows, the 9 hotbar slots in a fourth. The
// cursor walks all 36; Enter swaps the cursor slot with the SELECTED hotbar
// slot, which is the whole move-an-item mechanic. `selected` only ever
// indexes the hotbar — that is what makes "put the weapon on the bar" a
// decision rather than a formality.
void drawInventoryPanel(
    sf::RenderWindow& window, const sf::Font& font, bool fontOk, Lang lang,
    const Inventory& inv, int cursor, const ItemStack& held,
    sf::Vector2f mouse,
    const std::array<sf::Texture,
                     static_cast<std::size_t>(ItemType::Count)>& itemTex,
    const std::array<bool,
                     static_cast<std::size_t>(ItemType::Count)>& itemTexOk);

// ── Chest panel ──────────────────────────────────────────────────────
// Lists the container's remaining contents and the take-all/close keys.
// `chest` is read-only here: the caller owns the mutation.
// Container screen: the chest's 36 cells on top, the player's 36 below.
// `sel`/`hover` are container CELLS (0..71, see containerCellAt).
void drawChestPanel(
    sf::RenderWindow& window, const sf::Font& font, bool fontOk, Lang lang,
    const Chest& chest, const Inventory& inv, int hover, const ItemStack& held,
    sf::Vector2f mouse,
    const std::array<sf::Texture,
                     static_cast<std::size_t>(ItemType::Count)>& itemTex,
    const std::array<bool,
                     static_cast<std::size_t>(ItemType::Count)>& itemTexOk);

// ── NPC dialogue box ─────────────────────────────────────────────────
// One speaker at a time: name line, the current dialogue line, a page
// counter and the key hint. `barter` (empty unless a deal exists) is the
// caller-formatted gold row between the line and the footer — the row IS
// the promise that T executes, so it draws only when a deal exists (empty
// string = no deal: ONE fact, no flag to drift from the text). The caller
// owns the wording (the counter's trader rows and the librarian's reversed
// promise read differently); this function owns the paint.
void drawDialogue(sf::RenderWindow& window, const sf::Font& font,
                  bool fontOk, Lang lang, const NPCDialogue& d, int line,
                  const std::string& barter);

// The ONE formatter for that gold row — both barter NPCs go through it, so
// the painted promise and the key handler can never disagree on what T does
// (the handler branches on the SAME offers this formats). Empty string = no
// deal: a survivor paints nothing by construction, not by a second check
// that can be forgotten or drift from the text.
std::string dialogueBarterText(Lang lang, const NPC& n);

// ── Victory overlay (GameState::Won; drawn last, no clear) ────────────
void drawWinOverlay(sf::RenderWindow& window, const sf::Font& font,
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

