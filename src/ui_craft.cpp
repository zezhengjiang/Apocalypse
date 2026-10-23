// ── Row-list panels: crafting + debug (split out of ui.cpp, same batch ────
// they crossed ui.cpp's ~600-line ceiling together). Both share the CL_*
// geometry, panelRowFirst's sliding window and the two-integer selection
// model; the shared text/modal helpers live in ui_draw_text.hpp, so this TU
// and ui.cpp place every glyph through the SAME code (pixels: gold board =
// craft, cyan = debug). Key/mouse handling lives in game_ui.cpp and derives
// its row from the identical window rule — see panelRowFirst.

#include "ui.hpp"             // geometry, menu/modal enums, hit-tests
#include "ui_draw_text.hpp"   // textMid / textLeft / modalDim
#include "text_cache.hpp"

#include <algorithm>
#include <string>

namespace {
using ui_draw::textMid;
using ui_draw::textLeft;
using ui_draw::textRight; // stat chip in the craft rows
using ui_draw::modalDim;
} // namespace

// ── Craft panel (step D) ───────────────────────────────────────────────────
// Modal over the FROZEN run (state flips to Pause on open — same contract as
// the save browser: the world stops, this is the only live surface). Lists
// ONLY craftable recipes; `sel`/`hover` are VISIBLE-row indices — the same
// two-integer selection model every other modal uses, fed by the same
// CL_* geometry the hit-test in ui.hpp shares, so pixels and mouse agree.
void drawCraftPanel(sf::RenderWindow& window, const sf::Font& font,
                    bool fontOk, Lang lang, const Inventory& inv,
                    int sel, int hover, int avail) {
    modalDim(window, 195); // darker than a pause dim — nothing behind matters
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);

    // Panel chrome: shadow + board (CF_ family — gold outline = live).
    sf::RectangleShape shadow({CL_W, CL_H});
    shadow.setPosition({CL_X + 4.f, CL_Y + 4.f});
    shadow.setFillColor(sf::Color(0, 0, 0, 150));
    window.draw(shadow);
    sf::RectangleShape panel({CL_W, CL_H});
    panel.setPosition({CL_X, CL_Y});
    panel.setFillColor(sf::Color(18, 18, 26, 246));
    panel.setOutlineThickness(2.f);
    panel.setOutlineColor(sf::Color(240, 200, 80));
    window.draw(panel);

    textMid(window, font, zh ? "制作" : "CRAFTING", 30,
            sf::Color(240, 200, 80), WIN_W * 0.5f, 252.f);
    textMid(window, font,
            zh ? "材料足够时显示 · 制作消耗材料"
               : "shown when you have the materials - crafting spends them",
            14, sf::Color(170, 170, 185), WIN_W * 0.5f, 288.f);

    // `avail` from the caller (recipeVisibleCount) — one count feeds draw,
    // hover, click and key: highlight cannot drift from what Enter does.
    const bool emptyMsg = (avail == 0);
    // Sliding window (see panelRowFirst): paint ABSOLUTE rows
    // [first, first+CL_ROWS) clipped to `avail`, each on its screen row —
    // `sel` thus can never live outside the picture, however many recipes
    // exist (the old implicit first=0 painted only the head page).
    const int first = panelRowFirst(sel, avail);
    for (int nth = first;
         nth < avail && nth < first + CL_ROWS; ++nth) {
        const Recipe& r = recipeAt(recipeVisibleNth(inv, nth));
        const float y = CL_ROW_Y0 +
            static_cast<float>(nth - first) * CL_ROW_H;
        // Pointer = selection. `sel` stays the scroll ANCHOR only (it feeds
        // panelRowFirst above), never a default highlight.
        const bool on = (nth == hover);
        sf::RectangleShape row({CL_ROW_W, CL_ROW_BOX});
        row.setPosition({CL_ROW_X, y});
        row.setFillColor(on ? sf::Color(240, 200, 80, 235)
                            : sf::Color(34, 34, 46, 240));
        row.setOutlineThickness(on ? 2.f : 1.f);
        row.setOutlineColor(on ? sf::Color(255, 236, 170)
                               : sf::Color(110, 110, 124));
        window.draw(row);

        // "> out ×N   <- in0×n + in1×n" (count 0 = no second ingredient)
        const ItemDef& od = itemDef(r.out);
        const ItemDef& i0 = itemDef(r.in[0].type);
        const ItemDef& i1 = itemDef(r.in[1].type);
        std::string line = on ? "> " : "  ";
        line += zh ? od.nameZh : od.nameEn;
        line += " ×" + std::to_string(r.outCount);
        line += zh ? "   ←  " : "   <-  ";
        line += zh ? i0.nameZh : i0.nameEn;
        if (r.in[0].count > 0)
            line += "×" + std::to_string(r.in[0].count);
        if (r.in[1].count > 0) {
            line += " + ";
            line += zh ? i1.nameZh : i1.nameEn;
            line += "×" + std::to_string(r.in[1].count);
        }
        textLeft(window, font, line, 18,
                 on ? sf::Color(20, 20, 26) : sf::Color(232, 232, 238),
                 CL_ROW_X + 12.f, y + 12.f);

        // Right-aligned decision numbers (see craftRowStats): WHY this row
        // and not the one above it. Smaller and dimmer than the name line so
        // the row still reads as "output ← inputs" first.
        const std::string chip = craftRowStats(zh, od);
        if (!chip.empty())
            textRight(window, font, chip, 14,
                      on ? sf::Color(70, 52, 16) : sf::Color(168, 174, 190),
                      CL_ROW_X + CL_ROW_W - 12.f, y + 16.f);
    }
    // ONE footer line now: the hint folds in the empty-state message — THIS is where the
    // F1 stock pointer lives (no second text block to collide with the rows — this panel drew a free
    // "more below" line BELOW the hint that this batch's reachable-recipes
    // + stock combo can finally trigger) and the overflow marker for rows
    // past the CURRENT window (the old condition compared avail only, so a
    // bottom-anchored window would have claimed nothing remained).
    std::string foot = emptyMsg
        ? (zh ? "没有可制作的配方（材料不足）— 或先用 F1 调试补给"
              : "No recipe is craftable (need more materials) - or stock via F1")
        : (zh ? "↑↓ 选择   回车制作   Esc 关闭"
              : "Up/Down: select   Enter: craft   Esc: close");
    // Overflow marker: COUNT the rows the window is hiding. A bare "……" (the
    // previous marker) told the player "something" without saying how much or
    // which way, and the honest reading of six rows with 10 craftable was
    // "that's all there is". craftOverflow is pure and pinned in the content
    // self-test, so this line cannot silently regress to a shrug.
    const std::string of = craftOverflowText(zh, craftOverflow(first, avail));
    if (!of.empty())
        foot += "   " + of;
    textMid(window, font, foot, emptyMsg ? 16 : 14,
            emptyMsg ? sf::Color(200, 200, 200) : sf::Color(150, 150, 150),
            WIN_W * 0.5f, CL_HINT_Y);
}

