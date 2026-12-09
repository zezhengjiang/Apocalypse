#include "ui.hpp"
#include "text_cache.hpp" // cachedText + placeText
#include "ui_draw_text.hpp" // textRow / textMid (shared with ui_hud.cpp)
#include "story.hpp"        // introPage / introPageCount (narration pages)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace {

using ui_draw::textRow; // shared with ui_hud.cpp (the HUD block)
using ui_draw::textMid;
using ui_draw::textLeft; // browser rows (drawn here) + panels (ui_craft.cpp)
using ui_draw::modalDim; // browser dims (drawn here) + panels


// The three anchors below all funnel through placeText(), so every glyph in
// the save UI lands on a whole pixel — same "blur fix" as the HUD. Layout
// math may be fractional; only the final position is floored.
// Ink-top anchored, right edge at rx.
void textRight(sf::RenderWindow& window, const sf::Font& font,
               std::string_view utf8, unsigned size, sf::Color color,
               float rx, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, rx - ct.bounds.size.x - ct.bounds.position.x,
              y - ct.bounds.position.y);
    window.draw(ct.text);
}


// ── Save-browser formatting (raw SaveMeta values → display strings) ─────
// The in-game clock uses the HUD's own rule — minutes floored to 5 — so a
// slot shows the time exactly as it was on screen when it was written.
void clockOf(float tod, int& hh, int& mm) {
    const int totalMin = static_cast<int>(std::floor(tod * 1440.f));
    hh = (totalMin / 60) % 24;
    mm = (totalMin % 60 / 5) * 5;
}
int dayStamp(const std::tm& t) { // coarse day index; enough for -1/0
    return (t.tm_year + 1900) * 372 + t.tm_mon * 31 + t.tm_mday;
}
// Wall-clock epoch → "今天 14:32" / "昨天 14:32" / "10-03 14:32" (local).
std::string savedAt(long long epoch, Lang lang) {
    const bool zh = (lang == Lang::ZH);
    if (epoch <= 0)
        return zh ? "时间未知" : "time unknown";
    const std::time_t tv = static_cast<std::time_t>(epoch);
    // std::localtime rather than localtime_r: the latter is POSIX and does
    // not exist on Windows (its CRT spells it localtime_s, with the two
    // arguments in the other order), so one call was enough to stop the
    // whole build there. The pointer is copied out immediately, before the
    // second call reuses the same static buffer — this function is the only
    // caller and runs on the UI thread, so there is no concurrent writer.
    std::tm lt{};
    if (const std::tm* p = std::localtime(&tv))
        lt = *p;
    char buf[24] = {};
    const std::time_t now = std::time(nullptr);
    std::tm ln{};
    if (const std::tm* p = std::localtime(&now))
        ln = *p;
    const int delta = dayStamp(lt) - dayStamp(ln);
    if (delta == 0 || delta == -1) {
        std::strftime(buf, sizeof buf, "%H:%M", &lt);
        if (delta == 0)
            return std::string(zh ? "今天 " : "Today ") + buf;
        return std::string(zh ? "昨天 " : "Yesterday ") + buf;
    }
    std::strftime(buf, sizeof buf, "%m-%d %H:%M", &lt);
    return buf; // older: language-neutral date+time
}

// District tag → chip colour + label. The NAME comes from the slot itself;
// the tag is the modifier the HUD banner uses too (same palette family).
sf::Color tagColor(DistrictTag t) {
    switch (t) {
    case DistrictTag::Safe:   return sf::Color(110, 200, 120);
    case DistrictTag::Hazard: return sf::Color(220, 96, 72);
    case DistrictTag::Normal: break;
    }
    return sf::Color(150, 150, 160);
}
const char* tagLabel(DistrictTag t, Lang lang) {
    const bool zh = (lang == Lang::ZH);
    switch (t) {
    case DistrictTag::Safe:   return zh ? "安全区" : "Safe Zone";
    case DistrictTag::Hazard: return zh ? "污染区" : "Hazard Zone";
    case DistrictTag::Normal: break;
    }
    return zh ? "普通区" : "Normal";
}

// Aspect-FIT a texture into a box — screenshots come in whatever aspect the
// window happened to have, so the frame crops nothing and never stretches.
void drawFit(sf::RenderWindow& window, const sf::Texture& tex,
             float x, float y, float w, float h, sf::Color tint) {
    const sf::Vector2u sz = tex.getSize();
    if (sz.x == 0 || sz.y == 0)
        return;
    const float s = std::min(w / static_cast<float>(sz.x),
                             h / static_cast<float>(sz.y));
    sf::Sprite spr(tex); // rect = whole image
    spr.setScale({s, s});
    spr.setColor(tint); // texture × colour carries the fade
    spr.setPosition({x + (w - static_cast<float>(sz.x) * s) * 0.5f,
                     y + (h - static_cast<float>(sz.y) * s) * 0.5f});
    window.draw(spr);
}

} // namespace

// Nav half of the conditional main-menu list (see MainMenuEntry): wraps
// over the entries that are actually DRAWN for `hasSave`.

void drawMainMenu(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, bool hasSave, bool debugMode, int hover) {
    window.clear(sf::Color(15, 15, 25));
    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    textRow(window, font, zh ? "末日启示录" : "APOCALYPSE", 56,
            sf::Color(240, 200, 80), 140.f);

    // Order MUST match the MENU_* indices the handler switches on, and the
    // LOAD row exists ONLY while there is a slot to read (spec: never a
    // greyed-out entry — hide it). The DEBUG row is the OPPOSITE: always
    // drawn (an entry gated by the flag only it can set can never appear —
    // reported "没看到啊"): 读取存档 / 开始游戏 / 语言 / 调试模式 / 操作说明 /
    // 设置 / 退出. SEVEN rows at max now, at the legacy 256 + i×52 grid, so
    // row 6 (退出) lands at 568 and its HIT BAND ends at 614 — the two
    // footer lines therefore moved 560/596 → 620/656 (the same "the list
    // grew, the hint moved" rule the pause overlay's hint has followed
    // 570 → 620 → 690). The rows themselves keep their legacy pitch and
    // their legacy row-0 y, so nothing above row 6 shifted by a pixel.
    float y = MENU_ROW_Y0;
    // The pointer IS the selection: the row under the mouse is yellow with
    // the "> " marker, everything else is plain white. There is no default
    // selection any more — with nothing hovered, nothing is highlighted.
    const auto row = [&](int id, const char* zhS, const char* enS) {
        const bool on = (id == hover);
        std::string s = on ? "> " : "   ";
        s += zh ? zhS : enS;
        textRow(window, font, s, 28, on ? sf::Color::Yellow : sf::Color::White, y);
        y += MENU_ROW_PITCH;
    };
    if (hasSave)
        row(MENU_LOAD, "读取存档", "Load Saves");
    row(MENU_NEW_RUN, "开始游戏", "New Game");
    row(MENU_LANGUAGE, "语言：中文", "Language: English");
    row(MENU_DEBUG, "调试模式", "Debug Mode"); // UNCONDITIONAL entry
    row(MENU_HELP, "操作说明", "Controls");
    row(MENU_SETTINGS, "设置", "Settings");
    row(MENU_EXIT, "退出游戏", "Exit Game");

    textRow(window, font,
            zh ? "鼠标点击选择" : "Click to choose",
            18, sf::Color(150, 150, 150), 620.f);

    // Controls row: the quick list (C had no in-game mention at all when the
    // craft panel shipped — task 5); F1 joins it ONLY while this session is a
    // debug one. This is the SHORT reminder: the complete reference, mouse
    // semantics included, is the Controls page (MENU_HELP / PAUSE_HELP).
    std::string ctrl = zh
        ? "WASD 移动  Ctrl 疾跑  E 拾取/使用  1-9 选物  空格 攻击  C 制作  Tab 地图"
        : "WASD move  Ctrl sprint  E pickup/use  1-9 select  Space: hit  C craft  Tab map";
    if (debugMode)
        ctrl += zh ? "  F1 调试" : "  F1 debug";
    textRow(window, font, ctrl, 18, sf::Color(150, 150, 150), 656.f);
}

