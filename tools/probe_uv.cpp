// ── Shader coordinate-convention probe (tools/probe_uv.cpp) ─────────────────
// WHY this file exists: postfx.frag's header claimed "gl_TexCoord[0].y runs
// DOWN"; it runs UP (measured: uv.y 252/255 at the window top, 3/255 at the
// bottom). The lie survived a whole bug-hunt sweep because every radius test
// sampled at the player — the MIRROR'S FIXED POINT — and only vertical
// gameplay (walking up, night) exposed it: the lantern pool tracked the
// player BACKWARDS. This probe re-measures the contract in 10 seconds, so
// the next pipeline change can't re-rotate uv silently.
//
//   build:  g++ -std=c++20 -O0 tools/probe_uv.cpp -o /tmp/probe_uv \
//               -lsfml-graphics -lsfml-window -lsfml-system
//   run:    /tmp/probe_uv        (needs a display; exit 0 = verdict printed)
//
// Channel 1 pins the dump's row-0 orientation (GL gl_FragCoord as witness),
// channel 2 reads uv.y at both window edges. Expect y-UP (top≈1, bottom≈0);
// anything else means postfx.frag's consumers must re-derive their flips.

// Convention probe v2 (SFML 3 APIs, the game's REAL path):
//   RT(white drawn at logical TOP half) -> fullscreen Sprite -> fragment
//   shader -> window dump (Texture::update(window)+copyToImage, the same
//   readback the APOC_SHOTS capture uses — menus have matched PNG rows,
//   so dump row0 = window top is already proven elsewhere).
// Signals per dump row: R = gl_FragCoord.y (GL y-UP anchor: HIGH at window
// top), G = uv.y at that fragment, B = how white the RT texel was that this
// fragment sampled. The verdict: given dump-row0=top and the anchor sane,
// does uv.y run 0→1 downward (sprite convention) or 1→0 (mirrored)?
#include <SFML/Graphics.hpp>
#include <cstdio>
int main() {
    sf::RenderWindow w(sf::VideoMode({400, 400}), "probe", sf::Style::None);
    w.setFramerateLimit(30);

    // 1) RT orientation: white into logical TOP half (position y 0..200).
    sf::RenderTexture rt;
    if (!rt.resize({400, 400})) { std::puts("rt resize FAILED"); return 2; }
    rt.clear(sf::Color::Black);
    sf::RectangleShape topHalf({400.f, 200.f});
    topHalf.setFillColor(sf::Color::White);
    topHalf.setPosition({0.f, 0.f}); // logical y 0..200
    rt.draw(topHalf);
    rt.display();
    const sf::Image rti = rt.getTexture().copyToImage();
    const sf::Color a = rti.getPixel({200, 10});   // texel row 10
    const sf::Color b = rti.getPixel({200, 390});  // texel row 390
    std::printf("[1] RT texel rows: row10=(%3d,%3d,%3d) row390=(%3d,%3d,%3d)"
                "  -> image row0 is RT-logical-top? %s\n",
                a.r, a.g, a.b, b.r, b.g, b.b, a.r > 200 ? "YES" : "NO");

    // 2) uv orientation through the game's exact composite path.
    const char* frag =
        "uniform sampler2D uS; uniform vec2 uRes;"
        "void main(){"
        "  vec2 uv = gl_TexCoord[0].xy;"
        "  float gy = gl_FragCoord.y / uRes.y;"   // GL y-UP: 1.0 at window top
        "  vec3 t = texture2D(uS, uv).rgb;"        // sample the RT (white TOP)
        "  gl_FragColor = vec4(gy, uv.y, t.r, 1.0);}";
    sf::Shader sh;
    if (!sh.loadFromMemory(frag, sf::Shader::Type::Fragment)) {
        std::puts("[2] shader FAILED");
        return 2;
    }
    sf::Texture rttex = rt.getTexture();
    sh.setUniform("uS", &rttex);   // the RT: white at LOGICAL top
    sh.setUniform("uRes", sf::Vector2f(400.f, 400.f));
    w.clear(sf::Color::Black);
    sf::Sprite sp(rt.getTexture()); // full rect; the game's comp sprite
    w.draw(sp, &sh);                 // SFML 3: shader as the RENDER STATE
    w.display();
    sf::Texture cap(w.getSize());
    cap.update(w); // same readback as game.cpp's capture()
    const sf::Image fb = cap.copyToImage();
    const sf::Color top = fb.getPixel({200, 4});
    const sf::Color bot = fb.getPixel({200, 395});
    std::printf("[2] dump row4   (window top):    R(fragY)=%3d G(uv.y)=%3d B(texel.r)=%3d\n", top.r, top.g, top.b);
    std::printf("[2] dump row395 (window bottom): R(fragY)=%3d G(uv.y)=%3d B(texel.r)=%3d\n", bot.r, bot.g, bot.b);
    std::printf("[2] dump row395 (window bottom): R(fragY)=%3d G(uv.y)=%3d\n", bot.r, bot.g);

    // 3) Which end does the sprite sample white from? (white was drawn at
    //    RT logical TOP.) A fourth G signal from the composite itself would
    //    need the real scene; instead: verify anchor first, then read G.
    const bool anchor = top.r > 200 && bot.r < 60; // dump row0 = top AND fragY y-up
    if (!anchor) {
        std::puts("[!] anchor failed (dump row0 may be bottom) — decide from G direction only");
        std::printf("    G(top)=%d G(bottom)=%d\n", top.g, bot.g);
    }
    const bool yDown = (top.g < 70 && bot.g > 185); // uv.y ≈0 at window TOP
    const bool yUp   = (top.g > 185 && bot.g < 70);  // uv.y ≈1 at window TOP
    std::printf("[3] SAMPLE: window-top took texel.r=%d (255=RT logical TOP)\n", top.b);
    std::printf("    -> texture read at window-top is %s -> the composite is %s\n",
                top.b > 200 ? "the TOP (picture right side up)" : "the BOTTOM (would be flipped)",
                top.b > 200 ? "CONSISTENT: sampling y-matches the picture" : "MIRRORED");
    std::printf("VERDICT: uv.y top=%d bottom=%d -> %s\n", top.g, bot.g,
                yDown ? "y-DOWN (comment honest)"
                : yUp   ? "y-UP (MIRRORED): CPU y-down consumers (uLight/uCam/top) disagree with uv -> pool+sky flip"
                : "AMBIGUOUS");
    return 0;
}
