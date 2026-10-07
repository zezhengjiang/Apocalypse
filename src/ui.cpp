#include "ui.hpp"
#include "text_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace {

// PERF: every sf::Text used to be constructed per frame — ~1.4 ms each in
// this Debug build (35-50 ms/frame once HUD+hotbar+toast all drew text).
// cachedText() reuses one sf::Text per (content, size); only color/pos
// are set per frame.
void textRow(sf::RenderWindow& window, const sf::Font& font,
             std::string_view utf8, unsigned size, sf::Color color, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, (WIN_W - ct.bounds.size.x) / 2.f - ct.bounds.position.x, y);
    window.draw(ct.text);
}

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
// Ink-top anchored, centred on cx.
void textMid(sf::RenderWindow& window, const sf::Font& font,
             std::string_view utf8, unsigned size, sf::Color color,
             float cx, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, cx - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
              y - ct.bounds.position.y);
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

    textRow(window, font,
            zh ? "WASD 移动  Ctrl 疾跑  E 拾取/使用  1-9 选物  空格 攻击"
               : "WASD move  Ctrl sprint  E pickup/use  1-9 select  Space: hit",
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

void drawPauseOverlay(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                      Lang lang, int pauseSel, bool hasSave) {
    // Dim backdrop first: it must appear even if the font failed to load,
    // otherwise pausing has no visible feedback at all.
    sf::RectangleShape dim({static_cast<float>(WIN_W), static_cast<float>(WIN_H)});
    dim.setFillColor(sf::Color(0, 0, 0, 160));
    dim.setPosition({0.f, 0.f});
    window.draw(dim);

    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    textRow(window, font, zh ? "暂停" : "PAUSED", 44, sf::Color(240, 200, 80), 220.f);

    // FIX: the entries must say what they DO ("Exit Game" promised an exit
    // it never performed). Order MUST match the PAUSE_* indices in ui.hpp:
    // Language / Continue / Save / Load / Main Menu (保存并退出 was split:
    // Save stays in Pause, Main Menu exits without saving).
    const char* itemsZh[] = {"语言调整", "继续游戏", "保存", "读取", "返回主菜单"};
    const char* itemsEn[] = {"Language", "Continue", "Save", "Load", "Main Menu"};
    for (int i = 0; i < PAUSE_COUNT; ++i) {
        std::string s = (i == pauseSel ? "> " : "   ");
        s += zh ? itemsZh[i] : itemsEn[i];
        sf::Color c = (i == pauseSel) ? sf::Color::Yellow : sf::Color::White;
        if (i == PAUSE_LOAD && !hasSave)
            c.a = 110; // nothing to read → dim, but stay selectable
                       // (identical to the main-menu 继续/Continue affordance)
        textRow(window, font, s, 28, c,
                330.f + i * 62.f); // same row pattern; entry 5 now ends at 606
    }

    // Hint row moved 570 → 620: the 5th entry (i=4) occupies y 578..606,
    // which used to sit exactly on the old hint line.
    textRow(window, font,
            zh ? "Esc 返回   ↑↓ 选择   回车确认"
               : "Esc: back   Up/Down: select   Enter: confirm",
            18, sf::Color(150, 150, 150), 620.f);
}

float updateHudAlpha(float alpha, bool running,
                    float playerX, float playerY,
                    float halfWidth, float drawHeight, float dt) {
    // HUD bounds (screen space). FOUR rows now: the three bars plus the
    // day row under them (counter + clock; drawHud draws the same 4-row
    // block), so standing on the counter fades the HUD exactly like
    // standing on the bars instead of leaving the counter opaque over the
    // player.
    constexpr float MARGIN_L = 16.f;
    constexpr float MARGIN_T  = 14.f;
    constexpr float BAR_W     = 160.f;
    constexpr float BAR_H     = 14.f;
    constexpr float ROW_H     = 22.f;
    constexpr float LABEL_W   = 64.f;

    const float hL = MARGIN_L;
    const float hT = MARGIN_T;
    const float hR = MARGIN_L + LABEL_W + BAR_W;
    const float hB = MARGIN_T + 4 * ROW_H - (ROW_H - BAR_H);

    // Player bounds: the sprite origin is at the content TOP-centre, so the
    // drawn rect hangs below playerY.
    const float pL = playerX - halfWidth;
    const float pT = playerY;
    const float pR = playerX + halfWidth;
    const float pB = playerY + drawHeight;
    const bool  overlap = (pL < hR && pR > hL && pT < hB && pB > hT);

    const float target = overlap ? 40.f : 255.f;
    const float k = std::min(1.f, dt * 10.f);
    if (running)
        alpha += (target - alpha) * k;
    return alpha;
}

void drawDistrictBanner(sf::RenderWindow& window, const sf::Font& font,
                        Lang lang, bool fontOk, const char* name,
                        const char* tagLine, float alpha) {
    if (!fontOk || !name || alpha <= 1.f)
        return;
    // Drawn in the caller's current view (baseView_ — same logical 800×800
    // space as the HUD); switching to the default view here would leave the
    // pause overlay on a stale view after a window resize.
    const auto a = static_cast<std::uint8_t>(std::clamp(alpha, 0.f, 255.f));

    textRow(window, font, name, 30, sf::Color(240, 200, 80, a), 150.f);

    const bool zh = (lang == Lang::ZH);
    textRow(window, font,
            tagLine && *tagLine ? tagLine
                                : (zh ? "—— 区域 ——" : "— district —"),
            14, sf::Color(200, 200, 200, a), 192.f);
}

void drawHud(sf::RenderWindow& window, const sf::Font& font,
             const sf::View& baseView, const HudParams& p) {
    window.setView(baseView); // same letterboxed view as the world

    constexpr float BAR_W     = 160.f;
    constexpr float BAR_H     = 14.f;
    constexpr float ROW_H     = 22.f;
    constexpr float MARGIN_L  = 16.f;
    constexpr float MARGIN_T  = 14.f;
    constexpr float LABEL_W   = 64.f;
    constexpr unsigned FONT_SIZE = 15;
    // The day row sits on the SAME 22 px grid as the bars (it is their
    // 4th row), with a hairline rule in the gap above it:
    //   bars occupy 14..72, rule at 76, day-row ink starts at 80.
    constexpr float ROW4_Y    = MARGIN_T + 3.f * ROW_H; // 80, row top
    constexpr float RULE_Y    = ROW4_Y - 4.f;           // 76, hairline
    constexpr unsigned DAY_SIZE   = 16; // counter is the row's headline…
    constexpr unsigned CLOCK_SIZE = 13; // …the clock is deliberately quieter

    const bool zh = (p.lang == Lang::ZH);
    const char* labelsZh[] = {"生命值", "饥饿值", "口渴值"};
    const char* labelsEn[] = {"HP", "Hunger", "Thirst"};

    const auto A = [&](sf::Color c) {
        c.a = static_cast<std::uint8_t>(std::clamp(p.alpha, 0.f, 255.f));
        return c;
    };
    // A() sets a FLAT alpha; this one treats a0 as the element's own
    // opacity and fades it with the rest of the HUD (hairlines want to sit
    // at ~1/3 opacity, not at full strength).
    const auto Aa = [&](sf::Color c, float a0) {
        c.a = static_cast<std::uint8_t>(
            std::clamp(p.alpha, 0.f, 255.f) * std::clamp(a0, 0.f, 255.f) / 255.f);
        return c;
    };

    // Display scale: the three bars read 0..100 (STAT_DISPLAY_SCALE × the
    // native 0..20 MC model). No stats pointer ⇒ full bars (self-test/menu).
    const float v[3] = {
        p.stats ? p.stats->health * STAT_DISPLAY_SCALE        : STAT_DISPLAY_MAX,
        p.stats ? p.stats->hunger.level * STAT_DISPLAY_SCALE  : STAT_DISPLAY_MAX,
        p.stats ? p.stats->thirst.level * STAT_DISPLAY_SCALE  : STAT_DISPLAY_MAX,
    };
    const float vMax[3] = {STAT_DISPLAY_MAX, STAT_DISPLAY_MAX, STAT_DISPLAY_MAX};
    const sf::Color fillCol[3] = {
        sf::Color(200, 40, 40),   // health
        sf::Color(160, 110, 50),  // hunger
        sf::Color(50, 120, 220),  // thirst
    };

    sf::RectangleShape barBg;
    sf::RectangleShape barFill;

    for (int i = 0; i < 3; ++i) {
        const float by = MARGIN_T + i * ROW_H;
        const float bx = MARGIN_L + LABEL_W;
        const float frac = std::clamp(v[i] / vMax[i], 0.f, 1.f);

        if (p.fontOk) {
            const char* s = zh ? labelsZh[i] : labelsEn[i];
            CachedText ct = cachedText(font, std::string_view(s), FONT_SIZE);
            ct.text.setFillColor(A(sf::Color::White));
            placeText(ct, MARGIN_L, by - 3.f);
            window.draw(ct.text);
        }

        barBg.setSize({BAR_W, BAR_H});
        barBg.setFillColor(A(sf::Color(30, 30, 30)));
        barBg.setPosition({bx, by});
        window.draw(barBg);

        // Low stat (< 25%) burns brighter so it reads as "act now".
        sf::Color col = fillCol[i];
        if (frac < 0.25f) {
            col.r = static_cast<std::uint8_t>(std::min(255.f, col.r * 1.6f));
            col.g = static_cast<std::uint8_t>(std::min(255.f, col.g * 1.3f));
            col.b = static_cast<std::uint8_t>(std::min(255.f, col.b * 1.6f));
        }
        barFill.setSize({BAR_W * frac, BAR_H});
        barFill.setFillColor(A(col));
        barFill.setPosition({bx, by});
        window.draw(barFill);

        if (p.fontOk) {
            // Numeric value right of the bar: "100" (display scale, 0..100).
            char num[8];
            std::snprintf(num, sizeof num, "%d", static_cast<int>(std::lround(v[i])));
            CachedText ct = cachedText(font, std::string_view(num), FONT_SIZE);
            ct.text.setFillColor(A(sf::Color(210, 210, 210)));
            placeText(ct, bx + BAR_W + 6.f, by - 3.f);
            window.draw(ct.text);
        }
    }

    // ── Day row (the HUD's 4th row): hairline rule under the bars, the
    //    survival-day counter on the label column, and the 24h clock
    //    right-aligned on the bar column. Same gold accent and the same
    //    fade alpha as the bars, so it reads as part of the block instead
    //    of a floating caption. Every string goes through cachedText() —
    //    per-frame sf::Text construction is the measured perf bug (see the
    //    note at the top of this file).
    if (p.fontOk) {
        sf::RectangleShape rule({LABEL_W + BAR_W, 1.f});
        rule.setPosition({MARGIN_L, RULE_Y});
        rule.setFillColor(Aa(sf::Color(240, 200, 80), 96.f));
        window.draw(rule);

        char day[48];
        const char* fmt = zh ? "第 %d 天" : "Day %d";
        std::snprintf(day, sizeof day, fmt, p.days);
        CachedText ct = cachedText(font, std::string_view(day), DAY_SIZE);
        ct.text.setFillColor(A(sf::Color(240, 200, 80)));
        // Anchor the INK top (bounds.position.y is the layout offset), so
        // the row sits on the grid regardless of the font's line box, and
        // the clock on the right can align to the counter's ink, not its box.
        const float inkTop = ROW4_Y;
        placeText(ct, MARGIN_L, inkTop - ct.bounds.position.y);
        window.draw(ct.text);

        // 24h clock at the row's right end: minute floored to a multiple of
        // 5 (06:00, 06:05 …), both fields zero-padded, language-neutral (no
        // zh/en variant). Same typography and ink-centred placement the row
        // has always used on the right; cachedText() keys on the formatted
        // string, so the readout refreshes itself every 5 game minutes
        // (= 5 real seconds) with no extra state. Night-sky blue from
        // des-1's palette: it stays inside the sky system while reading as
        // instrumentation, distinct from the gold day counter beside it.
        const int totalMin = static_cast<int>(std::floor(p.timeOfDay * 1440.f));
        const int hh = (totalMin / 60) % 24;
        const int mm = (totalMin % 60 / 5) * 5;
        char clock[8];
        std::snprintf(clock, sizeof clock, "%02d:%02d", hh, mm);
        CachedText pt = cachedText(font, std::string_view(clock), CLOCK_SIZE);
        pt.text.setFillColor(A(sf::Color(118, 150, 220)));
        placeText(pt,
                  MARGIN_L + LABEL_W + BAR_W - pt.bounds.size.x - pt.bounds.position.x,
                  inkTop + (ct.bounds.size.y - pt.bounds.size.y) * 0.5f
                      - pt.bounds.position.y);
        window.draw(pt.text);
    }

    // NOTE: Do NOT set a custom game view here (HUD needs the letterboxed
    // base view; the caller restores whatever it needs next).
}

void drawDeathOverlay(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang) {
    // Heavy dim first — feedback even without a font.
    sf::RectangleShape dim({static_cast<float>(WIN_W), static_cast<float>(WIN_H)});
    dim.setFillColor(sf::Color(40, 0, 0, 190));
    dim.setPosition({0.f, 0.f});
    window.draw(dim);

    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    textRow(window, font, zh ? "你死了" : "YOU DIED", 56,
            sf::Color(220, 50, 40), 280.f);

    textRow(window, font,
            zh ? "回车 重生   Esc 返回主菜单"
               : "Enter: Respawn   Esc: Main Menu",
            20, sf::Color(200, 200, 200), 400.f);
}

void drawHotbar(sf::RenderWindow& window, const sf::Font& font,
                bool fontOk, Lang lang, const Inventory& inv, float alpha,
                const std::array<sf::Texture,
                                 static_cast<std::size_t>(ItemType::Count)>& itemTex,
                const std::array<bool,
                                 static_cast<std::size_t>(ItemType::Count)>& itemTexOk) {
    constexpr float SIZE = 44.f;
    constexpr float GAP  = 4.f;
    const float total = HOTBAR_SLOTS * SIZE + (HOTBAR_SLOTS - 1) * GAP;
    const float x0 = (static_cast<float>(WIN_W) - total) * 0.5f;
    const float y0 = static_cast<float>(WIN_H) - 16.f - SIZE;

    const auto A = [&](sf::Color c) {
        c.a = static_cast<std::uint8_t>(std::clamp(alpha, 0.f, 255.f) *
                                        c.a / 255.f);
        return c;
    };

    sf::RectangleShape slot;
    for (int i = 0; i < HOTBAR_SLOTS; ++i) {
        const float x = x0 + i * (SIZE + GAP);
        const bool  selected = (i == inv.selected);

        slot.setSize({SIZE, SIZE});
        slot.setPosition({x, y0});
        slot.setFillColor(A(sf::Color(24, 24, 30, 215)));
        slot.setOutlineColor(A(selected ? sf::Color(240, 200, 80)
                                        : sf::Color(95, 95, 105, 255)));
        slot.setOutlineThickness(selected ? 3.f : 1.5f);
        window.draw(slot);

        const ItemStack& st = inv.slots[i];
        if (st.count > 0) {
            // Icon: aspect-FIT the (non-square) artwork into the slot's
            // inner area — SIZE minus 6 px padding per side, centered:
            // scale = min(inner/w, inner/h), so the art is never stretched.
            // Tint = white × the HUD-fade alpha, so the icon fades with the
            // HUD exactly like the colour square it replaces (texture ×
            // vertex colour carries alpha). Not loaded → colour square.
            constexpr float PAD = 6.f;
            const float  inner = SIZE - PAD * 2.f;
            const auto   ti    = static_cast<std::size_t>(st.type);
            if (itemTexOk[ti]) {
                const sf::Vector2u sz = itemTex[ti].getSize();
                const float scale = std::min(inner / static_cast<float>(sz.x),
                                             inner / static_cast<float>(sz.y));
                sf::Sprite spr(itemTex[ti]); // rect = full image (SFML 3 has
                                             // no default Sprite ctor)
                spr.setScale({scale, scale});
                spr.setColor(A(sf::Color::White)); // texture × HUD-fade tint
                spr.setPosition(
                    {x + PAD + (inner - static_cast<float>(sz.x) * scale) * 0.5f,
                     y0 + PAD + (inner - static_cast<float>(sz.y) * scale) * 0.5f});
                window.draw(spr);
            } else {
                // Fallback (texture failed to load): the original colour
                // square, unchanged.
                const ItemDef& d = itemDef(st.type);
                sf::RectangleShape sq({SIZE - 16.f, SIZE - 16.f});
                sq.setPosition({x + 8.f, y0 + 8.f});
                sq.setFillColor(A(d.color));
                window.draw(sq);
            }

            // ── Step C durability strip: thin bar on the slot's bottom
            //    inner edge, only for WEAPONS (everything else keeps dur 0
            //    and draws nothing). Shape-only — works without the font —
            //    green/amber/red at 50/25% so a glance reads "almost dead".
            //    Weapons never stack (count 1), so the corner count above
            //    can't collide with this bar.
            if (itemDef(st.type).category == ItemCategory::Weapon) {
                const float maxDur =
                    static_cast<float>(std::max(1, itemDef(st.type).durability));
                const float frac =
                    std::clamp(static_cast<float>(st.durability) / maxDur, 0.f, 1.f);
                constexpr float BAR_W_D = SIZE - 16.f;
                constexpr float BAR_H_D = 4.f;
                const float by = y0 + SIZE - 10.f;
                sf::RectangleShape bgw({BAR_W_D, BAR_H_D});
                bgw.setPosition({x + 8.f, by});
                bgw.setFillColor(A(sf::Color(0, 0, 0, 160)));
                window.draw(bgw);
                if (frac > 0.f) {
                    sf::RectangleShape bar({BAR_W_D * frac, BAR_H_D});
                    bar.setPosition({x + 8.f, by});
                    bar.setFillColor(A(frac > 0.50f ? sf::Color(110, 200, 110)
                                      : frac > 0.25f ? sf::Color(240, 200, 80)
                                                    : sf::Color(224, 64, 56)));
                    window.draw(bar);
                }
            }

            if (fontOk && st.count > 1) {
                char num[8];
                std::snprintf(num, sizeof num, "%d", st.count);
                CachedText ct = cachedText(font, std::string_view(num), 13);
                ct.text.setFillColor(A(sf::Color::White));
                placeText(ct, x + SIZE - 4.f - ct.bounds.size.x - ct.bounds.position.x,
                          y0 + SIZE - 16.f - ct.bounds.position.y);
                window.draw(ct.text);
            }
        }

        if (fontOk) {
            // Slot number (top-left), like MC's hotbar numbers.
            char num[2] = {static_cast<char>('1' + i), '\0'};
            CachedText ct = cachedText(font, std::string_view(num, 1), 11);
            ct.text.setFillColor(A(selected ? sf::Color(240, 200, 80)
                                            : sf::Color(130, 130, 140)));
            placeText(ct, x + 3.f - ct.bounds.position.x,
                      y0 + 2.f - ct.bounds.position.y);
            window.draw(ct.text);
        }
    }

    // Selected item's name above the hotbar (MC shows it when you switch
    // slots) — a colour square alone can't tell 面包 from 罐头.
    const ItemStack& sel = inv.slots[inv.selected];
    if (fontOk && sel.count > 0) {
        const ItemDef& d = itemDef(sel.type);
        const char* nm = lang == Lang::ZH ? d.nameZh : d.nameEn;
        CachedText ct = cachedText(font, std::string_view(nm), 16);
        ct.text.setFillColor(A(sf::Color(240, 200, 80, 235)));
        placeText(ct, (WIN_W - ct.bounds.size.x) * 0.5f - ct.bounds.position.x,
                  y0 - 26.f - ct.bounds.position.y);
        window.draw(ct.text);
    }
}

void drawToast(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
               const std::string& text, float timer) {
    if (!fontOk || text.empty() || timer <= 0.f)
        return;
    // Fully visible for most of the window, fades over the last 0.4 s.
    const float fade = std::clamp(timer / 0.4f, 0.f, 1.f);
    const auto  a    = static_cast<std::uint8_t>(255.f * fade);

    CachedText ct = cachedText(font, std::string_view(text), 18);
    ct.text.setFillColor(sf::Color(235, 235, 235, a));

    const float y = static_cast<float>(WIN_H) - 16.f - 44.f - 62.f; // above item name
    sf::RectangleShape bg({ct.bounds.size.x + 20.f, 28.f});
    bg.setPosition({(WIN_W - ct.bounds.size.x) * 0.5f - 10.f - ct.bounds.position.x, y - 5.f});
    bg.setFillColor(sf::Color(0, 0, 0, static_cast<std::uint8_t>(150.f * fade)));
    window.draw(bg);

    placeText(ct, (WIN_W - ct.bounds.size.x) * 0.5f - ct.bounds.position.x, y);
    window.draw(ct.text);
}
