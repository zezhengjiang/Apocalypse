#include "sprite_selftest.hpp"

#include "config.hpp"
#include "player_sprites.hpp"

#include <SFML/Graphics.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

struct Box {
    bool hit = false;
    int  l = 0, t = 0, r = -1, b = -1;
    int  w() const { return r - l + 1; }
    int  h() const { return b - t + 1; }
    float cx() const { return 0.5f * float(l + r + 1); }
};

bool isGreen(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    const unsigned ru = r, gu = g, bu = b;
    return gu > ru + 40u && gu > bu + 40u; // art greens, not white/olive/black
}

// NOTE: source art sits on TRANSPARENT, rendered art sits on BLACK.
// Composite the source over black first so the green test sees the same edge
// pixels the framebuffer does — otherwise the semi-transparent AA fringe stays
// green-tinted on the source but darkens to near-black when rendered, and the
// two measured boxes disagree by a few rows (this was a false FAIL on
// forward/backward step_right).
std::array<std::uint8_t, 3> compositeOverBlack(std::uint8_t r, std::uint8_t g,
                                               std::uint8_t b, std::uint8_t a) {
    const unsigned u = a;
    return {std::uint8_t((unsigned(r) * u + 127u) / 255u),
            std::uint8_t((unsigned(g) * u + 127u) / 255u),
            std::uint8_t((unsigned(b) * u + 127u) / 255u)};
}

Box findGreen(const sf::Image& im, bool srcSpace) {
    Box out;
    auto sz = im.getSize();
    const std::uint8_t* p = im.getPixelsPtr();
    for (unsigned y = 0; y < sz.y; ++y)
        for (unsigned x = 0; x < sz.x; ++x) {
            const std::uint8_t* q = p + (y * sz.x + x) * 4;
            if (q[3] <= 8) continue;
            std::uint8_t r = q[0], g = q[1], b = q[2];
            if (srcSpace) {
                auto rgb = compositeOverBlack(r, g, b, q[3]);
                r = rgb[0]; g = rgb[1]; b = rgb[2];
            }
            if (isGreen(r, g, b)) {
                if (!out.hit) {
                    out.hit = true; out.l = out.r = int(x); out.t = out.b = int(y);
                } else {
                    if (int(x) < out.l) out.l = int(x);
                    if (int(x) > out.r) out.r = int(x);
                    if (int(y) < out.t) out.t = int(y);
                    if (int(y) > out.b) out.b = int(y);
                }
            }
        }
    return out;
}

std::filesystem::path framePath(const std::filesystem::path& dir, Dir d, Frame f) {
    return dir / ("face_" + std::string(dirFileName(d)) + "_" +
                  std::string(frameFileName(f)) + ".png");
}

} // namespace