// ── Debug panel (task 6) ───────────────────────────────────────────────────
// Same chrome/hit-test/selection model as the craft panel (CL_* geometry,
// sliding window — DEBUG_UI_COUNT = 8 > CL_ROWS = 6, so the window is
// immediately live and panelRowFirst is doing real work), modal over the
// frozen run. Rows are ACTIONS, not data: executing never closes the panel
// (fire repeatedly), Esc/F1 leave. Everything here writes fields the save
// already carries — session tools, nothing new serializes.
void drawDebugPanel(sf::RenderWindow& window, const sf::Font& font,
                    bool fontOk, Lang lang, int sel, int hover) {
    modalDim(window, 195);
    if (!fontOk)
        return;
    const bool zh = (lang == Lang::ZH);

    sf::RectangleShape shadow({CL_W, CL_H});
    shadow.setPosition({CL_X + 4.f, CL_Y + 4.f});
    shadow.setFillColor(sf::Color(0, 0, 0, 150));
    window.draw(shadow);
    sf::RectangleShape panel({CL_W, CL_H});
    panel.setPosition({CL_X, CL_Y});
    panel.setFillColor(sf::Color(18, 18, 26, 246));
    panel.setOutlineThickness(2.f);
    panel.setOutlineColor(sf::Color(120, 220, 255)); // cyan = debug (gold=craft)
    window.draw(panel);

    textMid(window, font, zh ? "调试" : "DEBUG", 30,
            sf::Color(120, 220, 255), WIN_W * 0.5f, 252.f);
    textMid(window, font,
            zh ? "即时生效 · 只影响本次会话（存档照常保存数值）"
               : "Applies instantly - session only (the save stores the values)",
            14, sf::Color(170, 170, 185), WIN_W * 0.5f, 288.f);

    // Row labels share debugAction()'s order — the one source for what a
    // click/Enter will DO lives in that function's switch.
    const char* rowsZh[DEBUG_UI_COUNT] = {
        "时间 −1 小时", "时间 +1 小时", "跳到午夜", "跳到正午",
        "生命回满", "饥饿回满", "口渴回满", "材料补给 ×4"};
    const char* rowsEn[DEBUG_UI_COUNT] = {
        "Time -1 h", "Time +1 h", "Jump to midnight", "Jump to noon",
        "Health full", "Hunger full", "Thirst full", "Stock materials x4"};

    const int first = panelRowFirst(sel, DEBUG_UI_COUNT);
    for (int nth = first;
         nth < DEBUG_UI_COUNT && nth < first + CL_ROWS; ++nth) {
        const float y = CL_ROW_Y0 +
            static_cast<float>(nth - first) * CL_ROW_H;
        // Pointer = selection. `sel` stays the scroll ANCHOR only (it feeds
        // panelRowFirst above), never a default highlight.
        const bool on = (nth == hover);
        sf::RectangleShape row({CL_ROW_W, CL_ROW_BOX});
        row.setPosition({CL_ROW_X, y});
        row.setFillColor(on ? sf::Color(120, 220, 255, 235)
                            : sf::Color(34, 34, 46, 240));
        row.setOutlineThickness(on ? 2.f : 1.f);
        row.setOutlineColor(on ? sf::Color(200, 244, 255)
                               : sf::Color(110, 110, 124));
        window.draw(row);
        const std::string line = (on ? "> " : "  ") +
                                 std::string(zh ? rowsZh[nth] : rowsEn[nth]);
        textLeft(window, font, line, 18,
                 on ? sf::Color(14, 22, 26) : sf::Color(232, 232, 238),
                 CL_ROW_X + 12.f, y + 12.f);
    }

    std::string foot = zh ? "↑↓ 选择   回车执行   F1/Esc 关闭"
                          : "Up/Down select   Enter run   F1/Esc close";
    if (DEBUG_UI_COUNT > first + CL_ROWS)
        foot += zh ? "   ……" : " ...";
    textMid(window, font, foot, 14, sf::Color(150, 150, 150),
            WIN_W * 0.5f, CL_HINT_Y);
}
