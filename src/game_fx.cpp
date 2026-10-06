#include "game.hpp"

#include "district.hpp"
#include "save.hpp"
#include "sprite_selftest.hpp"
#include "survival.hpp"
#include "text_cache.hpp"
#include "ui.hpp"

#include <SFML/System/Err.hpp> // sf::err() — item-texture load failures

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

// ── Attack VFX: spawn, age and draw slash/impact/sparks ─────────────────────

// Facing unit vector (screen convention: +y is DOWN). enemy.cpp keeps its own
// copy inside ITS anonymous namespace; this one exists so the attack-VFX code
// can push the slash pivot in front of the body and drop the APOC_SWING test
// target in the facing lane without touching enemy.hpp/cpp at all — the
// collision harness's translation unit stays byte-for-byte as it was.
sf::Vector2f Game::facingVec(Dir d) {
    switch (d) {
        case Dir::Up:    return {0.f, -1.f};
        case Dir::Left:  return {-1.f, 0.f};
        case Dir::Right: return {1.f, 0.f};
        default:         return {0.f, 1.f}; // Down
    }
}
// ── Attack VFX ─────────────────────────────────────────────────────────
// Spawned ONLY by events: the swing block in updateGame pushes one arc per
// swing and one burst (+ sparks) per struck zombie. Nothing here runs on an
// idle frame — fxLive_ == 0 short-circuits both the update and the draw to
// a single integer compare, so the autostart/perf path cannot move.
//
// Drawing goes through `target`, i.e. INTO the scene RT while the shader is
// live (grade, room-edge ambient, night and vignette all pass over the
// effects) and straight to the window with APOC_NO_SHADER, where the very
// same sprites land — the render split only ever changes WHERE calls go.
void Game::spawnSlash() {
    const int di = static_cast<int>(player_.dir);
    if (di < 0 || di >= static_cast<int>(Dir::Count) || !fxSlashOk_[di])
        return; // art missing → no arc, never a crash, never a fallback shape
    slashT_   = 0.f;
    slashDir_ = player_.dir;
    // Pivot = body centre pushed out along the facing, so the crescent
    // straddles the reach in front of the player instead of the torso.
    const sf::Vector2f f = facingVec(player_.dir);
    slashX_ = player_.x + f.x * FX_SLASH_PUSH;
    slashY_ = player_.y + sprites_.drawHeight() * 0.5f + f.y * FX_SLASH_PUSH;
    fxLive_ = 1; // wake the update/draw gate for this frame
}

void Game::spawnImpact(float worldX, float worldY, bool killed) {
    if (!fxImpactOk_ && !fxSparkOk_)
        return;
    if (fxImpactOk_) {
        // Fixed pool, no allocation: take a free slot, else the OLDEST one
        // (a room can hold several zombies on the same swing; the pool size
        // is what caps the per-frame sprite count in a crowd).
        FxImpact* slot = nullptr;
        FxImpact* oldest = nullptr;
        for (auto& im : fxImpacts_) {
            if (im.t < 0.f) { slot = &im; break; }
            if (!oldest || im.t > oldest->t) oldest = &im;
        }
        if (!slot) slot = oldest;
        if (slot) {
            slot->t   = 0.f;
            slot->x   = worldX;
            slot->y   = worldY;
            slot->big = killed;
            // Fixed rotation per burst (deterministic, seeded by position) so
            // simultaneous hits never look stamped from one mould.
            fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
            slot->rot = static_cast<float>((fxSeed_ >> 16) % 360u);
        }
    }
    // Sparks: deterministic directions from the same LCG (no rand(), so two
    // identical runs spawn identical particles).
    const int n = killed ? FX_SPARKS_KILL : FX_SPARKS_HIT;
    for (int i = 0; i < n; ++i) {
        if (!fxSparkOk_) break;
        FxSpark* slot = nullptr;
        FxSpark* oldest = nullptr;
        for (auto& sp : fxSparks_) {
            if (sp.t < 0.f) { slot = &sp; break; }
            if (!oldest || sp.t > oldest->t) oldest = &sp;
        }
        if (!slot) slot = oldest;
        if (!slot) break;
        fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
        const float a = static_cast<float>(fxSeed_ & 0xFFFFu) /
                        65536.f * 6.2831853f;
        fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
        const float speed = FX_SPARK_SPEED *
            (0.62f + 0.56f * (static_cast<float>(fxSeed_ & 0xFFFFu) / 65536.f));
        slot->t = 0.f;
        slot->x = worldX;
        slot->y = worldY;
        slot->vx = std::cos(a) * speed;
        slot->vy = std::sin(a) * speed;
    }
    fxLive_ = 1; // wake the update/draw gate for this frame
}

