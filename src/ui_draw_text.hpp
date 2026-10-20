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

#include <SFML/Graphics.hpp>

#include <cstdint>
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

// Ink-TOP anchored, left edge at x (row lists that scroll with their own
// bounds — menu/pause rows in ui.cpp, panel rows in ui_craft.cpp).
inline void textLeft(sf::RenderWindow& window, const sf::Font& font,
                     std::string_view utf8, unsigned size, sf::Color color,
                     float x, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, x - ct.bounds.position.x, y - ct.bounds.position.y);
    window.draw(ct.text);
}

// Ink-TOP anchored, RIGHT edge at rightX (right-aligned chips: the craft
// panel's stat column, so numbers line up regardless of name length).
inline void textRight(sf::RenderWindow& window, const sf::Font& font,
                      std::string_view utf8, unsigned size, sf::Color color,
                      float rightX, float y) {
    CachedText ct = cachedText(font, utf8, size);
    ct.text.setFillColor(color);
    placeText(ct, rightX - ct.bounds.size.x - ct.bounds.position.x,
              y - ct.bounds.position.y);
    window.draw(ct.text);
}

// Modal dim in PIXEL space: drawn in the base view it would only cover the
// 800×800 area, leaving the letterbox strips bright — they must read as
// "inactive too". An explicit 1-unit-per-pixel view covers the whole
// framebuffer (window.getDefaultView() does NOT: it is the view the target
// was CREATED with, and a WM resize would leave the bottom strip short).
// The caller's view is restored before we return. Shared by the browser
// (ui.cpp) and the row-list panels (ui_craft.cpp).
inline void modalDim(sf::RenderWindow& window, std::uint8_t alpha) {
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

} // namespace ui_draw
