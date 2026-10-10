#include "ui.hpp"
#include "text_cache.hpp" // cachedText + placeText
#include "ui_draw_text.hpp" // textRow / textMid (shared with ui_hud.cpp)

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


// The three anchors below all funnel through placeText(), so every glyph in
// the save UI lands on a whole pixel — same "blur fix" as the HUD. Layout
// math may be fractional; only the final position is floored.
// Ink-TOP anchored (y = top of the glyphs), left edge at x.
void textLeft(sf::RenderWindow& window, const sf::Font& font,
              std::string_view utf8, unsigned size, sf::Color color,
              float x, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, x - ct.bounds.position.x, y - ct.bounds.position.y);
    window.draw(ct.text);
}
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

// Modal dim in PIXEL space. Drawn in the base view it would only cover the
// 800×800 area, leaving the letterbox strips of a non-square window bright —
// which reads as a decorative frame instead of "everything behind is
// inactive". An explicit 1-unit-per-pixel view covers the whole framebuffer;
// window.getDefaultView() does NOT (it is the view the target was CREATED
// with — 800×800 here — so a window the WM later resized leaves the bottom
// strip of the dim short). The caller's view is restored before we return.
void modalDim(sf::RenderWindow& window, std::uint8_t alpha) {
    const sf::View keep = window.getView();
    const sf::Vector2u px = window.getSize();
    window.setView(sf::View(sf::FloatRect(
        {0.f, 0.f},
        {static_cast<float>(px.x), static_cast<float>(px.y)})));
    sf::RectangleShape dim({static_cast<float>(px.x),
                            static_cast<float>(px.y)});
    dim.setFillColor(sf::Color(0, 0, 0, alpha));
    window.draw(dim);
    window.setView(keep);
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
    std::tm lt{};
    localtime_r(&tv, &lt); // POSIX target (linux); the game never ships this
    char buf[24] = {};
    const std::time_t now = std::time(nullptr);
    std::tm ln{};
    localtime_r(&now, &ln);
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
int stepMainMenuEntry(int cur, int dir, bool hasSave) {
    int order[MENU_COUNT];
    int n = 0;
    if (hasSave)
        order[n++] = MENU_LOAD;
    order[n++] = MENU_NEW_RUN;
    order[n++] = MENU_LANGUAGE;
    order[n++] = MENU_EXIT;
    int idx = 0;
    for (int i = 0; i < n; ++i)
        if (order[i] == cur) { idx = i; break; }
    idx = (idx + dir + n) % n;
    return order[idx];
}

void drawMainMenu(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                  Lang lang, int menuSel, bool hasSave) {
    window.clear(sf::Color(15, 15, 25));
    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    textRow(window, font, zh ? "末日启示录" : "APOCALYPSE", 56,
            sf::Color(240, 200, 80), 140.f);

    // Order MUST match the MENU_* indices the handler switches on, and the
    // LOAD row exists ONLY while there is a slot to read (spec: never a
    // greyed-out entry — hide it). With saves: 读取存档 / 开始游戏 / 语言 / 退出;
    // without: 开始游戏 / 语言 / 退出.
    float y = 320.f;
    const auto row = [&](int id, const char* zhS, const char* enS) {
        std::string s = (id == menuSel ? "> " : "   ");
        s += zh ? zhS : enS;
        const sf::Color c = (id == menuSel) ? sf::Color::Yellow
                                            : sf::Color::White;
        textRow(window, font, s, 28, c, y);
        y += 62.f;
    };
    if (hasSave)
        row(MENU_LOAD, "读取存档", "Load Saves");
    row(MENU_NEW_RUN, "开始游戏", "New Game");
    row(MENU_LANGUAGE, "语言：中文", "Language: English");
    row(MENU_EXIT, "退出游戏", "Exit Game");

    textRow(window, font,
            zh ? "↑↓ 选择   回车确认" : "Up/Down: select   Enter: confirm",
            18, sf::Color(150, 150, 150), 560.f);

    // Controls row: C had NO in-game mention anywhere (task 5: the craft
    // panel is unreachable knowledge without this line — the only surface
    // that lists every action).
    textRow(window, font,
            zh ? "WASD 移动  Ctrl 疾跑  E 拾取/使用  1-9 选物  空格 攻击  C 制作"
               : "WASD move  Ctrl sprint  E pickup/use  1-9 select  Space: hit  C craft",
            18, sf::Color(150, 150, 150), 596.f);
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

    const auto& b = slots[static_cast<std::size_t>(
        std::clamp(sel, 0, static_cast<int>(slots.size()) - 1))];

    // ── Rows ──
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const BrowserSlot& s = slots[i];
        const bool isSel   = (static_cast<int>(i) == sel);
        const bool isHover = (static_cast<int>(i) == hover);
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
            zh ? "↑↓ 选择   回车/点击读取   Esc 返回"
               : "Up/Down: select   Enter/click: load   Esc: back",
            16, sf::Color(150, 150, 150), WIN_W * 0.5f, 736.f);
}

