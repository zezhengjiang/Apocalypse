#pragma once

#include "config.hpp" // Dir, Frame

#include <SFML/Graphics.hpp>

#include <array>
#include <filesystem>

// ── Player sprite atlas (4 directions × 3 frames) ───────────────────
// Loads every animation frame, measures each frame's opaque content box,
// and derives ONE shared uniform scale plus per-frame anchors — see the
// implementation notes in player_sprites.cpp for why the naive
// "scale each texture to SPRITE_PX×SPRITE_PX" approach distorted the art.
class PlayerSprites {
public:
    static constexpr int kDirCount  = 4;
    static constexpr int kFrameCount = 3;

    // Load face_<dir>_<frame>.png from `playerDir`. Missing/empty files are
    // reported on stderr and skipped (that direction/frame draws nothing).
    void load(const std::filesystem::path& playerDir);

    // Build the sprite for one frame with origin/scale pre-applied, so the
    // caller only has to setPosition() it to the player's world position.
    // Returned BY VALUE: sf::Sprite has no default constructor and must bind
    // a texture, so none is stored as a member.
    sf::Sprite sprite(Dir d, Frame f) const;

    float scale()   const { return frameScale_; }  // 0 ⇒ nothing loaded
    float halfWidth() const { return sprHalfW_; }  // drawn half-extent from anchor
    float drawHeight() const { return sprDrawH_; } // drawn height below anchor

    // These ARE the collision box and the HUD-overlap box, so what you see
    // is exactly what collides:
    //   x ∈ [x − halfWidth(), x + halfWidth()]  ×  y ∈ [y, y + drawHeight()]
    float contentTop()   const { return 0.f; }
    float contentBottom() const { return sprDrawH_; }

    // Per-frame content boxes measured from source pixels (self-test uses
    // them to predict where each edge should land).
    struct ContentBox {
        int  x0 = 0, y0 = 0, x1 = -1, y1 = -1;
        bool any = false;
        int  width()  const { return x1 - x0 + 1; }
        int  height() const { return y1 - y0 + 1; }
        float centerX() const { return 0.5f * float(x0 + x1 + 1); }
    };

    const ContentBox& box(Dir d, Frame f) const { return boxes_[int(d)][int(f)]; }

    // Anchors the sprite ACTUALLY uses, in source pixels (self-test asserts
    // rendered pixels land exactly where these predict).
    float originX(Dir d) const { return originX_[int(d)]; }
    float originY(Dir d, Frame f) const { return originY_[int(d)][int(f)]; }

    static ContentBox measureContent(const sf::Image& img);

private:
    std::array<std::array<sf::Texture, kFrameCount>, kDirCount> textures_{};

    // Anchors in SOURCE pixels: originX_ = the direction's idle content
    // centre; originY_[d][f] = that frame's content TOP.
    std::array<float, kDirCount> originX_{};
    std::array<std::array<float, kFrameCount>, kDirCount> originY_{};

    float frameScale_ = 0.f;
    float sprHalfW_   = 0.f;
    float sprDrawH_   = 0.f;

    std::array<std::array<ContentBox, kFrameCount>, kDirCount> boxes_{};
};

// File-name parts, indexed by static_cast<int>(Dir/Frame).
const char* dirFileName(Dir d);    // "forward" | "backward" | "left" | "right"
const char* frameFileName(Frame f); // "idle" | "step_left" | "step_right"