// ── Help / controls reference ───────────────────────────────────────────
// One page for the WHOLE control surface. It exists because the game taught
// its keys in three scattered places (the menu footer, the HUD hint, the
// craft panel) and none of them was complete: 0/背包, R/睡到天亮 and the
// mouse's right-click/double-click semantics lived only in the README.
// ── World map (Tab) ────────────────────────────────────────────────────────
// The whole 25×25-room world on one screen, because a 20 000 px map with an
// 800 px window gave the player no way to know WHERE they were: 25 district
// blocks in their own floor colours (the SAME palette the world draws, so
// the map and the ground cannot disagree), Safe/Hazard rings on the blocks
// that matter, buildings as dots, the day's supply crate as an amber box,
// the player as a crosshair on their room and the district NAME read live
// underneath. Everything is derived state —
// buildings regenerate per run and are never serialized, so there is no
// save format here (same rule as kind/condition/layout). Tab (or any key /
// a click) closes it: a reference screen, not a game state.
void drawMapPanel(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, float playerX, float playerY,
                  const std::vector<Building>& buildings, int airdropDay,
                  bool crateLive, int guardsLeft) {
    ui_draw::modalDim(window, 224);
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);

    sf::RectangleShape panel({720.f, 720.f});
    panel.setPosition({40.f, 40.f});
    panel.setFillColor(sf::Color(16, 16, 24, 250));
    panel.setOutlineColor(sf::Color(240, 200, 80, 130));
    panel.setOutlineThickness(2.f);
    window.draw(panel);

    ui_draw::textMid(window, font, zh ? "世界地图" : "WORLD MAP", 30,
                     sf::Color(240, 200, 80), WIN_W * 0.5f, 62.f);

    // 25×25 cells → 21 px each: the grid, the district read-out, the legend
    // AND the close line all have to fit INSIDE the 720 px panel — at the
    // first cut's 25 px the grid bottom (731) pushed the legend to 775 and
    // the close line to 809, i.e. OFF the 800 px window. The grid is
    // centred on the panel (137.5 + 525 = 662.5, margins 97.5 each side).
    // One rect per ROOM in its district colour (the exact districtFloorColor
    // the walk draws), then the tag rings on the 4 Safe + 4 Hazard blocks,
    // buildings, the airdrop crate and the player on top.
    constexpr float MAP_X = 137.5f, MAP_Y = 106.f, CELL = 21.f;
    constexpr int   N     = ROOMS_N;
    auto rect = [&](float x, float y, float w, float h, sf::Color c) {
        sf::RectangleShape r({w, h});
        r.setPosition({x, y});
        r.setFillColor(c);
        window.draw(r);
    };
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c)
            rect(MAP_X + c * CELL, MAP_Y + r * CELL, CELL, CELL,
                 districtFloorColor(r / 5, c / 5));

    // District grid: the 5×5 super-block seams read as blocks, not a mush.
    for (int i = 0; i <= N; i += 5) {
        rect(MAP_X + i * CELL - 1.f, MAP_Y, 2.f, N * CELL,
             sf::Color(0, 0, 0, 110));
        rect(MAP_X, MAP_Y + i * CELL - 1.f, N * CELL, 2.f,
             sf::Color(0, 0, 0, 110));
    }

    // The blocks whose tag CHANGES the rules get a ring: Safe = heal + sleep
    // + no spawns, Hazard = sprint ×2 + extra loot. The ring colour is the
    // same tagColor the save browser chips use.
    for (int br = 0; br < 5; ++br)
        for (int bc = 0; bc < 5; ++bc) {
            const DistrictTag tag = district(br, bc).tag;
            if (tag == DistrictTag::Normal)
                continue;
            sf::RectangleShape ring(
                {5.f * CELL - 2.f, 5.f * CELL - 2.f});
            ring.setPosition({MAP_X + bc * 5.f * CELL + 1.f,
                              MAP_Y + br * 5.f * CELL + 1.f});
            ring.setFillColor(sf::Color::Transparent);
            ring.setOutlineColor(tagColor(tag));
            ring.setOutlineThickness(2.f);
            window.draw(ring);
        }

    // Buildings: one dot per footprint (their room hash put them there; the
    // map owes no more truth than the world shows from above). The dot's
    // BRIGHTNESS is the room's looted state, the same `cleared` the world
    // renders as an open lid and the save carries both ways (v13's name
    // list, v21's partial block): bright = still worth entering (never
    // entered, or entered with loot left — both rooms pay), dim = you
    // carried it all off. Planning a route over the map can then skip the
    // husks without re-checking every door, and the legend names the dim
    // state so the symbol is never a silent convention.
    //
    // The spent colour is OPAQUE on purpose: the legend swatch below is the
    // SAME bytes, and a translucent dot would blend into the district floor
    // and read differently on the panel — one dim colour, both surfaces
    // (the amber crate's rule, the guard ring's rule, now this one).
    for (const Building& b : buildings) {
        const int c = std::min(N - 1, static_cast<int>(b.x / ROOM_PX));
        const int r = std::min(N - 1, static_cast<int>(b.y / ROOM_PX));
        const bool spent = b.cleared; // enterBuilding regenerates anything
                                      // else, so cleared == "nothing left"
        rect(MAP_X + c * CELL + CELL * 0.30f,
             MAP_Y + r * CELL + CELL * 0.30f, CELL * 0.4f, CELL * 0.4f,
             spent ? sf::Color(96, 96, 108)
                   : sf::Color(228, 228, 236, 235));
    }

    // The daily supply crate: one amber box on its room, drawn ABOVE the
    // building dots (it is the destination, not decoration) and UNDER the
    // player's crosshair. The spot is a pure function of `airdropDay`, so
    // the marker cannot drift from the crate chests_ actually holds — and
    // day 0 (nothing dropped yet) draws nothing at all.
    //
    // `crateLive` is the compass chip's own verdict (airdropHudVisible),
    // handed over by the caller: a crate you already emptied is not a
    // destination, so the square (and its ring) leaves the map the moment
    // the chip leaves the corner — the surface never advertises dead
    // errands, on either surface. The LEGEND keys below stay unconditional:
    // they are the vocabulary, not a state.
    //
    // …and the watch: a red ring OUTSIDE the amber box while any sentry is
    // still alive — the same red the legend names (AIRDROP_GUARD_RED), the
    // amber staying the crate itself. Drawn only from airdropGuardsLeft's
    // number, so the ring dies exactly when the last sentry does (and never
    // appears on a haven day or before the pack is revealed).
    if (airdropDay > 0 && crateLive) {
        const sf::Vector2f ap = airdropPos(airdropDay);
        const int ac = std::min(N - 1, static_cast<int>(ap.x / ROOM_PX));
        const int ar = std::min(N - 1, static_cast<int>(ap.y / ROOM_PX));
        const float ax = MAP_X + ac * CELL + CELL * 0.5f;
        const float ay = MAP_Y + ar * CELL + CELL * 0.5f;
        sf::RectangleShape crate({13.f, 13.f});
        crate.setPosition({ax - 6.5f, ay - 6.5f});
        crate.setFillColor(sf::Color(255, 170, 60));
        crate.setOutlineColor(sf::Color(52, 28, 8));
        crate.setOutlineThickness(1.5f);
        window.draw(crate);
        if (guardsLeft > 0) {
            sf::RectangleShape ring({16.f, 16.f});
            ring.setPosition({ax - 8.f, ay - 8.f});
            ring.setFillColor(sf::Color::Transparent);
            ring.setOutlineColor(AIRDROP_GUARD_RED);
            ring.setOutlineThickness(2.f);
            window.draw(ring);
        }
    }

    // The player: a crosshair on their room, drawn last so it never hides
    // under a building dot. Indoors the position is the OUTSIDE one (the
    // game state stores outX/outY there) — the map shows where you ARE.
    const int pc = std::min(N - 1, static_cast<int>(playerX / ROOM_PX));
    const int pr = std::min(N - 1, static_cast<int>(playerY / ROOM_PX));
    const float cx = MAP_X + pc * CELL + CELL * 0.5f;
    const float cy = MAP_Y + pr * CELL + CELL * 0.5f;
    rect(cx - 6.f, cy - 1.f, 12.f, 2.f, sf::Color(255, 236, 90));
    rect(cx - 1.f, cy - 6.f, 2.f, 12.f, sf::Color(255, 236, 90));

    // Read-out: the district NAME + tag under the grid, live (same
    // districtAtRoom the HUD banner uses), then the legend keys.
    const District& d = districtAtRoom(pr, pc);
    std::string line = zh ? d.nameZh : d.nameEn;
    line += " · ";
    line += tagLabel(d.tag, lang);
    ui_draw::textMid(window, font, line, 18, tagColor(d.tag),
                     WIN_W * 0.5f, MAP_Y + N * CELL + 14.f);

    // Legend: SEVEN keys on one row. The seventh (the dim "spent" building
    // dot) arrived after the guard key had already pushed the row's right
    // end to ~738 inside a panel that stops at 760, so the whole row was
    // retightened: 12 px swatch→label→next-swatch padding, first swatch at
    // 154 — every position below is sized so the WIDER (EN) label of each
    // key clears the next swatch by ≥ 5 px, and the row lands inside the
    // panel in both languages (ZH ends ~734, EN ~744; the close line below
    // keeps its 34 px band).
    const float ly = MAP_Y + N * CELL + 44.f;
    rect(154.f, ly + 4.f, 12.f, 12.f, sf::Color(255, 236, 90));
    ui_draw::textLeft(window, font, zh ? "你" : "You", 15,
                      sf::Color(232, 232, 238), 182.f, ly + 3.f);
    rect(218.f, ly + 4.f, 12.f, 12.f, sf::Color(228, 228, 236, 235));
    ui_draw::textLeft(window, font, zh ? "建筑" : "Building", 15,
                      sf::Color(232, 232, 238), 246.f, ly + 3.f);
    sf::RectangleShape sRing({12.f, 12.f});
    sRing.setPosition({324.f, ly + 4.f});
    sRing.setFillColor(sf::Color::Transparent);
    sRing.setOutlineColor(tagColor(DistrictTag::Safe));
    sRing.setOutlineThickness(2.f);
    window.draw(sRing);
    ui_draw::textLeft(window, font, zh ? "安全区" : "Safe", 15,
                      sf::Color(232, 232, 238), 352.f, ly + 3.f);
    sf::RectangleShape hRing({12.f, 12.f});
    hRing.setPosition({409.f, ly + 4.f});
    hRing.setFillColor(sf::Color::Transparent);
    hRing.setOutlineColor(tagColor(DistrictTag::Hazard));
    hRing.setOutlineThickness(2.f);
    window.draw(hRing);
    ui_draw::textLeft(window, font, zh ? "污染区" : "Hazard", 15,
                      sf::Color(232, 232, 238), 437.f, ly + 3.f);
    // The airdrop crate: the same amber box the grid draws, so the legend
    // and the marker read as ONE object.
    rect(495.f, ly + 4.f, 12.f, 12.f, sf::Color(255, 170, 60));
    ui_draw::textLeft(window, font, zh ? "空投" : "Airdrop", 15,
                      sf::Color(232, 232, 238), 523.f, ly + 3.f);
    // …and the watch: the SAME red ring the grid puts around a guarded
    // crate, so the legend names the symbol the map actually uses. Drawn
    // unconditionally like every other key — it is the vocabulary row, and
    // on a haven day the ring simply has no referent on the grid.
    sf::RectangleShape gRing({12.f, 12.f});
    gRing.setPosition({588.f, ly + 4.f});
    gRing.setFillColor(sf::Color::Transparent);
    gRing.setOutlineColor(AIRDROP_GUARD_RED);
    gRing.setOutlineThickness(2.f);
    window.draw(gRing);
    ui_draw::textLeft(window, font, zh ? "守卫" : "Guards", 15,
                      sf::Color(232, 232, 238), 616.f, ly + 3.f);
    // The emptied building: the SAME dim bytes the grid dots a cleared
    // room with (one colour, both surfaces — the amber crate's rule), so
    // "why is that dot grey?" has an answer on the row itself instead of
    // needing the README. Unconditional like every key: vocabulary, not a
    // state read of the world under it.
    rect(676.f, ly + 4.f, 12.f, 12.f, sf::Color(96, 96, 108));
    ui_draw::textLeft(window, font, zh ? "搜空" : "Spent", 15,
                      sf::Color(232, 232, 238), 704.f, ly + 3.f);

    ui_draw::textMid(window, font,
                     zh ? "任意键 / 点击 关闭" : "Any key or click: close",
                     15, sf::Color(150, 150, 150), WIN_W * 0.5f, ly + 34.f);
}