bool runSpriteSelfTest(sf::RenderWindow& window, const PlayerSprites& sprites,
                       const std::filesystem::path& playerDir, int& exitCode) {
    const char* ev = std::getenv("APOC_SELFTEST");
    if (!ev || !*ev || *ev == '0') return false;

    exitCode = 1;
    const float frameScale = sprites.scale();
    if (frameScale <= 0.f) {
        std::printf("[selftest] FAIL: frameScale=0 (textures missing)\n");
        window.close();
        return true;
    }

    constexpr int   D_COUNT = PlayerSprites::kDirCount;
    constexpr int   F_COUNT = PlayerSprites::kFrameCount;
    constexpr float AX = 200.f, AY = 200.f;   // offscreen anchor

    sf::RenderTexture rt({400u, 400u});
    Box src[D_COUNT][F_COUNT], got[D_COUNT][F_COUNT];
    unsigned cwArr[D_COUNT][F_COUNT] = {}, chArr[D_COUNT][F_COUNT] = {};

    if (rt.getSize().x == 0 || rt.getSize().y == 0) {
        std::printf("[selftest] FAIL: RenderTexture creation failed\n");
        window.close();
        return true;
    }

    for (int d = 0; d < D_COUNT; ++d) {
        for (int f = 0; f < F_COUNT; ++f) {
            const Dir   di = Dir(d);
            const Frame fi = Frame(f);
            sf::Image im;
            if (im.loadFromFile(framePath(playerDir, di, fi))) {
                src[d][f] = findGreen(im, true);
                auto s2 = im.getSize();
                cwArr[d][f] = s2.x;
                chArr[d][f] = s2.y;
            }
            // Draw with the game's own sprite (same origin/scale code path).
            sf::Sprite s = sprites.sprite(di, fi);
            rt.clear(sf::Color::Black);
            s.setPosition({AX, AY});
            rt.draw(s);
            rt.display();
            got[d][f] = findGreen(rt.getTexture().copyToImage(), false);
        }
    }

    // Predict each edge from the SOURCE pixels plus the anchors the sprite
    // ACTUALLY uses (sprites.originX/originY), so this asserts the shipped
    // anchor math against rendered pixels — not against a copy of itself.
    auto predTop = [&](int d, int f) {
        return AY + (float(src[d][f].t) - sprites.originY(Dir(d), Frame(f))) * frameScale;
    };
    auto predBot = [&](int d, int f) {
        return AY + (float(src[d][f].b + 1) - sprites.originY(Dir(d), Frame(f))) * frameScale;
    };
    auto predCX = [&](int d, int f) {
        return AX + (src[d][f].cx() - sprites.originX(Dir(d))) * frameScale;
    };

    // Detect a vertically flipped FBO readback (texture origin quirk).
    float errNormal = 0.f, errFlipped = 0.f;
    for (int d = 0; d < D_COUNT; ++d)
        for (int f = 0; f < F_COUNT; ++f)
            if (got[d][f].hit && src[d][f].hit) {
                errNormal += std::fabs(float(got[d][f].t) - predTop(d, f)) +
                             std::fabs(float(got[d][f].b) - predBot(d, f));
                errFlipped += std::fabs((400.f - float(got[d][f].b)) - predTop(d, f)) +
                              std::fabs((400.f - float(got[d][f].t)) - predBot(d, f));
            }
    const bool flipped = errFlipped + 1.f < errNormal;

    int fails = 0;
    std::printf("[selftest] dir/frame      drawn     aspect got/src  old     dTop   dBot   dCX\n");
    for (int d = 0; d < D_COUNT; ++d) {
        for (int f = 0; f < F_COUNT; ++f) {
            const std::string name =
                std::string(dirFileName(Dir(d))) + "/" + frameFileName(Frame(f));
            if (!got[d][f].hit || !src[d][f].hit) {
                std::printf("[selftest] %-12s FAIL: no pixels (src=%d got=%d)\n",
                            name.c_str(), int(src[d][f].hit), int(got[d][f].hit));
                ++fails;
                continue;
            }
            float gl = float(got[d][f].l), gr = float(got[d][f].r);
            float gt = flipped ? 400.f - float(got[d][f].b) : float(got[d][f].t);
            float gb = flipped ? 400.f - float(got[d][f].t) : float(got[d][f].b);
            float aGot = (gr - gl + 1.f) / (gb - gt + 1.f);
            float aSrc = float(src[d][f].w()) / float(src[d][f].h());
            float aRel = std::fabs(aGot / aSrc - 1.f);
            // What the OLD non-uniform formula would have produced.
            float aOld = (float(src[d][f].w()) * SPRITE_PX / float(cwArr[d][f])) /
                         (float(src[d][f].h()) * SPRITE_PX / float(chArr[d][f]));
            float dTop = gt - predTop(d, f);
            float dBot = gb - predBot(d, f);
            float dCX  = 0.5f * (gl + gr) - predCX(d, f);

            bool okSize = (gr - gl + 1.f <= SPRITE_PX + 2.f) &&
                          (gb - gt + 1.f <= SPRITE_PX + 2.f);
            bool ok = aRel <= 0.05f && okSize &&
                      std::fabs(dTop) <= 2.5f && std::fabs(dBot) <= 2.5f &&
                      std::fabs(dCX) <= 2.5f;
            if (!ok) ++fails;
            std::printf("[selftest] %-12s %s  %4.0fx%-4.0f %.3f/%.3f  %.3f  %+5.1f  %+5.1f  %+5.1f\n",
                        name.c_str(), ok ? "PASS" : "FAIL",
                        gr - gl + 1.f, gb - gt + 1.f, aGot, aSrc, aOld,
                        dTop, dBot, dCX);
        }
    }
    std::printf("[selftest] %s (fails=%d, flipped_readback=%d, scale=%.4f)\n",
                fails ? "FAIL" : "PASS", fails, int(flipped), frameScale);
    window.close();
    exitCode = fails ? 1 : 0;
    return true;
}
