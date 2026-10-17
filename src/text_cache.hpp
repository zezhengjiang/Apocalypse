#pragma once

// ── Per-frame sf::Text cache ──────────────────────────────────────────
// Constructing an sf::Text costs ~1.4 ms each under this project's
// Debug/-O0 build (the string conversion + glyph lookup dominate), so the
// old pattern "new Text every frame" burned 35-50 ms per frame once the
// HUD + hotbar + toast all drew text (measured: see APOC_PERF). This
// cache keys on (utf8 content, pixel size) — the content IS the identity,
// since keys are stable strings like "生命值"/"42"/"拾取面包" — and hands
// back a reused sf::Text plus its cached local bounds. Per frame the
// caller only does setFillColor()/setPosition()/draw(), the cheap path
// (~0.003 ms per label).
//
// Single process-wide cache (Meyers singleton inside the inline
// function): the game is single-threaded and the font outlives all uses.

#include <SFML/Graphics.hpp>

#include <algorithm> // std::clamp
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct CachedText {
    sf::Text&     text;
    sf::FloatRect bounds; // cached getLocalBounds() — unchanged for a key
};

// ── Integer-anchored text placement (THE blur fix) ────────────────────
// sf::Text positioned at fractional pixels samples the glyph atlas
// between texels: measured on this game's 1:1 800×800 view, a +0.5 px
// anchor under linear filtering drops mean edge gradient from 197.4 to
// 144.6 per ink pixel (−27%) and smears 634 extra gray pixels — that is
// the "blurry text". Every placement funnels through HERE: layout math
// (centering, bounds offsets, ink anchoring) stays floating-point, only
// the FINAL position floors to whole pixels.
inline void placeText(CachedText& ct, float x, float y) {
    ct.text.setPosition({std::floor(x), std::floor(y)});
}

// ── Glyph raster density (the second half of the "blurry text" fix) ───
// sf::Font rasterizes each glyph ONCE, at the pixel size it is asked for,
// into an atlas. The game draws its HUD through the 800×800 logical view,
// but the framebuffer is whatever the user's window is — so at any window
// larger than 800×800 every glyph was a 14 px bitmap MAGNIFIED (nearest:
// hard mosaic blocks; linear: soft mush). Re-rasterizing at the real pixel
// density and drawing the text scaled back down by the same factor gives
// the identical logical layout with that many more texels behind it.
//
// Default 1.0 keeps the native path BIT-FOR-BIT as it was: one texel per
// pixel, integer anchors, so the A/B screenshot harness's byte-identical
// gate on the 800×800 default window is untouched.
inline float& textRasterDensity() {
    static float density = 1.f;
    return density;
}

inline CachedText cachedText(const sf::Font& font, std::string_view utf8,
                             unsigned size) {
    struct Entry {
        std::string key; // "rasterSize\nlogicalSize\nutf8"
        std::unique_ptr<sf::Text> text;
        sf::FloatRect bounds;
    };
    static std::vector<Entry> cache;

    // Quantise the density so a window drag doesn't mint an unbounded number
    // of atlas entries at slightly different sizes; 0.25 steps are well below
    // what the eye can tell apart here.
    const float density =
        std::clamp(std::round(textRasterDensity() * 4.f) / 4.f, 1.f, 4.f);
    const unsigned rasterSize =
        std::max(1u, static_cast<unsigned>(std::lround(float(size) * density)));

    std::string key;
    key.reserve(utf8.size() + 16);
    key += std::to_string(rasterSize);
    key += '\n';
    key += std::to_string(size); // logical size, so the down-scale is explicit
    key += '\n';
    key.append(utf8);

    for (auto& e : cache)
        if (e.key == key)
            return {*e.text, e.bounds};

    auto t = std::make_unique<sf::Text>(
        font, sf::String::fromUtf8(utf8.begin(), utf8.end()));
    t->setCharacterSize(rasterSize);
    // Draw at 1/density so the glyph lands at the requested LOGICAL size.
    t->setScale({1.f / density, 1.f / density});
    // Bounds are reported in the caller's logical units: getLocalBounds() is
    // in raster pixels (scaled away at draw time), so divide it back. Every
    // existing centering/anchor computation therefore keeps working and keeps
    // producing the same numbers it did at density 1 (where this is a no-op).
    sf::FloatRect b = t->getLocalBounds();
    b.position.x /= density;
    b.position.y /= density;
    b.size.x /= density;
    b.size.y /= density;
    auto* raw = t.get();
    cache.push_back({key, std::move(t), b});
    return {*raw, b};
}