// A player who never opens the README had no in-game way to learn them.
//
// The list is a single source: this is what the keys DO today (each line
// mirrors a branch in game_input.cpp), and F1 is printed only when
// `debugMode` makes it real — the same no-dead-keys rule as the menu footer.
void drawHelpPanel(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                   Lang lang, bool debugMode) {
    ui_draw::modalDim(window, 236);
    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    // Backing panel: the reference table must be readable over a live game
    // frame, and the pause overlay's own rows must not ghost through it.
    sf::RectangleShape panel({710.f, 690.f});
    panel.setPosition({45.f, 55.f});
    panel.setFillColor(sf::Color(16, 16, 24, 250));
    panel.setOutlineColor(sf::Color(240, 200, 80, 130));
    panel.setOutlineThickness(2.f);
    window.draw(panel);

    ui_draw::textMid(window, font, zh ? "操作说明" : "CONTROLS", 34,
                     sf::Color(240, 200, 80), WIN_W * 0.5f, 84.f);

    struct Row {
        bool        header;
        const char* zhS;
        const char* enS;
    };
    // Order: what you do constantly first (move/fight), then the inventory,
    // then the world interactions. Gap lines are headers, not blank rows.
    static const Row kRows[] = {
        {true,  "移动 · 战斗",            "MOVE · FIGHT"},
        {false, "WASD / 方向键   移动",   "WASD / arrows   move"},
        {false, "Ctrl   疾跑（饥饿 > 6；污染区消耗翻倍）",
                "Ctrl   sprint (needs food > 6; ×2 cost in hazard zones)"},
        {false, "空格   挥砍（手上的武器）", "Space   swing the held weapon"},
        {true,  "物品 · 背包",            "ITEMS · BAG"},
        {false, "1..9   选择快捷栏（只有快捷栏的武器能用）",
                "1..9   select hotbar slot (only these can be used)"},
        {false, "0   背包（36 格，可把武器拖到快捷栏）",
                "0   bag (36 slots; drag a weapon onto the hotbar)"},
        {false, "C   合成（只有材料够的配方会列出）",
                "C   craft (only affordable recipes are listed)"},
        {false, "鼠标   左键整堆 · 右键半堆/放一个 · 双击聚拢",
                "Mouse   left: stack · right: half/one · double: gather"},
        {true,  "世界 · 交互",            "WORLD · INTERACT"},
        {false, "Tab   世界地图（你在哪、哪是安全区）",
                "Tab   world map (where you are, where it's safe)"},
        {false, "E   拾取 / 使用 / 交谈 / 进门 / 开箱",
                "E   pick up / use / talk / enter / open"},
        {false, "按住 E   拾取地上的掉落物",
                "Hold E   grab loot off the ground"},
        {false, "R   夜里在安全区睡到天亮（要吃饱、会消耗两条计量）",
                "R   sleep till dawn in a safe zone (fed; both meters pay)"},
        {false, "Esc   暂停 / 返回",       "Esc   pause / back"},
        {false, "M   静音",                "M   mute"},
    };
    float y = 150.f;
    for (const Row& r : kRows) {
        ui_draw::textLeft(window, font, zh ? r.zhS : r.enS,
                          r.header ? 20u : 17u,
                          r.header ? sf::Color(240, 200, 80)
                                   : sf::Color(232, 232, 238),
                          72.f, y);
        y += r.header ? 34.f : 30.f;
    }
    if (debugMode) {
        ui_draw::textLeft(window, font,
                          zh ? "F1   调试面板（仅调试局）"
                             : "F1   debug panel (debug sessions only)",
                          17u, sf::Color(232, 232, 238), 72.f, y);
        y += 30.f;
    }

    ui_draw::textMid(window, font,
                     zh ? "任意键 / 点击 返回" : "Any key or click: back",
                     16, sf::Color(150, 150, 150), WIN_W * 0.5f, y + 22.f);
}

