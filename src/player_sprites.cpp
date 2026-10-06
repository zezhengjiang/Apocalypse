#include "player_sprites.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

const char* dirFileName(Dir d) {
    switch (d) {
        case Dir::Down:  return "forward";
        case Dir::Up:    return "backward";
        case Dir::Left:  return "left";
        case Dir::Right: return "right";
        default:         return "forward";
    }
}

const char* frameFileName(Frame f) {
    switch (f) {
        case Frame::Idle:      return "idle";
        case Frame::StepLeft:  return "step_left";
        case Frame::StepRight: return "step_right";
        default:               return "idle";
    }
}

static std::filesystem::path framePath(const std::filesystem::path& dir,
                                       Dir d, Frame f) {
    return dir / ("face_" + std::string(dirFileName(d)) + "_" +
                  std::string(frameFileName(f)) + ".png");
}

PlayerSprites::ContentBox PlayerSprites::measureContent(const sf::Image& img) {
    // Measure the opaque bounding box (alpha > 8 ignores the AA fringe).
    ContentBox b;
    auto sz = img.getSize();
    const std::uint8_t* px = img.getPixelsPtr();
    for (unsigned y = 0; y < sz.y; ++y)
        for (unsigned x = 0; x < sz.x; ++x) {
            if (px[(y * sz.x + x) * 4 + 3] > 8) {
                if (!b.any) {
                    b.x0 = b.x1 = int(x); b.y0 = b.y1 = int(y); b.any = true;
                } else {
                    b.x0 = std::min(b.x0, int(x)); b.x1 = std::max(b.x1, int(x));
                    b.y0 = std::min(b.y0, int(y)); b.y1 = std::max(b.y1, int(y));
                }
            }
        }
    return b;
}

void PlayerSprites::load(const std::filesystem::path& playerDir) {
    // FIX: the art is NOT square (190×307…340 canvases, ~174×286…317
    // content). The old code force-scaled every frame to SPRITE_PX×SPRITE_PX,
    // stretching the character ~1.6–1.8× horizontally, AND used a per-frame
    // scale ratio that differed between idle/step frames, so the whole body
    // "pulsed" in size on every animation step. Measure each frame's opaque
    // content box and apply ONE uniform scale shared by every frame instead.
    for (int d = 0; d < kDirCount; ++d) {
        for (int f = 0; f < kFrameCount; ++f) {
            const auto path = framePath(playerDir, Dir(d), Frame(f));
            sf::Image img;
            if (!img.loadFromFile(path)) {
                std::cerr << "[Apocalypse] Failed to load texture: " << path << std::endl;
                continue;
            }
            const ContentBox b = measureContent(img);
            if (!b.any) {
                std::cerr << "[Apocalypse] Empty texture: " << path << std::endl;
                continue;
            }
            if (!textures_[d][f].loadFromImage(img)) {
                std::cerr << "[Apocalypse] Failed to upload texture: " << path << std::endl;
                continue;
            }
            // Minification filter: these frames draw at frameScale ≈ 0.23
            // (≈4.4× down), where NEAREST drops rows and makes the sprite
            // crawl at the pixel level. Linear + a mip chain samples the
            // average of the source area instead — the artwork stays sharp
            // (it is still drawn 1:1 or smaller, never upscaled) and the
            // edges stop aliasing. Gated by the sprite selftest: if the
            // filtered readback moves an edge more than the assertions
            // allow, this must go back to NEAREST.
            textures_[d][f].setSmooth(true);
            // nodiscard: a failed mip chain is NOT fatal — linear
            // minification alone still beats NEAREST at 4.4× down.
            if (!textures_[d][f].generateMipmap())
                std::cerr << "[Apocalypse] mipmap generation failed: " << path
                          << std::endl;
            boxes_[d][f] = b;
        }
    }

    // One shared uniform scale: fit the largest content box into SPRITE_PX².
    float maxContentW = 0.f, maxContentH = 0.f;
    for (int d = 0; d < kDirCount; ++d)
        for (int f = 0; f < kFrameCount; ++f)
            if (boxes_[d][f].any) {
                maxContentW = std::max(maxContentW, float(boxes_[d][f].width()));
                maxContentH = std::max(maxContentH, float(boxes_[d][f].height()));
            }
    frameScale_ = (maxContentW > 0.f && maxContentH > 0.f)
        ? std::min(SPRITE_PX / maxContentW, SPRITE_PX / maxContentH)
        : 0.f; // 0 → sprites render as nothing (all loads failed), never /0

    // Drawn extents around the anchor: horizontal = HALF-WIDTH (max distance
    // of any frame's content edge from the anchor, covers the l/r stride
    // lean so the drawn sprite never pokes past the collision box), vertical
    // = full height hanging below the anchor. These ARE the collision box
    // and the HUD fade-overlap box, so what you see is exactly what collides.
    float maxHalfW = 0.f;
    for (int d = 0; d < kDirCount; ++d)
        for (int f = 0; f < kFrameCount; ++f)
            if (boxes_[d][f].any && boxes_[d][0].any) {
                const float cx0 = boxes_[d][0].centerX();
                maxHalfW = std::max(maxHalfW,
                    std::max(std::fabs(float(boxes_[d][f].x0) - cx0),
                             std::fabs(float(boxes_[d][f].x1 + 1) - cx0)));
            }
    sprHalfW_  = maxHalfW * frameScale_;
    sprDrawH_  = maxContentH * frameScale_;

    // Anchor per direction: horizontal = the IDLE frame's content centre
    // (keeps the torso from swaying between frames while the l/r stride lean
    // stays); vertical = the content TOP for EVERY direction.
    // forward/backward art is head-aligned (y0 identical), left/right art is
    // feet-aligned (y1 identical, head dips by design) — top-anchoring l/r
    // thus leaves ≤1.2px of foot bob, which is invisible, while
    // per-direction anchoring would make the WHOLE body jump ~66px (a full
    // sprite height) the instant the player turns between forward and left,
    // and desync the collision box from the art.
    for (int d = 0; d < kDirCount; ++d) {
        const ContentBox* ref = &boxes_[d][0];
        if (!ref->any)
            for (int f = 0; f < kFrameCount && !ref->any; ++f) ref = &boxes_[d][f];
        originX_[d] = ref->any ? ref->centerX() : 0.f;
        for (int f = 0; f < kFrameCount; ++f)
            originY_[d][f] = boxes_[d][f].any ? float(boxes_[d][f].y0) : 0.f;
    }
}

sf::Sprite PlayerSprites::sprite(Dir d, Frame f) const {
    const int di = static_cast<int>(d);
    const int fi = static_cast<int>(f);
    sf::Sprite s(textures_[di][fi]);
    if (frameScale_ <= 0.f || !boxes_[di][fi].any) {
        s.setScale({0.f, 0.f}); // renders as nothing, but never NaN/Inf
        return s;
    }
    s.setOrigin({originX_[di], originY_[di][fi]});
    s.setScale({frameScale_, frameScale_}); // UNIFORM: aspect ratio preserved
    return s;
}