void Game::updateAttackFx(float dt) {
    if (fxLive_ <= 0)
        return; // nothing in the air: one integer compare, no loop at all
    int live = 0;
    if (slashT_ >= 0.f) {
        slashT_ += dt;
        if (slashT_ >= FX_SLASH_LIFE)
            slashT_ = -1.f;
        else
            ++live;
    }
    for (auto& im : fxImpacts_)
        if (im.t >= 0.f) {
            im.t += dt;
            if (im.t < FX_IMPACT_LIFE) ++live;
            else im.t = -1.f;
        }
    const float damp = std::exp(-FX_SPARK_DRAG * dt); // no gravity: top-down
    for (auto& sp : fxSparks_)
        if (sp.t >= 0.f) {
            sp.t += dt;
            if (sp.t >= FX_SPARK_LIFE) { sp.t = -1.f; continue; }
            sp.vx *= damp;
            sp.vy *= damp;
            sp.x += sp.vx * dt;
            sp.y += sp.vy * dt;
            ++live;
        }
    fxLive_ = live;
}

void Game::drawAttackFx(sf::RenderTarget& target, float ox, float oy) {
    if (fxLive_ <= 0)
        return;
    const float W = static_cast<float>(WIN_W);
    const float H = static_cast<float>(WIN_H);
    const auto alpha = [](float u, float sharp) {
        return static_cast<std::uint8_t>(
            std::clamp(std::pow(1.f - u, sharp) * 255.f, 0.f, 255.f));
    };

    // ── Hit bursts: one per struck zombie, bigger on a kill. ──
    if (fxImpactOk_)
        for (const auto& im : fxImpacts_) {
            if (im.t < 0.f) continue;
            const float sx = im.x + ox, sy = im.y + oy;
            if (sx < -120.f || sx > W + 120.f ||
                sy < -120.f || sy > H + 120.f)
                continue; // off the 800×800 view
            const float u = im.t / FX_IMPACT_LIFE;
            const float e = 1.f - (1.f - u) * (1.f - u);
            const float sc = FX_IMPACT_DRAW * (im.big ? FX_IMPACT_BIG : 1.f) *
                (FX_IMPACT_SCALE0 + (FX_IMPACT_SCALE1 - FX_IMPACT_SCALE0) * e);
            const auto sz = fxImpactTex_.getSize();
            sf::Sprite s(fxImpactTex_);
            s.setOrigin({sz.x * 0.5f, sz.y * 0.5f});
            s.setScale({sc, sc});
            s.setRotation(sf::degrees(im.rot));
            s.setPosition({sx, sy});
            s.setColor({255, 255, 255, alpha(u, 1.35f)});
            target.draw(s);
        }

    // ── Sparks: a handful of dots that fly out, slow down and wink out. ──
    if (fxSparkOk_)
        for (const auto& sp : fxSparks_) {
            if (sp.t < 0.f) continue;
            const float sx = sp.x + ox, sy = sp.y + oy;
            if (sx < -40.f || sx > W + 40.f || sy < -40.f || sy > H + 40.f)
                continue;
            const float u = sp.t / FX_SPARK_LIFE;
            const float sc = FX_SPARK_DRAW * (1.f - 0.55f * u);
            const auto sz = fxSparkTex_.getSize();
            sf::Sprite s(fxSparkTex_);
            s.setOrigin({sz.x * 0.5f, sz.y * 0.5f});
            s.setScale({sc, sc});
            s.setPosition({sx, sy});
            s.setColor({255, 255, 255, alpha(u, 1.2f)});
            target.draw(s);
        }

    // ── Slash arc LAST, on top of the burst it caused: the blade is the
    //    thing the eye should catch, and an impact bloom drawn over its
    //    belly made the crescent read as two disconnected streaks (seen in
    //    the first evidence dump). Pops in at full strength, fades while it
    //    scales up and sweeps across the front of the player. ──
    if (slashT_ >= 0.f) {
        const int di = static_cast<int>(slashDir_);
        if (di >= 0 && di < static_cast<int>(Dir::Count) && fxSlashOk_[di]) {
            const float u = slashT_ / FX_SLASH_LIFE;
            const float e = 1.f - (1.f - u) * (1.f - u); // ease-out
            const float sc = FX_SLASH_DRAW *
                (FX_SLASH_SCALE0 + (FX_SLASH_SCALE1 - FX_SLASH_SCALE0) * e);
            const auto sz = fxSlashTex_[di].getSize();
            sf::Sprite s(fxSlashTex_[di]);
            s.setOrigin({sz.x * 0.5f, sz.y * 0.5f});
            s.setScale({sc, sc});
            s.setRotation(sf::degrees(FX_SLASH_SWEEP0 +
                                      (FX_SLASH_SWEEP1 - FX_SLASH_SWEEP0) * e));
            s.setPosition({slashX_ + ox, slashY_ + oy});
            s.setColor({255, 255, 255, alpha(u, 1.15f)});
            target.draw(s);
        }
    }

}


