// ── HUD layer: pause overlay, status bars, district banner, death overlay,
//    hotbar, toast ─────────────────────────────────────────────────────────
// Split OUT of ui.cpp verbatim (same bodies, same order, same helpers): the
// shared textRow/textMid anchors live in ui_draw_text.hpp so both TUs place
// every glyph through the identical code. Behaviour and pixel output are
// pinned against the pre-split baselines (APOC_UI=browser/confirm/load
// screenshots + the spawn-frame hash), so a byte difference here is a bug in
// THIS split, not an intended change.

#include "config.hpp"      // WIN_DAYS (the day counter's goal chip)
#include "enemy.hpp"       // isHordeNight — the day row's "tonight" cue
#include "ui.hpp"          // HudParams, modal geometry, MainMenu/Pause indices
#include "ui_draw_text.hpp" // textRow / textMid (shared with ui.cpp)
#include "text_cache.hpp"   // drawToast's cachedText + placeText

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
using ui_draw::textRow; // the one helper this block shares with ui.cpp
} // namespace

void drawPauseOverlay(sf::RenderWindow& window, const sf::Font& font, bool fontOk,
                      Lang lang, bool hasSave, int hover) {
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
    // Language / Continue / Save / Load / Controls / Settings / Main Menu
    // (保存并退出 was split: Save stays in Pause, Main Menu exits without
    // saving). The hint keeps 690 because the pitch (now PAUSE_ROW_PITCH,
    // 52) puts row 6 at 642 and its hit band at 688 — see ui.hpp.
    const char* itemsZh[] = {"语言调整", "继续游戏", "保存", "读取",
                            "操作说明", "设置", "返回主菜单"};
    const char* itemsEn[] = {"Language", "Continue", "Save", "Load",
                            "Controls", "Settings", "Main Menu"};
    for (int i = 0; i < PAUSE_COUNT; ++i) {
        // Pointer = selection (no default highlight).
        const bool on = (i == hover);
        std::string s = on ? "> " : "   ";
        s += zh ? itemsZh[i] : itemsEn[i];
        sf::Color c = on ? sf::Color::Yellow : sf::Color::White;
        if (i == PAUSE_LOAD && !hasSave)
            c.a = 110; // nothing to read → dim, but stay selectable
                       // (identical to the main-menu 继续/Continue affordance)
        textRow(window, font, s, 28, c,
                PAUSE_ROW_Y0 + static_cast<float>(i) * PAUSE_ROW_PITCH);
    }

    // Hint row moved 570 → 620 → 690 as the list grew: the LAST entry now
    // occupies y 642..670 (band to 688), so 690 is the first y it cannot
    // touch — one row below, not on it.
    textRow(window, font,
            zh ? "Esc 返回   鼠标点击选择"
               : "Esc: back   click to choose",
            18, sf::Color(150, 150, 150), 690.f);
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

    // Bleeding tag: the one PERSISTENT wound, shown beside the HP row with
    // its stack count. It is deliberately not a fourth bar — a wound is a
    // status, not a resource — but it must be visible before the drain
    // silences regeneration.
    if (p.stats && p.stats->bleedStacks > 0 && p.fontOk) {
        char tag[32];
        if (zh)
            std::snprintf(tag, sizeof tag, "流血 ×%d", p.stats->bleedStacks);
        else
            std::snprintf(tag, sizeof tag, "Bleeding ×%d",
                          p.stats->bleedStacks);
        CachedText ct = cachedText(font, std::string_view(tag), 13);
        ct.text.setFillColor(A(sf::Color(224, 74, 66)));
        placeText(ct, MARGIN_L + LABEL_W + BAR_W + 42.f, MARGIN_T - 2.f);
        window.draw(ct.text);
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

        char day[64];
        // Tonight's horde is announced on the day itself, from the 06:00
        // wrap: isHordeNight(days + 1) means the COMING midnight is a horde
        // night, which is exactly the span the player can still prepare in.
        // Same predicate the spawn uses — not a second modulo rule.
        const bool hordeTonight = isHordeNight(p.days + 1);
        // Two literal format strings instead of a `fmt` variable: -Wformat=2
        // (-Wformat-nonliteral) can't verify a runtime format, and splicing
        // the words around %s would silently re-space the line — each branch
        // keeps its original literal, output is byte-identical. The goal
        // "/ 30" is appended only while the run is still going: the win
        // condition lived in code and the win screen alone, so a player on
        // day 12 had no way to know there WAS a number to reach.
        //
        // Split on `p.days < WIN_DAYS` ONLY, not all the way down to one
        // snprintf per string: with the goal reached the format carries a
        // single %d while the call still passes WIN_DAYS, and GCC 11 reports
        // that as -Wformat-extra-args (the release toolchain — Ubuntu
        // 22.04 — is GCC 11, so the warning ships with the package). Each
        // snprintf below therefore has exactly the conversions its arguments
        // supply; the inner horde ternary is kept because both of its arms
        // take the same two.
        if (zh) {
            if (p.days >= WIN_DAYS)
                std::snprintf(day, sizeof day, "第 %d 天", p.days);
            else
                std::snprintf(day, sizeof day,
                              hordeTonight ? "第 %d / %d 天 · 今晚兽潮"
                                           : "第 %d / %d 天",
                              p.days, WIN_DAYS);
        } else {
            if (p.days >= WIN_DAYS)
                std::snprintf(day, sizeof day, "Day %d", p.days);
            else
                std::snprintf(day, sizeof day,
                              hordeTonight ? "Day %d / %d · HORDE"
                                           : "Day %d / %d",
                              p.days, WIN_DAYS);
        }
        CachedText ct = cachedText(font, std::string_view(day), DAY_SIZE);
        // Gold normally; warning red-orange on the one day that ends in a
        // horde, so the row itself carries the telegraph even if the dusk
        // toast was missed.
        ct.text.setFillColor(A(hordeTonight ? sf::Color(246, 120, 70)
                                            : sf::Color(240, 200, 80)));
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

// ── Airdrop compass ────────────────────────────────────────────────────────
// Today's crate as an amber chip in the top-right corner: a north-pointing
// chevron rotated onto the bearing, then the distance in rooms — "开地图"
// told you WHERE once; this keeps telling you ON THE WAY there. Same amber
// (255,170,60) as the crate box on the Tab map, so the two read as one
// object: the map's marker, following you.
// The chip fades with the rest of the HUD (alpha), prints through the
// cachedText path like every other per-frame string (a fresh sf::Text per
// frame is a measured 1.4 ms regression), and is drawn ONLY when the caller
// found a crate worth pointing at — no crate or an emptied one, no chip.
// `guards` rides into the LABEL only (airdropLabel owns the wording, so the
// suffix is pinned by the content gate like every other string): zero keeps
// the pre-change line byte-for-byte, a standing pack appends its count.
void drawAirdropIndicator(sf::RenderWindow& window, const sf::Font& font,
                          bool fontOk, Lang lang, float alpha,
                          const AirdropBearing& b, int guards) {
    if (!fontOk)
        return;
    CachedText ct = cachedText(font, airdropLabel(lang, b, guards), 15);

    constexpr float RIGHT  = static_cast<float>(WIN_W) - 16.f; // HUD margin
    constexpr float BOX_Y  = 14.f;  // same ink-top as the status bars
    constexpr float BOX_H  = 26.f;
    constexpr float PAD    = 8.f;
    constexpr float ARROW  = 22.f;  // reserved width for the chevron
    const float     boxW   = PAD + ARROW + 6.f + ct.bounds.size.x + PAD;
    const float     boxX   = RIGHT - boxW;

    const auto A = [&](sf::Color c) {
        c.a = static_cast<std::uint8_t>(std::clamp(alpha, 0.f, 255.f) *
                                        c.a / 255.f);
        return c;
    };

    // Backing plate: the floor can be any colour under here (snow, fire,
    // night), so the number always has its own contrast — same trick as the
    // toast, at HUD strength.
    sf::RectangleShape bg({boxW, BOX_H});
    bg.setPosition({boxX, BOX_Y});
    bg.setFillColor(sf::Color(0, 0, 0, static_cast<std::uint8_t>(
                                            std::clamp(alpha, 0.f, 255.f) *
                                            150.f / 255.f)));
    // The edge carries the watch, in the SAME red the map rings the crate
    // with (AIRDROP_GUARD_RED): amber edge = the crate reads unguarded,
    // red edge = the sentries still stand. Alpha stays 130 like the
    // original amber — the edge sits over live world pixels and must read
    // as an edge, not a wall. Zero guards keeps the pre-change amber
    // byte-for-byte, so an uncleared chip cannot look dangerous.
    const sf::Color edge =
        guards > 0 ? sf::Color(AIRDROP_GUARD_RED.r, AIRDROP_GUARD_RED.g,
                               AIRDROP_GUARD_RED.b, 130)
                   : sf::Color(255, 170, 60, 130);
    bg.setOutlineColor(A(edge));
    bg.setOutlineThickness(1.f);
    window.draw(bg);

    // The chevron: drawn pointing UP, i.e. its own 0° IS north, so the
    // bearing rotates it with no offset to remember anywhere. Origin sits on
    // the bounding-box centre, otherwise the spin would swing the arrow
    // around a corner of itself instead of in place.
    sf::ConvexShape tip(3);
    tip.setPoint(0, {0.f, -7.f});
    tip.setPoint(1, {-5.5f, 5.f});
    tip.setPoint(2, {5.5f, 5.f});
    tip.setOrigin({0.f, -1.f});
    tip.setPosition({boxX + PAD + ARROW * 0.5f, BOX_Y + BOX_H * 0.5f});
    tip.setRotation(sf::degrees(b.deg));
    tip.setFillColor(A(sf::Color(255, 170, 60)));
    window.draw(tip);

    ct.text.setFillColor(A(sf::Color(255, 214, 150)));
    placeText(ct, boxX + PAD + ARROW + 6.f - ct.bounds.position.x,
              BOX_Y + (BOX_H - ct.bounds.size.y) * 0.5f - ct.bounds.position.y);
    window.draw(ct.text);
}

void drawWinOverlay(sf::RenderWindow& window, const sf::Font& font,
                       bool fontOk, Lang lang) {
    // Heavy dim, but softer than death — victory is relief, not dread.
    sf::RectangleShape dim({static_cast<float>(WIN_W), static_cast<float>(WIN_H)});
    dim.setFillColor(sf::Color(10, 30, 20, 170));
    dim.setPosition({0.f, 0.f});
    window.draw(dim);

    if (!fontOk) return;
    const bool zh = (lang == Lang::ZH);

    // Built from WIN_DAYS, not spelled out: the goal is a config constant,
    // and a hardcoded "50" in the one line the player reads at the end is
    // exactly how the two drifted apart in the first place.
    char win[64];
    if (zh)
        std::snprintf(win, sizeof win, "你活了整整%d天", WIN_DAYS);
    else
        std::snprintf(win, sizeof win, "You survived %d days", WIN_DAYS);
    textRow(window, font, win,
            56, sf::Color(100, 220, 100), 280.f);

    textRow(window, font,
            zh ? "末日圣所的门，真的存在。你走了进去。"
               : "The Last Sanctuary's door was real. You walked in.",
            20, sf::Color(220, 220, 200), 400.f);

    textRow(window, font,
            zh ? "任意键 新游戏   Esc 返回主菜单"
               : "Any key: New Game   Esc: Main Menu",
            20, sf::Color(200, 200, 200), 480.f);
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
            zh ? "任意键 重生   Esc 返回主菜单"
               : "Any key: Respawn   Esc: Main Menu",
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

            // ── Durability/lifetime strip: thin bar on the slot's bottom
            //    inner edge, for anything with a REAL lifetime (weapons'
            //    hits-left; the torch's fuel since task 4) — everything else
            //    keeps dur 0 and draws nothing. Shape-only, works without
            //    the font; green/amber/red at 50/25% so a glance reads
            //    "almost dead". Weapons never stack (count 1), so the corner
            //    count can't collide with the bar; the TORCH may stack — the
            //    bar is the FRONT stick's fuel and the count (drawn when >1)
            //    is the remaining sticks.
            if (itemDef(st.type).category == ItemCategory::Weapon ||
                itemDef(st.type).durability > 0) {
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
                // 12, not 8: st.count is a full int and GCC 11 measures the
                // worst case ("-2147483648" = 11 chars + NUL) against the
                // buffer, so 8 trips -Wformat-truncation. The stack ceiling
                // (STACK_MAX = 64) means two digits ever reach here, but the
                // compiler cannot know that — sizing for the type's range is
                // the fix that does not depend on an unrelated constant.
                char num[12];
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
        // Same numbers the craft panel shows (craftRowStats): the label is
        // the ONLY place the game tells you what the held thing does, so a
        // name alone left 长矛 and 铁管 indistinguishable in hand too.
        // Materials with nothing to decide still get a bare name.
        const std::string chip = craftRowStats(lang == Lang::ZH, d);
        const std::string label =
            chip.empty() ? std::string(nm) : std::string(nm) + "  " + chip;
        CachedText ct = cachedText(font, std::string_view(label), 16);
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

