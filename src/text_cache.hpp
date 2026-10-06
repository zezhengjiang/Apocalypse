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

inline CachedText cachedText(const sf::Font& font, std::string_view utf8,
                             unsigned size) {
    struct Entry {
        std::string key; // "size\nutf8"
        std::unique_ptr<sf::Text> text;
        sf::FloatRect bounds;
    };
    static std::vector<Entry> cache;

    std::string key;
    key.reserve(utf8.size() + 8);
    key += std::to_string(size);
    key += '\n';
    key.append(utf8);

    for (auto& e : cache)
        if (e.key == key)
            return {*e.text, e.bounds};

    auto t = std::make_unique<sf::Text>(
        font, sf::String::fromUtf8(utf8.begin(), utf8.end()));
    t->setCharacterSize(size);
    const sf::FloatRect b = t->getLocalBounds();
    auto* raw = t.get();
    cache.push_back({key, std::move(t), b});
    return {*raw, b};
}