// ── Settings screen ───────────────────────────────────────────────────────
// Three volume faders over four gameplay toggles, opened from the main menu
// and the pause list (UiModal::Settings). Every change is applied AND
// persisted inside the click/key handler (Game::settingsAdjust →
// commitOptions), which is why this drawer only ever RENDERS `o` — there is
// no OK button to forget and no local copy to reconcile.
//
// `hover` is the row under the pointer, `keyRow` the keyboard cursor. The
// pointer wins whenever it is on a row (the game's pointer-is-selection
// rule, same as every other list), so exactly ONE row is ever highlighted —
// a screenshot with the pointer parked frames the same row-free panel twice
// (inputMuted_ already forces hover to -1 for capture runs).
void drawSettings(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, const Options& o, int hover, int keyRow) {
    ui_draw::modalDim(window, 236);
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);

    // Backing panel: the same slab the Help page uses, sized to the seven
    // rows (last band ends 568) plus the title and the close line.
    sf::RectangleShape panel({710.f, 540.f});
    panel.setPosition({45.f, 90.f});
    panel.setFillColor(sf::Color(16, 16, 24, 250));
    panel.setOutlineColor(sf::Color(240, 200, 80, 130));
    panel.setOutlineThickness(2.f);
    window.draw(panel);

    ui_draw::textMid(window, font, zh ? "设置" : "SETTINGS", 34,
                     sf::Color(240, 200, 80), WIN_W * 0.5f, 118.f);

    auto rect = [&](float x, float y, float w, float h, sf::Color c) {
        sf::RectangleShape r({w, h});
        r.setPosition({x, y});
        r.setFillColor(c);
        window.draw(r);
    };

    static const char* kZh[SET_ROWS] = {
        "主音量", "音效音量", "环境音量",
        "语言",   "屏幕震动", "走动自动拾取", "开箱方式",
    };
    static const char* kEn[SET_ROWS] = {
        "Master volume", "Sound effects", "Ambience",
        "Language",      "Screen shake",  "Walk-over pickup", "Chest looting",
    };

    for (int i = 0; i < SET_ROWS; ++i) {
        const float top = SET_ROW_Y0 + static_cast<float>(i) * SET_ROW_PITCH -
                          6.f; // the SAME band settingsRowAt hit-tests
        const bool on = hover >= 0 ? i == hover : i == keyRow;
        if (on)
            rect(60.f, top + 2.f, 680.f, 48.f, sf::Color(255, 236, 90, 30));
        const sf::Color ink =
            on ? sf::Color::Yellow : sf::Color(232, 232, 238);
        ui_draw::textLeft(window, font, zh ? kZh[i] : kEn[i], 20, ink, 78.f,
                          top + 14.f);

        // Value column: the three faders draw a TRACK with a knob at the
        // value, the four toggles a word. Same x for both so the column
        // reads as one, and the number sits at the far right where a fader's
        // knob can never cover it.
        if (i <= 2) {
            const int v = (i == 0) ? o.master : (i == 1) ? o.sfx : o.amb;
            const float kx =
                SET_TRACK_X0 +
                (SET_TRACK_X1 - SET_TRACK_X0) * (static_cast<float>(v) / 100.f);
            rect(SET_TRACK_X0, top + 24.f, SET_TRACK_X1 - SET_TRACK_X0, 6.f,
                 sf::Color(70, 70, 84));
            rect(SET_TRACK_X0, top + 24.f, kx - SET_TRACK_X0, 6.f,
                 sf::Color(240, 200, 80, on ? 255 : 170));
            sf::CircleShape knob(8.f);
            knob.setOrigin({8.f, 8.f});
            knob.setPosition({kx, top + 27.f});
            knob.setFillColor(ink);
            window.draw(knob);
            char num[8];
            std::snprintf(num, sizeof num, "%d", v);
            ui_draw::textLeft(window, font, num, 16, ink, 660.f, top + 16.f);
            continue;
        }

        const char* val = "";
        if (i == 3)
            val = o.lang == Lang::ZH ? (zh ? "中文" : "Chinese")
                                     : (zh ? "英文" : "English");
        else if (i == 4)
            val = o.shake ? (zh ? "开" : "On") : (zh ? "关" : "Off");
        else if (i == 5)
            val = o.autoPickup ? (zh ? "开" : "On") : (zh ? "关" : "Off");
        else
            val = o.chestMode == CHEST_MODE_AUTO
                      ? (zh ? "一键全取" : "Take all")
                      : (zh ? "打开面板" : "Panel");
        ui_draw::textLeft(window, font, val, 16, ink, 660.f, top + 16.f);
    }

    ui_draw::textMid(window, font,
                     zh ? "点击行调整 · 点击空白处或按 Esc 返回"
                        : "Click a row to change · click blank or Esc: back",
                     15, sf::Color(150, 150, 150), WIN_W * 0.5f, 596.f);
}