void Game::loadFxTextures() {
    // ── Attack VFX artwork: models/effects/*.png — the four directional
    //    slash arcs, the hit burst and the spark, all generated by
    //    tools/generate_effects.py (2× art, real alpha, drawn at 0.5×). Loaded
    //    ONCE here, right after the item icons, on the same graceful
    //    contract as itemTexOk_: a missing file costs exactly that effect
    //    (its ok-flag stays false and it simply never draws) — never a
    //    crash, never a fallback shape. Slash order MUST match
    //    `enum class Dir` (Down, Up, Left, Right) so static_cast<int>(dir)
    //    indexes it directly. ──
    constexpr const char* kFxSlashNames[] = {
        "slash_down", "slash_up", "slash_left", "slash_right"};
    static_assert(sizeof(kFxSlashNames) / sizeof(*kFxSlashNames) ==
                      static_cast<std::size_t>(Dir::Count),
                  "kFxSlashNames must cover every Dir, in enum order");
    const std::filesystem::path fxDir = modelsRoot_ / "effects";
    int fxLoaded = 0;
    const auto loadFx = [&](sf::Texture& tex, bool& ok,
                            const std::filesystem::path& p,
                            const char* what) {
        if (tex.loadFromFile(p.string())) {
            tex.setSmooth(true); // minified 0.5× — same call as the sprites
            // nodiscard: a failed mip chain is not fatal (linear alone is
            // still fine), but say so instead of dropping the return.
            if (!tex.generateMipmap())
                std::cerr << "[effects] mipmap failed: " << p.generic_string()
                          << std::endl;
            ok = true;
            ++fxLoaded;
        } else {
            sf::err() << "[effects] missing " << p.generic_string()
                      << " — " << what << " disabled" << std::endl;
        }
    };
    for (std::size_t i = 0; i < fxSlashTex_.size(); ++i)
        loadFx(fxSlashTex_[i], fxSlashOk_[i],
               fxDir / (std::string(kFxSlashNames[i]) + ".png"), "slash arc");
    loadFx(fxImpactTex_, fxImpactOk_, fxDir / "impact.png", "hit burst");
    loadFx(fxSparkTex_, fxSparkOk_, fxDir / "spark.png", "spark");
    std::cout << "[effects] " << fxLoaded << "/6 loaded from "
              << fxDir.generic_string() << std::endl;
}
