#pragma once

#include <SFML/Graphics.hpp>

#include <filesystem>
#include <string>

// ── Full-screen scene post-processing (GLSL) ───────────────────────────
// Owns the ONE fragment program the game uses (shaders/postfx.frag): the
// scene is rendered into an offscreen sf::RenderTexture and composited
// through this shader — grade, room-edge ambient, night, lantern, vignette,
// hurt pulse and grain/dither in a single pass. Everything drawn AFTER the
// composite (HUD, hotbar, toast, banners, pause/death/menu text) goes
// straight to the window and is never touched.
//
// GRACEFUL BY CONSTRUCTION: `ok` is true only when every gate passed —
// APOC_NO_SHADER not set, sf::Shader::isAvailable(), and the program
// actually compiled. Any other outcome (no GLSL driver, missing file,
// compile error, render-target allocation failure) leaves `ok` false and
// the caller keeps the plain, unshaded render path.
struct PostFx {
    sf::Shader shader;

    bool        ok = false;   // usable this run?
    std::string status;       // why/why not — printed on the [shader] line

    // Probe + load. `shadersDir` is the directory holding postfx.frag
    // (shaders/ next to fonts/ and sounds/, copied by copy_assets).
    // Returns `ok`.
    bool init(const std::filesystem::path& shadersDir);

    // Everything the shader needs for ONE frame. Only applied while `ok`.
    struct Frame {
        sf::Vector2f view{800.f, 800.f}; // logical view size in px (also the
                                         // room grid: one room == one view)
        float        time   = 0.f;      // seconds (grain phase)
        float        dark   = 0.f;      // darkness() 0..1
        sf::Color    nightTop{};        // sky zenith colour
        sf::Color    nightBot{};        // sky horizon colour
        float        nightATop = 0.f;   // night opacity, zenith   (0..1)
        float        nightABot = 0.f;   // night opacity, horizon  (0..1)
        sf::Vector2f light{0.f, 0.f};   // lantern centre, uv (y down)
        // Lantern pool radius in view-fraction units (uLightR): outer edge
        // of the light island, inner edge = radius/18 — the exact shape the
        // shader's hardcoded 0.36/0.02 pair had, so a caller that leaves the
        // default draws the old pool. renderGameAndPause() lerps it on
        // darkness() between LANTERN_RADIUS_DAY/NIGHT (config.hpp); the pool
        // term itself is scaled by uDark, so at full daylight this value
        // cannot change a single pixel.
        float        lightR  = 0.36f;   // == the pre-lantern hardcoded radius
        float        hurt    = 0.f;     // hurt pulse 0..1
        sf::Vector2f camera{0.f, 0.f};  // camera centre, world px
        float        ambient = 0.f;     // room-edge ambient 0..1
    };
    void apply(const Frame& f);
};