// ── Save-slot browser ───────────────────────────────────────────────────
// TotK-shaped: a newest-first list on the left (thumbnail · location ·
// status · save time) and a large preview of the SELECTED slot on the right.
// Everything is drawn from the BrowserSlot views Game built at open time —
// this function does no I/O, no parsing and no allocation beyond the
// cachedText() cache keys for the fixed-format lines.
void drawLoadBrowser(sf::RenderWindow& window, const sf::Font& font,
                     bool fontOk, Lang lang,
                     const std::vector<BrowserSlot>& slots, int sel,
                     int hover) {
    // Modal dim first: it must appear even if the font failed, otherwise
    // opening the browser over the pause menu has no visible feedback.
    // 228 + near-opaque rows: the list sits on TOP of a real background, so
    // the menu/pause text underneath can never fight the save rows for
    // attention (at 175 it ghosted straight through the first row).
    modalDim(window, 228);

    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);
    const sf::Color gold(240, 200, 80);
    const sf::Color white(235, 235, 235);
    const sf::Color grey(155, 155, 165);

    // ── Header: title left, slot counter right (same count the [ui] log
    //    line prints when the browser opens).
    textLeft(window, font, zh ? "读取存档" : "Load Saves", 34, gold,
             BR_ROW_X, 84.f);
    char cnt[32];
    std::snprintf(cnt, sizeof cnt, zh ? "存档 %zu/%d" : "Saves %zu/%d",
                  slots.size(), BR_MAX_ROWS);
    textRight(window, font, cnt, 16, grey, BR_PREV_X + BR_PREV_W, 96.f);

    if (slots.empty()) {
        // Reached only on a race (the store was cleared between the click
        // and this frame) — say so and let Esc take the player back.
        textMid(window, font, zh ? "没有可读取的存档" : "No saves yet",
                26, white, WIN_W * 0.5f, 330.f);
        textMid(window, font, zh ? "Esc 返回" : "Esc: back", 16, grey,
                WIN_W * 0.5f, 384.f);
        return;
    }

    // The preview shows the row under the pointer; with nothing hovered it
    // keeps the last one it showed (sel), which is stable rather than blank.
    const int shown = (hover >= 0) ? hover : sel;
    const auto& b = slots[static_cast<std::size_t>(
        std::clamp(shown, 0, static_cast<int>(slots.size()) - 1))];

    // ── Rows ──
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const BrowserSlot& s = slots[i];
        // Pointer = selection (no default highlight on row 0).
        const bool isHover = (static_cast<int>(i) == hover);
        const bool isSel   = isHover;
        const float x = BR_ROW_X;
        const float y = BR_ROW_Y0 + static_cast<float>(i) * BR_ROW_H;

        sf::RectangleShape box({BR_ROW_W, BR_ROW_BOX});
        box.setPosition({x, y});
        // Near-opaque fills: the rows are the CONTENT of this modal, the
        // dimmed list behind them is context only.
        if (isSel)
            box.setFillColor(sf::Color(48, 48, 64, 250));
        else if (isHover)
            box.setFillColor(sf::Color(38, 38, 50, 246));
        else
            box.setFillColor(sf::Color(24, 24, 34, 242));
        box.setOutlineThickness(isSel ? 2.f : 1.f);
        box.setOutlineColor(isSel ? gold : sf::Color(78, 78, 92, 190));
        window.draw(box);

        if (isSel) { // gold rail on the selected row's left edge
            sf::RectangleShape rail({4.f, BR_ROW_BOX});
            rail.setPosition({x, y});
            rail.setFillColor(gold);
            window.draw(rail);
        }

        // Thumbnail frame + aspect-fit screenshot (or a placeholder panel).
        const float tx = x + BR_ROW_PAD;
        const float ty = y + (BR_ROW_BOX - BR_THUMB_H) * 0.5f;
        sf::RectangleShape frame({BR_THUMB_W, BR_THUMB_H});
        frame.setPosition({tx, ty});
        frame.setFillColor(sf::Color(12, 12, 18));
        frame.setOutlineThickness(1.f);
        frame.setOutlineColor(isSel ? gold : sf::Color(60, 60, 72));
        window.draw(frame);
        if (s.thumbOk)
            drawFit(window, s.thumb, tx + 1.f, ty + 1.f,
                    BR_THUMB_W - 2.f, BR_THUMB_H - 2.f,
                    isSel ? sf::Color::White : sf::Color(190, 190, 190));
        else
            textMid(window, font, zh ? "无截图" : "No preview", 11,
                    sf::Color(120, 120, 132), tx + BR_THUMB_W * 0.5f,
                    ty + BR_THUMB_H * 0.5f - 7.f);

        // Text column: location, status, save time — three ink rows.
        const float cx = x + BR_TEXT_X;
        textLeft(window, font,
                 s.district.empty() ? tagLabel(s.tag, lang) : s.district,
                 19, isSel ? gold : white, cx, y + 6.f);

        int hh = 0, mm = 0;
        clockOf(s.timeOfDay, hh, mm);
        const int hp = static_cast<int>(std::lround(s.health * STAT_DISPLAY_SCALE));
        const int hg = static_cast<int>(std::lround(s.hunger * STAT_DISPLAY_SCALE));
        char status[96];
        if (zh)
            std::snprintf(status, sizeof status,
                          "第 %d 天 · %02d:%02d · HP %d · 饥饿 %d",
                          s.day, hh, mm, hp, hg);
        else
            std::snprintf(status, sizeof status,
                          "Day %d · %02d:%02d · HP %d · Hunger %d",
                          s.day, hh, mm, hp, hg);
        textLeft(window, font, status, 13, isSel ? white : grey, cx,
                 y + 30.f);

        const std::string when = savedAt(s.epoch, lang);
        textLeft(window, font, when, 12, sf::Color(128, 128, 140), cx,
                 y + 47.f);
    }

    // ── Preview column: the selected slot, larger ──
    const float px = BR_PREV_X, py = BR_PREV_Y;
    sf::RectangleShape pv({BR_PREV_W, BR_PREV_H});
    pv.setPosition({px, py});
    pv.setFillColor(sf::Color(12, 12, 18));
    pv.setOutlineThickness(2.f);
    pv.setOutlineColor(gold);
    window.draw(pv);
    if (b.thumbOk)
        drawFit(window, b.thumb, px + 4.f, py + 4.f, BR_PREV_W - 8.f,
                BR_PREV_H - 8.f, sf::Color::White);
    else { // placeholder: framed panel + one honest line
        sf::RectangleShape inner({BR_PREV_W - 24.f, BR_PREV_H - 24.f});
        inner.setPosition({px + 12.f, py + 12.f});
        inner.setFillColor(sf::Color(20, 20, 28));
        inner.setOutlineThickness(1.f);
        inner.setOutlineColor(sf::Color(55, 55, 66));
        inner.setOutlineThickness(1.f);
        window.draw(inner);
        textMid(window, font, zh ? "该存档没有截图" : "No screenshot", 16,
                sf::Color(125, 125, 137), px + BR_PREV_W * 0.5f,
                py + BR_PREV_H * 0.5f - 9.f);
    }

    // Location + tag chip
    const float dx = px;
    float dy = py + BR_PREV_H + 20.f;
    textLeft(window, font,
             b.district.empty() ? tagLabel(b.tag, lang) : b.district,
             22, gold, dx, dy);
    dy += 32.f;
    sf::RectangleShape chip({10.f, 10.f});
    chip.setPosition({dx, dy + 3.f});
    chip.setFillColor(tagColor(b.tag));
    window.draw(chip);
    textLeft(window, font, tagLabel(b.tag, lang), 14, tagColor(b.tag),
             dx + 18.f, dy);
    dy += 28.f;

    int hh = 0, mm = 0;
    clockOf(b.timeOfDay, hh, mm);
    char l1[64];
    if (zh)
        std::snprintf(l1, sizeof l1, "第 %d 天 · %02d:%02d", b.day, hh, mm);
    else
        std::snprintf(l1, sizeof l1, "Day %d · %02d:%02d", b.day, hh, mm);
    textLeft(window, font, l1, 16, white, dx, dy);
    dy += 26.f;

    char l2[64];
    if (zh)
        std::snprintf(l2, sizeof l2, "生命 %d    饥饿 %d",
                      static_cast<int>(std::lround(b.health * STAT_DISPLAY_SCALE)),
                      static_cast<int>(std::lround(b.hunger * STAT_DISPLAY_SCALE)));
    else
        std::snprintf(l2, sizeof l2, "Health %d    Hunger %d",
                      static_cast<int>(std::lround(b.health * STAT_DISPLAY_SCALE)),
                      static_cast<int>(std::lround(b.hunger * STAT_DISPLAY_SCALE)));
    textLeft(window, font, l2, 16, white, dx, dy);
    dy += 26.f;

    textLeft(window, font, savedAt(b.epoch, lang), 14, grey, dx, dy);

    // ── Hint ── (bottom row; kept clear of the toast band at 678..706)
    textMid(window, font,
            zh ? "点击选择读取   Esc 返回"
               : "Click: load   Esc: back",
            16, sf::Color(150, 150, 150), WIN_W * 0.5f, 736.f);
}

