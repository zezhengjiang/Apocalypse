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
// function): the game is single-threaded. "The font outlives all uses"
// holds for the whole run but NOT for process exit: the cache is static
// while uiFont_ belongs to main()'s local Game, so exit() would destroy
// the cache after the font. clearTextCache() below — called from
// Game::~Game(), before uiFont_ dies — is what keeps it true.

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
// sf::Font rasterizes each glyph ONCE, at the pixel size it is handed, into an
// atlas; the HUD then draws it through the 800×800 logical view. Measured on
// this repo's font with FreeType: size 15 yields a 10×11-texel bitmap, which
// is also its on-screen size at the default window — the atlas is exactly 1:1
// THERE and nothing is lost. The loss appears when the window is bigger than
// 800×800: the same 10×11 bitmap is then stretched to 20×22, 30×33, ... and
// that magnification is the mosaic. Re-rasterizing at the real pixel density
// and drawing the text scaled back down by the same factor keeps the logical
// shape while giving the GPU that many more texels to sample from.
//
// LAYOUT IS PINNED TO density 1, ON PURPOSE. FreeType rounds advance widths
// and bitmap bearings to whole pixels SEPARATELY AT EACH SIZE, so
// bounds(size*d)/d is NOT bounds(size) — measured against this repo's own
// font: up to 5 logical px of horizontal drift for a 10-glyph string at 2x
// ("1234567890" at size 15), growing with string length. Centering from that
// box would visibly slide the HUD clock/counter. So the cached bounds always
// come from the density-1 measurement (the authoritative layout), and the
// density only changes how densely the glyphs are RASTERIZED. Result: a
// bigger window gets crisper text with byte-identical placement.
//
// Default 1.0 keeps the native path EXACTLY as it was: same raster size,
// same draw scale (none), same bounds, same single allocation — the A/B
// screenshot harness's byte-identical gate is untouched.
inline float& textRasterDensity() {
    static float density = 1.f;
    return density;
}

namespace text_cache_detail {
struct Entry {
    std::string key; // "rasterSize\nlogicalSize\nutf8"
    std::unique_ptr<sf::Text> text;
    sf::FloatRect bounds; // ALWAYS the density-1 box (see above)
};

// The one cache. Named (rather than a static inside cachedText()) so
// clearTextCache() below can reach it; an inline function's local static
// has exactly one instance across every TU that includes this header, and
// so does this.
inline std::vector<Entry>& entries() {
    static std::vector<Entry> cache;
    return cache;
}
} // namespace text_cache_detail

// ── Teardown: drop the cache while the font is still alive ────────────
// sf::Text keeps a raw `const Font*` (SFML stores `m_font = &font`) plus a
// shared harfbuzz shaper built on that font's FT_Face. The cache is a
// static, so exit() destroys it — but uiFont_ belongs to main()'s LOCAL
// Game, which is already gone by then. Uncleared, the last sf::Text is
// torn down against an already-freed face and hb_font_destroy() ->
// FT_Done_Face() reads freed memory: a use-after-free that segfaults on
// the CI runner's freetype 2.13.2 / harfbuzz 8.3.0 while Arch's 2.15.0 /
// 15.2.0 happens to survive it — which is why every local gate stayed
// green while CI died at exit with all of its assertions already printed
// PASS.
//
// Game::~Game() calls this from the destructor BODY, before any member
// (uiFont_ included) is destroyed, restoring the order every frame of the
// run already had: text dies first, font dies after.
inline void clearTextCache() { text_cache_detail::entries().clear(); }

inline CachedText cachedText(const sf::Font& font, std::string_view utf8,
                             unsigned size) {
    auto& cache = text_cache_detail::entries();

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

    // The layout authority: measured at the LOGICAL size, whatever the raster
    // density is. Skipped at density 1, where the drawn text IS the layout text
    // (so the native path allocates exactly as it always did — one sf::Text).
    // At higher densities this is a second throwaway sf::Text, built once per
    // (text, size) thanks to the cache: a few dozen allocations at boot for the
    // whole UI vocabulary.
    const bool sameSize = rasterSize == size;
    sf::FloatRect b;
    if (!sameSize) {
        sf::Text layout(font, sf::String::fromUtf8(utf8.begin(), utf8.end()));
        layout.setCharacterSize(size);
        b = layout.getLocalBounds();
    }

    auto t = std::make_unique<sf::Text>(
        font, sf::String::fromUtf8(utf8.begin(), utf8.end()));
    t->setCharacterSize(rasterSize);
    if (!sameSize) {
        // Draw at 1/density so the glyph lands at the requested LOGICAL size.
        t->setScale({1.f / density, 1.f / density});
    } else {
        b = t->getLocalBounds(); // density 1: the drawn text IS the layout
    }
    auto* raw = t.get();
    cache.push_back({key, std::move(t), b});
    return {*raw, b};
}
