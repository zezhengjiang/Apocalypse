#pragma once

// ── Shared UI text drawing (split helper; see the file map in ui.hpp) ────
// Two of ui.cpp's three anchors, lifted verbatim so the HUD TU and the
// menu/modal TU draw every glyph through the SAME placement code — the
// split may change FILE layout, never pixel layout.
//
// PERF (kept from ui.cpp): every sf::Text used to be constructed per frame
// — ~1.4 ms each in this Debug build (35-50 ms/frame once HUD+hotbar+toast
// all drew text). cachedText() reuses one sf::Text per (content, size);
// only colour/position are set per frame.
//
// PLACEMENT (kept): both anchors funnel through placeText(), so every glyph
// lands on a whole pixel — same "blur fix" as the HUD. Layout math may be
// fractional; only the final position is floored.

#include "text_cache.hpp"

#include <SFML/Graphics.hpp>

#include <string_view>

namespace ui_draw {

// Ink-TOP + left edge at (x, y): used for rows that scroll with their own
// bounds (menu/pause lists, death hints).
inline void textRow(sf::RenderWindow& window, const sf::Font& font,
                    std::string_view utf8, unsigned size, sf::Color color,
                    float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, (WIN_W - ct.bounds.size.x) / 2.f - ct.bounds.position.x, y);
    window.draw(ct.text);
}

// Ink-top anchored, centred on cx.
inline void textMid(sf::RenderWindow& window, const sf::Font& font,
                    std::string_view utf8, unsigned size, sf::Color color,
                    float cx, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, cx - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
              y - ct.bounds.position.y);
    window.draw(ct.text);
}

} // namespace ui_draw