// ── Return-to-title confirm ─────────────────────────────────────────────
// A modal panel over the pause overlay, styled like the death overlay's
// heavy dim + the pause menu's gold-on-dark panel language: shadow, panel,
// gold hairline, two buttons. Nothing outside this panel receives input
// while it is up (Game::handleModalKey owns every key).
void drawConfirmDialog(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang, int hover) {
    // Darker than the pause dim behind it (160) and pixel-wide, so the
    // dialog is unambiguously the only live surface.
    modalDim(window, 195);

    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    sf::RectangleShape shadow({CF_W, CF_H}); // drop shadow, offset +4/+4
    shadow.setPosition({CF_X + 4.f, CF_Y + 4.f});
    shadow.setFillColor(sf::Color(0, 0, 0, 150));
    window.draw(shadow);

    sf::RectangleShape panel({CF_W, CF_H});
    panel.setPosition({CF_X, CF_Y});
    panel.setFillColor(sf::Color(18, 18, 26, 246));
    panel.setOutlineThickness(2.f);
    panel.setOutlineColor(sf::Color(240, 200, 80));
    window.draw(panel);

    textMid(window, font, zh ? "返回主菜单？" : "Return to title?", 34,
            sf::Color(240, 200, 80), WIN_W * 0.5f, 300.f);
    textMid(window, font,
            zh ? "未保存的进度将丢失" : "Unsaved progress will be lost",
            20, sf::Color(228, 228, 228), WIN_W * 0.5f, 356.f);

    const char* labelsZh[2] = {"确认", "取消"};
    const char* labelsEn[2] = {"Confirm", "Cancel"};
    const float xs[2] = {CF_BTN_0X, CF_BTN_1X};
    for (int i = 0; i < 2; ++i) {
        const bool on = (hover == i); // pointer only, no default button
        sf::RectangleShape btn({CF_BTN_W, CF_BTN_H});
        btn.setPosition({xs[i], CF_BTN_Y});
        btn.setFillColor(on ? sf::Color(240, 200, 80)
                            : sf::Color(34, 34, 46, 240));
        btn.setOutlineThickness(2.f);
        btn.setOutlineColor(on ? sf::Color(255, 236, 170)
                               : sf::Color(110, 110, 124));
        window.draw(btn);
        textMid(window, font, zh ? labelsZh[i] : labelsEn[i], 20,
                on ? sf::Color(20, 20, 26) : sf::Color(235, 235, 235),
                xs[i] + CF_BTN_W * 0.5f, CF_BTN_Y + 11.f);
    }

    textMid(window, font,
            zh ? "点击确认   Esc 取消"
               : "Click: confirm   Esc: cancel",
            14, sf::Color(150, 150, 150), WIN_W * 0.5f, 478.f);
}

// ── Story page (opening narration) ─────────────────────────────────────
// One page, centred, over a heavy dim so the menu behind it reads as "paused
// world" rather than competing for attention. The page counter tells the
// player the sequence is finite (a cutscene with no visible end is the thing
// people instinctively skip), and the hint names the skip.
//
// Every string here is UI copy already covered by the font gate, and the
// page index is clamped by introPage(), so no out-of-range state can draw a
// blank screen.
void drawStoryPage(sf::RenderWindow& window, const sf::Font& font,
                   bool fontOk, Lang lang, int page) {
    modalDim(window, 226);
    if (!fontOk)
        return;

    const StoryPage& p = introPage(page);
    const char* text = (lang == Lang::ZH) ? p.zh : p.en;

    // Page text: one centred line, size chosen per language because CJK
    // glyphs are ~2x the advance of Latin at the same size.
    const unsigned bodySize = (lang == Lang::ZH) ? 20u : 18u;
    textMid(window, font, text, bodySize, sf::Color(238, 238, 244),
            WIN_W * 0.5f, 360.f);

    // Counter: "1 / 4" — finite sequences get finished.
    const std::string counter = std::to_string(page + 1) + " / " +
                                std::to_string(introPageCount());
    textMid(window, font, counter, 14, sf::Color(140, 146, 160),
            WIN_W * 0.5f, 430.f);

    // Hint: Enter advances, Esc skips. On the last page Enter STARTS the run,
    // and the hint says so — the contract must be readable, not surprising.
    const bool last = (page + 1) >= introPageCount();
    const char* hint = last
        ? (lang == Lang::ZH ? "任意键开始  ·  Esc 跳过"
                            : "Any key: begin   ·   Esc: skip")
        : (lang == Lang::ZH ? "任意键继续  ·  Esc 跳过"
                            : "Any key: next   ·   Esc: skip");
    textMid(window, font, hint, 14, sf::Color(190, 176, 120),
            WIN_W * 0.5f, 500.f);
}

// ── NPC dialogue box ───────────────────────────────────────────────────
// A bottom-anchored panel (so it never covers the NPC the player is looking
// at), heavy dim behind it, name in the accent colour, the line centred, and
// a counter + key hint. The line is clamped by the caller, so an out-of-range
// cursor cannot draw empty space.
// The ONE formatter for that gold row — both barter NPCs go through it, so
// the painted promise and the key handler can never disagree on what T does
// (the handler branches on the SAME offers this formats). Empty string = no
// deal: a survivor paints nothing by construction, not by a second check
// that can be forgotten or drift from the text.
std::string dialogueBarterText(Lang lang, const NPC& n) {
    const bool zh = (lang == Lang::ZH);
    const auto itemName = [&](ItemType t) {
        const ItemDef& d = itemDef(t);
        return zh ? d.nameZh : d.nameEn;
    };
    // The arrow always reads "what leaves your bag → what enters it", so the
    // trader's materials-out and the librarian's book-out line up visually.
    const auto row = [&](int fromCount, ItemType from, int toCount,
                         ItemType to) {
        return (zh ? std::string("T 交易：") : std::string("T trade: ")) +
               std::to_string(fromCount) + " " + itemName(from) + " → " +
               std::to_string(toCount) + " " + itemName(to);
    };
    if (const ShopTrade t = npcTradeOffer(n); t.valid)
        return row(t.payCount, t.pay, t.getCount, t.get);
    if (const ShopTrade l = librarianTradeOffer(n); l.valid)
        return row(l.payCount, l.pay, l.getCount, l.get);
    return {};
}