// ── Return-to-title confirm ─────────────────────────────────────────────
// A modal panel over the pause overlay, styled like the death overlay's
// heavy dim + the pause menu's gold-on-dark panel language: shadow, panel,
// gold hairline, two buttons. Nothing outside this panel receives input
// while it is up (Game::handleModalKey owns every key).
void drawConfirmDialog(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang, int sel, int hover) {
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
        const bool on = (sel == i) || (hover == i);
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
            zh ? "回车确认   Esc 取消   ←→ 选择"
               : "Enter: confirm   Esc: cancel   ←/→: choose",
            14, sf::Color(150, 150, 150), WIN_W * 0.5f, 478.f);
}

// ── Craft panel (step D) ───────────────────────────────────────────────────
// Modal over the FROZEN run (state flips to Pause on open — same contract as
// the save browser: the world stops, this is the only live surface). Lists
// ONLY craftable recipes; `sel`/`hover` are VISIBLE-row indices — the same
// two-integer selection model every other modal uses, fed by the same
// CL_* geometry the hit-test in ui.hpp shares, so pixels and mouse agree.
void drawCraftPanel(sf::RenderWindow& window, const sf::Font& font,
                    bool fontOk, Lang lang, const Inventory& inv,
                    int sel, int hover) {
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

    const int avail = recipeVisibleCount(inv);
    if (avail == 0)
        textMid(window, font,
                zh ? "没有可制作的配方（材料不足）"
                   : "No recipe is craftable (need more materials)",
                20, sf::Color(200, 200, 200), WIN_W * 0.5f, CL_ROW_Y0 + 24.f);
    // Sliding window (see craftRowFirst): paint ABSOLUTE rows
    // [first, first+CL_ROWS) clipped to `avail`, each on its screen row —
    // `sel` thus can never live outside the picture, however many recipes
    // exist (the old implicit first=0 painted only the head page).
    const int first = craftRowFirst(sel, avail);
    for (int nth = first;
         nth < avail && nth < first + CL_ROWS; ++nth) {
        const Recipe& r = recipeAt(recipeVisibleNth(inv, nth));
        const float y = CL_ROW_Y0 +
            static_cast<float>(nth - first) * CL_ROW_H;
        const bool on = (nth == sel) || (nth == hover);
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
    }
    // "more" = anything below the CURRENT window (old condition compared
    // against avail only, so a bottom-anchored window would have claimed
    // nothing remained while rows scrolled off the top).
    if (avail > first + CL_ROWS)
        textMid(window, font, zh ? "…… 还有更多" : "... more below", 13,
                sf::Color(150, 150, 160), WIN_W * 0.5f,
                CL_ROW_Y0 + CL_ROWS * CL_ROW_H + 4.f);

    textMid(window, font,
            zh ? "↑↓ 选择   回车制作   Esc 关闭"
               : "Up/Down: select   Enter: craft   Esc: close",
            14, sf::Color(150, 150, 150), WIN_W * 0.5f, CL_HINT_Y);
}
