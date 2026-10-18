// ── APOC_RENDER_TEST harness (its own file: one harness, one file) ─────────
// Pins the SHARPNESS contracts added with the resolution work — the parts a
// future edit could silently undo, and the parts a dev sandbox without a
// display cannot check visually:
//
//   1. cachedText() at density 1 is an EXACT no-op. The default window is
//      800×800, so density is exactly 1.0 there; if the raster size, the draw
//      scale, or the reported bounds drift at density 1, the A/B screenshot
//      harness's byte-identical gate breaks for reasons unrelated to whatever
//      change is actually under test.
//   2. Density is clamped: a silly env value cannot mint a 0-px glyph.
//   3. The bounds the caller sees are LOGICAL units at every density, so all
//      the existing centering math stays density-independent.
//   4. A denser setting really does rasterize more texels (the point of the
//      whole change) — asserted on the atlas character size itself.
//
// Needs no window, only a loadable font; with no font it SKIPs (77) like every
// other gate here — never a fake pass.

#include "game.hpp"
#include "text_cache.hpp"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

int Game::renderSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[render] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };

    if (!uiFontOk_) {
        std::printf("SKIP 77: no UI font loaded — nothing to rasterize\n");
        return 77;
    }

    // The HUD's real sizes (FONT_SIZE/DAY_SIZE/CLOCK_SIZE in ui_hud.cpp) plus
    // the menu/modal ones, each with a representative CJK/ASCII sample.
    const unsigned    sizes[]   = {11, 13, 14, 15, 16, 18};
    const char*       samples[] = {"生命值", "42", "第 3 天", "06:00", "A", "拾取面包"};
    const std::size_t n         = sizeof(sizes) / sizeof(*sizes);

    // ── 1. density 1 == the exact pre-change result ──
    textRasterDensity() = 1.f;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned    size = sizes[i];
        const std::string s    = samples[i];

        // What the pre-change code produced: a plain sf::Text at `size`.
        sf::Text plain(uiFont_, sf::String::fromUtf8(s.begin(), s.end()));
        plain.setCharacterSize(size);
        const sf::FloatRect want = plain.getLocalBounds();

        const CachedText got = cachedText(uiFont_, s, size);
        const bool samePos =
            got.bounds.position.x == want.position.x &&
            got.bounds.position.y == want.position.y;
        const bool sameSize =
            got.bounds.size.x == want.size.x && got.bounds.size.y == want.size.y;

        char what[144];
        std::snprintf(what, sizeof(what),
                      "density 1: size %2u box is the untouched original "
                      "(%.2fx%.2f)", size, want.size.x, want.size.y);
        check(samePos && sameSize, what);
    }

    // ── 2. a denser setting rasterizes more texels ──
    // This is the actual mechanism that de-blurs text on a big window.
    //
    // NOTE: CachedText holds a REFERENCE into the cache vector, so a later
    // cachedText() call for an unseen key can reallocate it and dangle that
    // reference. Every assertion below therefore reads what it needs from one
    // handle BEFORE making the next call, and copies bounds (a value) rather
    // than relying on the reference outliving an insert.
    textRasterDensity() = 2.f;
    const unsigned at2 = cachedText(uiFont_, "生命值", 15).text.getCharacterSize();

    textRasterDensity() = 4.f;
    const unsigned at4 = cachedText(uiFont_, "生命值", 15).text.getCharacterSize();

    check(at2 == 30u,
          "density 2: size 15 rasterizes at character size 30 (2x texels)");
    check(at4 == 60u,
          "density 4: size 15 rasterizes at character size 60 (4x texels)");

    // ── 3. bounds are EXACTLY density-independent (layout pin) ──
    // This is the assertion that caught a real defect in the first version of
    // the density change: it used to divide the raster-pixel box back by the
    // density and assume that reproduced the density-1 box. It does NOT.
    // FreeType rounds advance widths and bearings to whole pixels separately
    // at every size, so the error accumulates per glyph — measured against
    // this repo's font, "1234567890" at size 15 drifted 5 logical px under 2x.
    // Centering from that box slides the HUD clock/counter.
    //
    // The fix is that bounds now always come from a density-1 measurement, so
    // the contract is EXACT equality, not "close enough". If someone ever
    // reintroduces the /density correction this fails immediately.
    textRasterDensity() = 1.f;
    const sf::FloatRect box1 = cachedText(uiFont_, "生命值", 15).bounds;
    textRasterDensity() = 4.f;
    const sf::FloatRect box4 = cachedText(uiFont_, "生命值", 15).bounds;

    const bool exactBox =
        box1.position.x == box4.position.x && box1.position.y == box4.position.y &&
        box1.size.x == box4.size.x && box1.size.y == box4.size.y;
    check(exactBox,
          "density 1 vs 4: reported box is bit-identical (layout pinned to 1x)");

    // And the long-string case that exposed the drift: a 10-glyph run must not
    // move either, since that is where the per-glyph rounding piled up.
    textRasterDensity() = 1.f;
    const sf::FloatRect run1 = cachedText(uiFont_, "1234567890", 15).bounds;
    textRasterDensity() = 2.f;
    const sf::FloatRect run2 = cachedText(uiFont_, "1234567890", 15).bounds;
    check(run1.size.x == run2.size.x && run1.size.y == run2.size.y,
          "long run does not accumulate per-glyph rounding drift at 2x");

    // ── 4. clamping: a nonsense density cannot produce a 0-px glyph ──
    textRasterDensity() = -5.f;
    const unsigned atNeg = cachedText(uiFont_, "生命值", 15).text.getCharacterSize();
    const sf::FloatRect boxNeg = cachedText(uiFont_, "生命值", 15).bounds;
    check(boxNeg.size.x > 0.f && boxNeg.size.y > 0.f && atNeg > 0u,
          "negative density clamps to 1: glyph still has a real box (never 0px)");

    // Restore the native default so nothing after this sees a stale setting.
    textRasterDensity() = 1.f;

    std::printf("[render] %s (%d failure%s)\n",
                fails ? "FAILED" : "PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}