void drawDialogue(sf::RenderWindow& window, const sf::Font& font,
                  bool fontOk, Lang lang, const NPCDialogue& d, int line,
                  const std::string& barter) {
    modalDim(window, 200);
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);
    const int idx = (line < 0) ? 0 : (line >= d.lineCount ? d.lineCount - 1 : line);

    const float boxY = 520.f;
    const float boxH = 150.f;
    sf::RectangleShape box({WIN_W - 120.f, boxH});
    box.setPosition({60.f, boxY});
    box.setFillColor(sf::Color(18, 22, 30, 235));
    box.setOutlineColor(sf::Color(120, 210, 230, 200));
    box.setOutlineThickness(2.f);
    window.draw(box);

    textLeft(window, font, zh ? d.nameZh : d.nameEn, 20,
             sf::Color(140, 220, 235), 84.f, boxY + 16.f);

    textMid(window, font, zh ? d.linesZh[idx] : d.linesEn[idx], 18,
            sf::Color(232, 236, 240), WIN_W * 0.5f, boxY + 58.f);

    // The barter row: GOLD, and nothing else in this box is (name cyan,
    // line white, counter/footer grey) — so the colour alone says "this
    // line is a deal". It carries its own key ("T"), so the box promises
    // what the press does (rule 1), and it draws ONLY when the formatter
    // returned a deal: a survivor's dialogue never shows a trade it can't
    // honour (the content gate's A/B pins both halves). The wording is the
    // formatter's — the trader asks for materials, the librarian's promise
    // runs the other way (hand over a book, take bread back).
    if (!barter.empty()) {
        textLeft(window, font, barter, 14, sf::Color(255, 214, 110), 84.f,
                 boxY + 90.f);
    }

    const std::string counter = std::to_string(idx + 1) + " / " +
                                std::to_string(d.lineCount);
    textMid(window, font, counter, 13, sf::Color(130, 140, 155),
            WIN_W - 84.f, boxY + 16.f);

    // The last page PROMISES what Enter now actually does (it closes): the
    // earlier version promised "end" and then wrapped back to line 1, which
    // is how a survivor ended up repeating themselves forever.
    const bool last = (idx + 1) >= d.lineCount;
    textMid(window, font,
            zh ? (last ? "按下任意键结束" : "任意键 继续   Esc 关闭")
               : (last ? "Press any key to end"
                      : "Any key: next   Esc: close"),
            15, last ? sf::Color(240, 210, 120) : sf::Color(150, 160, 175),
            WIN_W * 0.5f, boxY + boxH - 30.f);
}

// ── Container screen: chest above, the player's bag below ──────────────
// The Minecraft layout, and the reason it works: both halves are the SAME
// grid, so moving something is a two-click gesture (click it in the chest,
// click a free cell in the bag) rather than a modal round trip. Cell
// geometry is ui.hpp's containerCellAt(), shared with the hover and click
// tests — the highlight and the click can never disagree.
//
// The chest is a flat list of single items (one per cell) while the bag is
// 36 stacks; that asymmetry is real and is why the two halves are drawn from
// different sources but with identical cells.
void drawChestPanel(
    sf::RenderWindow& window, const sf::Font& font, bool fontOk, Lang lang,
    const Chest& chest, const Inventory& inv, int hover, const ItemStack& held,
    sf::Vector2f mouse,
    const std::array<sf::Texture,
                     static_cast<std::size_t>(ItemType::Count)>& itemTex,
    const std::array<bool,
                     static_cast<std::size_t>(ItemType::Count)>& itemTexOk) {
    modalDim(window, 210);
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);
    const float x0 = ctX0();

    // One cell: outline (cursor > hover > plain), icon, count.
    const auto cell = [&](float cx, float cy, ItemType t, int count, bool isSel,
                          bool isHover, bool hotbarRow) {
        sf::RectangleShape box({CT_CELL, CT_CELL});
        box.setPosition({cx, cy});
        box.setFillColor(sf::Color(26, 24, 20, 235));
        box.setOutlineThickness(isSel ? 2.5f : 1.f);
        box.setOutlineColor(isSel   ? sf::Color(255, 214, 110)
                            : isHover ? sf::Color(210, 190, 140)
                            : hotbarRow ? sf::Color(150, 130, 70)
                                        : sf::Color(96, 90, 78));
        window.draw(box);
        if (count <= 0)
            return;
        const std::size_t ti = static_cast<std::size_t>(t);
        if (itemTexOk[ti]) {
            const sf::Vector2u sz = itemTex[ti].getSize();
            const float inner = CT_CELL - 8.f;
            const float sc = std::min(inner / static_cast<float>(sz.x),
                                      inner / static_cast<float>(sz.y));
            sf::Sprite spr(itemTex[ti]);
            spr.setScale({sc, sc});
            spr.setPosition({cx + (CT_CELL - static_cast<float>(sz.x) * sc) * 0.5f,
                             cy + (CT_CELL - static_cast<float>(sz.y) * sc) * 0.5f});
            window.draw(spr);
        } else {
            const ItemDef& d = itemDef(t);
            sf::RectangleShape sq({CT_CELL - 14.f, CT_CELL - 14.f});
            sq.setPosition({cx + 7.f, cy + 7.f});
            sq.setFillColor(d.color);
            window.draw(sq);
        }
        if (count > 1) {
            const std::string c = std::to_string(count);
            textLeft(window, font, c, 12, sf::Color(245, 240, 225),
                     cx + CT_CELL - 4.f - static_cast<float>(c.size()) * 6.f,
                     cy + CT_CELL - 15.f);
        }
    };

    // ── Chest half ──
    textMid(window, font, zh ? "木箱" : "Chest", 17, sf::Color(240, 210, 120),
            WIN_W * 0.5f, CT_TOP_Y - 30.f);
    for (int i = 0; i < CT_SLOTS; ++i) {
        const int row = i / CT_COLS, col = i % CT_COLS;
        const float cx = x0 + static_cast<float>(col) * (CT_CELL + CT_GAP);
        const float cy = CT_TOP_Y + static_cast<float>(row) * (CT_CELL + CT_GAP);
        const ItemStack& cs = chest.slots[static_cast<std::size_t>(i)];
        cell(cx, cy, cs.type, cs.count, i == hover, i == hover, false);
    }

    // ── Player half ──
    textMid(window, font, zh ? "背包" : "Inventory", 17, sf::Color(200, 200, 190),
            WIN_W * 0.5f, CT_BOT_Y - 30.f);
    for (int i = 0; i < CT_SLOTS; ++i) {
        const int row = i / CT_COLS, col = i % CT_COLS;
        const float cx = x0 + static_cast<float>(col) * (CT_CELL + CT_GAP);
        const float cy = CT_BOT_Y + static_cast<float>(row) * (CT_CELL + CT_GAP);
        const int slotIdx = bagSlotForCell(CT_SLOTS + i);
        const ItemStack& st = inv.slots[static_cast<std::size_t>(slotIdx)];
        cell(cx, cy, st.type, st.count, (CT_SLOTS + i) == hover,
             (CT_SLOTS + i) == hover, row == CT_ROWS - 1);
    }

    // ── Description of whatever the cursor is on ──
    std::string desc;
    if (hover >= 0 && hover < CT_SLOTS) {
        const ItemStack& cs = chest.slots[static_cast<std::size_t>(hover)];
        if (cs.count > 0) {
            const ItemDef& d = itemDef(cs.type);
            desc = (zh ? d.nameZh : d.nameEn);
            if (cs.count > 1)
                desc += " ×" + std::to_string(cs.count);
            if (const std::string chip = craftRowStats(zh, d); !chip.empty())
                desc += "   " + chip;
        }
    } else if (hover >= CT_SLOTS && hover < 2 * CT_SLOTS) {
        const int slotIdx = bagSlotForCell(hover);
        const ItemStack& st = inv.slots[static_cast<std::size_t>(slotIdx)];
        if (st.count > 0) {
            const ItemDef& d = itemDef(st.type);
            desc = (zh ? d.nameZh : d.nameEn);
            if (st.count > 1)
                desc += " ×" + std::to_string(st.count);
            if (const std::string chip = craftRowStats(zh, d); !chip.empty())
                desc += "   " + chip;
        }
    }
    if (desc.empty())
        desc = zh ? "（空格）" : "(empty cell)";
    textMid(window, font, desc, 15, sf::Color(232, 226, 210), WIN_W * 0.5f,
            CT_BOT_Y + CT_ROWS * (CT_CELL + CT_GAP) + 16.f);

    textMid(window, font,
            zh ? "左键 取/放整堆   右键 取半/放一个   快速双击 聚拢整摞   Esc 关闭"
               : "Left: take/place all   Right: half/one   Double-click: gather   Esc: close",
            13, sf::Color(160, 150, 128), WIN_W * 0.5f,
            CT_BOT_Y + CT_ROWS * (CT_CELL + CT_GAP) + 42.f);

    // The stack on the cursor (Minecraft's "in hand"), drawn LAST at the
    // pointer so it is never hidden behind the grid it came from.
    if (held.count > 0) {
        const std::size_t ti = static_cast<std::size_t>(held.type);
        if (itemTexOk[ti]) {
            const sf::Vector2u ts = itemTex[ti].getSize();
            const float sc = 24.f / static_cast<float>(std::max(ts.x, ts.y));
            sf::Sprite spr(itemTex[ti]);
            spr.setScale({sc, sc});
            spr.setPosition({mouse.x + 10.f, mouse.y + 10.f});
            window.draw(spr);
        }
        if (held.count > 1) {
            const std::string c = std::to_string(held.count);
            textLeft(window, font, c, 12, sf::Color(255, 240, 200),
                     mouse.x + 34.f, mouse.y + 26.f);
        }
    }
}


// ── Inventory panel (the bag) ──────────────────────────────────────────
// 4 rows of 9: rows 0-2 are the backpack (slots 9-35), row 3 is the hotbar
// (slots 0-8) drawn with its own border and the `selected` marker, so the
// difference between "I own it" and "I can use it" is visible at a glance.
void drawInventoryPanel(
    sf::RenderWindow& window, const sf::Font& font, bool fontOk, Lang lang,
    const Inventory& inv, int cursor, const ItemStack& held, sf::Vector2f mouse,
    const std::array<sf::Texture,
                     static_cast<std::size_t>(ItemType::Count)>& itemTex,
    const std::array<bool,
                     static_cast<std::size_t>(ItemType::Count)>& itemTexOk) {
    modalDim(window, 215);
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);

    // Geometry comes from ui.hpp (invX0/invY0/INV_CELL): the hit-test and the
    // drawing must agree pixel for pixel or clicks land on the wrong cell.
    constexpr float SLOT = INV_CELL;
    constexpr float GAP  = INV_GAP;
    constexpr int COLS = 9;
    const float x0 = invX0();
    const float y0 = invY0();

    textMid(window, font, zh ? "背包" : "Inventory", 20,
            sf::Color(226, 220, 200), WIN_W * 0.5f, y0 - 46.f);

    for (int i = 0; i < INV_SLOTS; ++i) {
        // Slot order on screen: backpack (9..35) first, hotbar (0..8) last,
        // so the bar physically sits where it sits in-game.
        const int row = (i < BACKPACK_SLOTS) ? (i / COLS) : 3;
        const int col = (i < BACKPACK_SLOTS) ? (i % COLS) : (i - BACKPACK_SLOTS);
        const int slotIdx = (i < BACKPACK_SLOTS) ? (i + HOTBAR_SLOTS) : i - BACKPACK_SLOTS;

        const float sx = x0 + static_cast<float>(col) * (SLOT + GAP);
        const float sy = y0 + static_cast<float>(row) * (SLOT + GAP);
        const bool isHotbar = (row == 3);
        // Pointer = selection: `cursor` is now just "which slot did the mouse
        // last touch" (kept for the name line); the OUTLINE follows the
        // pointer so there is never a default highlighted cell.
        const bool isCursor = false;

        sf::RectangleShape cell({SLOT, SLOT});
        cell.setPosition({sx, sy});
        cell.setFillColor(sf::Color(26, 26, 34, 235));
        cell.setOutlineThickness(isCursor ? 3.f : 1.f);
        cell.setOutlineColor(isCursor ? sf::Color(255, 214, 110)
                                      : (isHotbar ? sf::Color(150, 130, 70)
                                                  : sf::Color(90, 90, 104)));
        window.draw(cell);

        const ItemStack& st = inv.slots[static_cast<std::size_t>(slotIdx)];
        if (st.count > 0) {
            const std::size_t ti = static_cast<std::size_t>(st.type);
            if (itemTexOk[ti]) {
                const sf::Vector2u sz = itemTex[ti].getSize();
                const float inner = SLOT - 10.f;
                const float sc = std::min(inner / static_cast<float>(sz.x),
                                          inner / static_cast<float>(sz.y));
                sf::Sprite spr(itemTex[ti]);
                spr.setScale({sc, sc});
                spr.setPosition({sx + (SLOT - static_cast<float>(sz.x) * sc) * 0.5f,
                                 sy + (SLOT - static_cast<float>(sz.y) * sc) * 0.5f});
                window.draw(spr);
            } else {
                const ItemDef& d = itemDef(st.type);
                sf::RectangleShape sq({SLOT - 16.f, SLOT - 16.f});
                sq.setPosition({sx + 8.f, sy + 8.f});
                sq.setFillColor(d.color);
                window.draw(sq);
            }
            if (st.count > 1) {
                const std::string n = std::to_string(st.count);
                textLeft(window, font, n, 13, sf::Color(240, 240, 230),
                         sx + SLOT - 6.f - static_cast<float>(n.size()) * 7.f,
                         sy + SLOT - 18.f);
            }
            // A weapon's remaining life, only while it is worth showing.
            const ItemDef& d = itemDef(st.type);
            if (d.category == ItemCategory::Weapon && d.durability > 0) {
                const float frac = std::clamp(
                    static_cast<float>(st.durability) /
                        static_cast<float>(d.durability), 0.f, 1.f);
                sf::RectangleShape bar({(SLOT - 12.f) * frac, 3.f});
                bar.setPosition({sx + 6.f, sy + SLOT - 6.f});
                bar.setFillColor(frac > 0.35f ? sf::Color(140, 210, 120)
                                              : sf::Color(230, 120, 90));
                window.draw(bar);
            }
        }
        // The hotbar's live cursor marker (what E/Space act on).
        if (isHotbar && slotIdx == inv.selected) {
            sf::RectangleShape dot({6.f, 6.f});
            dot.setPosition({sx + SLOT * 0.5f - 3.f, sy - 4.f});
            dot.setFillColor(sf::Color(255, 214, 110));
            window.draw(dot);
        }
    }

    // Name of the slot under the cursor, so a grid of icons stays legible.
    {
        const ItemStack& st = inv.slots[static_cast<std::size_t>(cursor)];
        std::string line;
        if (st.count > 0) {
            const ItemDef& d = itemDef(st.type);
            line = zh ? d.nameZh : d.nameEn;
            if (const std::string chip = craftRowStats(zh, d); !chip.empty())
                line += "   " + chip;
        } else {
            line = zh ? "（空）" : "(empty)";
        }
        textMid(window, font, line, 16, sf::Color(226, 220, 200),
                WIN_W * 0.5f, y0 + 4.f * (SLOT + GAP) + 26.f);
    }

    textMid(window, font,
            zh ? "左键 取/放   右键 取半/放一个   快速双击 聚拢整摞   0/Esc 关闭"
               : "Left: take/place   Right: half/one   Double-click: gather   0/Esc: close",
            14, sf::Color(160, 160, 172), WIN_W * 0.5f,
            y0 + 4.f * (SLOT + GAP) + 54.f);

    // Carried stack, drawn last at the pointer (same rule as the container).
    if (held.count > 0) {
        const std::size_t ti = static_cast<std::size_t>(held.type);
        if (itemTexOk[ti]) {
            const sf::Vector2u ts = itemTex[ti].getSize();
            const float sc = 24.f / static_cast<float>(std::max(ts.x, ts.y));
            sf::Sprite spr(itemTex[ti]);
            spr.setScale({sc, sc});
            spr.setPosition({mouse.x + 10.f, mouse.y + 10.f});
            window.draw(spr);
        }
        if (held.count > 1) {
            const std::string c = std::to_string(held.count);
            textLeft(window, font, c, 12, sf::Color(255, 240, 200),
                     mouse.x + 34.f, mouse.y + 26.f);
        }
    }
}
