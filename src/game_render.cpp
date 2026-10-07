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

// ── Rendering: world draws, day/night, scene RT, HUD frame ───────────────────
// World draws take `target` — the scene RT on the postfx path, the window
// with APOC_NO_SHADER — so the split only changes WHERE identical draw calls
// land. renderMenu()/renderGameAndPause() own the HUD/text phase: those ALWAYS
// draw straight to the window, AFTER the postfx composite. darkness() (the
// pure day/night ramp) and ensureSceneRT() live here too.

void Game::drawWorld(sf::RenderTarget& target) {
    // Camera position in room units (1 unit = one 800×800 room).
    const float camRX = camera_.cx / ROOM_PX;
    const float camRY = camera_.cy / ROOM_PX;

    const int centerRx = static_cast<int>(std::floor(camRX + 0.5f));
    const int centerRy = static_cast<int>(std::floor(camRY + 0.5f));

    for (int rY = centerRy - 1; rY <= centerRy + 1; ++rY) {
        for (int rX = centerRx - 1; rX <= centerRx + 1; ++rX) {
            if (rX < 0 || rX >= ROOMS_N || rY < 0 || rY >= ROOMS_N)
                continue; // outside the solid 25×25 world

            const float sx = (rX - camRX) * ROOM_PX + WIN_W * 0.5f;
            const float sy = (rY - camRY) * ROOM_PX + WIN_H * 0.5f;

            // Floor: one flat colour per room
            floorRect_.setPosition({sx, sy});
            floorRect_.setFillColor(roomFloorColor(rY, rX));
            target.draw(floorRect_);

            // Walls: solid rim, with a centred door towards each
            // neighbouring room (none on the world's outer ring).
            constexpr sf::Color WALL_COLOR(100, 100, 100);
            const float WT   = WALL_THICK;
            const float segL = (ROOM_PX - DOOR_WIDTH) * 0.5f; // 320: near segment
            const float segR = (ROOM_PX + DOOR_WIDTH) * 0.5f; // 480: far segment start
            const bool doorT = (rY > 0);
            const bool doorB = (rY < ROOMS_N - 1);
            const bool doorL = (rX > 0);
            const bool doorR = (rX < ROOMS_N - 1);

            auto drawWall = [&](float wx, float wy, float ww, float wh) {
                const float l = std::max(wx, 0.f);
                const float t = std::max(wy, 0.f);
                const float r = std::min(wx + ww, static_cast<float>(WIN_W));
                const float b = std::min(wy + wh, static_cast<float>(WIN_H));
                if (r <= l || b <= t) return;
                wallRect_.setSize({r - l, b - t});
                wallRect_.setFillColor(WALL_COLOR);
                wallRect_.setPosition({l, t});
                target.draw(wallRect_);
            };

            // Top border
            if (!doorT)
                drawWall(sx, sy, ROOM_PX, WT);
            else {
                drawWall(sx, sy, segL, WT);
                drawWall(sx + segR, sy, segL, WT);
            }
            // Bottom border
            const float botY = sy + ROOM_PX - WT;
            if (!doorB)
                drawWall(sx, botY, ROOM_PX, WT);
            else {
                drawWall(sx, botY, segL, WT);
                drawWall(sx + segR, botY, segL, WT);
            }
            // Left border
            if (!doorL)
                drawWall(sx, sy, WT, ROOM_PX);
            else {
                drawWall(sx, sy, WT, segL);
                drawWall(sx, sy + segR, WT, segL);
            }
            // Right border
            const float rightX = sx + ROOM_PX - WT;
            if (!doorR)
                drawWall(rightX, sy, WT, ROOM_PX);
            else {
                drawWall(rightX, sy, WT, segL);
                drawWall(rightX, sy + segR, WT, segL);
            }
            // Corners
            drawWall(sx, sy, WT, WT);
            drawWall(sx + ROOM_PX - WT, sy, WT, WT);
            drawWall(sx, sy + ROOM_PX - WT, WT, WT);
            drawWall(sx + ROOM_PX - WT, sy + ROOM_PX - WT, WT, WT);
        }
    }
}

void Game::drawGroundItems(sf::RenderTarget& target) {
    // World→screen offset, same transform the player sprite uses.
    const float ox = WIN_W * 0.5f - camera_.cx;
    const float oy = WIN_H * 0.5f - camera_.cy;

    for (int i = 0; i < static_cast<int>(groundItems_.size()); ++i) {
        const GroundItem& it = groundItems_[i];
        const float sx = it.x + ox;
        const float sy = it.y + oy;
        if (sx + ITEM_BOX < 0.f || sx > static_cast<float>(WIN_W) ||
            sy + ITEM_BOX < 0.f || sy > static_cast<float>(WIN_H))
            continue; // culled: off the 800×800 view

        const std::size_t ti = static_cast<std::size_t>(it.type);
        if (itemTexOk_[ti]) {
            // Aspect-FIT the (non-square) artwork into the fixed 26×26
            // ITEM_BOX: scale = min(26/w, 26/h), centered in the box — the
            // art is never stretched, and the pickup box/hint below still
            // uses the full ITEM_BOX square. Water.png's white background is
            // NOT shipped opaque and unprocessed anymore: it was cleared at
            // load time by the ctor's edge-seeded flood fill (only background
            // white 4-connected to the image border — a global colour-key
            // would eat the bottle's white highlights/label; see
            // stripBackgroundFlood()). This per-frame path does no pixel work
            // of any kind — it just draws the transparency already baked
            // into the uploaded texture.
            const sf::Vector2u sz = itemTex_[ti].getSize();
            const float scale = std::min(ITEM_BOX / static_cast<float>(sz.x),
                                         ITEM_BOX / static_cast<float>(sz.y));
            sf::Sprite spr(itemTex_[ti]); // rect = full image (SFML 3: no
                                          // default Sprite ctor)
            spr.setScale({scale, scale});
            spr.setPosition(
                {sx + (ITEM_BOX - static_cast<float>(sz.x) * scale) * 0.5f,
                 sy + (ITEM_BOX - static_cast<float>(sz.y) * scale) * 0.5f});
            target.draw(spr);
        } else {
            // Fallback (texture failed to load at init): the original
            // ItemDef colour square, unchanged.
            const ItemDef& d = itemDef(it.type);
            wallRect_.setSize({ITEM_BOX, ITEM_BOX});
            wallRect_.setFillColor(d.color);
            wallRect_.setPosition({sx, sy});
            target.draw(wallRect_);
        }

        if (i == pickupIdx_ && state_ == GameState::Game) {
            // Bright ring + hold-hint on the loot under the player.
            sf::RectangleShape hl({ITEM_BOX + 6.f, ITEM_BOX + 6.f});
            hl.setPosition({sx - 3.f, sy - 3.f});
            hl.setFillColor(sf::Color(240, 200, 80, 70));
            hl.setOutlineColor(sf::Color(240, 200, 80, 230));
            hl.setOutlineThickness(2.f);
            target.draw(hl);

            if (uiFontOk_) {
                const char* hint = lang_ == Lang::ZH ? "按住 E 拾取" : "Hold E";
                CachedText ct = cachedText(uiFont_, std::string_view(hint), 14);
                ct.text.setFillColor(sf::Color(240, 200, 80, 230));
                placeText(ct, sx + ITEM_BOX * 0.5f - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
                          sy - 22.f);
                target.draw(ct.text);
            }
        }
    }
}

void Game::drawEntities(sf::RenderTarget& target, float psx, float psy) {
    // World→screen offset, same transform everything else uses.
    const float ox = WIN_W * 0.5f - camera_.cx;
    const float oy = WIN_H * 0.5f - camera_.cy;
    const float hw = sprites_.halfWidth();
    const float dh = sprites_.drawHeight();

    // Feet-Y sort: the body whose feet sit lower on screen draws on top,
    // so walking "behind" someone hides you correctly.
    struct Ent { float feet; int idx; }; // idx -1 = the player
    std::vector<Ent> ents;
    ents.reserve(enemies_.size() + 1);
    for (int i = 0; i < static_cast<int>(enemies_.size()); ++i) {
        const Enemy& e = enemies_[i];
        if (!e.alive)
            continue;
        const float sx = e.x + ox;
        const float sy = e.y + oy;
        if (sx + hw < 0.f || sx - hw > static_cast<float>(WIN_W) ||
            sy + dh < 0.f || sy > static_cast<float>(WIN_H))
            continue; // culled: off the 800×800 view
        ents.push_back({sy + dh, i});
    }
    ents.push_back({psy + dh, -1});
    std::sort(ents.begin(), ents.end(),
              [](const Ent& a, const Ent& b) { return a.feet < b.feet; });

    for (const Ent& en : ents) {
        if (en.idx < 0) {
            sf::Sprite spr = sprites_.sprite(player_.dir, player_.frame);
            // Hurt takes priority: red blink, then the pale swing tint.
            spr.setColor(hurtFlash_ > 0.f   ? sf::Color(255, 120, 120)
                         : attackFlash_ > 0.f ? sf::Color(255, 235, 160)
                                              : sf::Color::White);
            spr.setPosition({psx, psy});
            target.draw(spr);
            continue;
        }

        const Enemy& e = enemies_[en.idx];
        sf::Sprite spr = sprites_.sprite(e.dir, e.frame);
        spr.setColor(e.hitFlash > 0.f ? sf::Color(255, 110, 100)   // just hit
                                      : sf::Color(150, 205, 120)); // infected green
        spr.setPosition({e.x + ox, e.y + oy});
        target.draw(spr);

        // Damage bar above wounded zombies (hidden at full HP).
        if (e.hp < ENEMY_HP) {
            constexpr float BW = 46.f, BH = 5.f;
            const float bx = e.x + ox - BW * 0.5f;
            const float by = e.y + oy - 10.f;
            wallRect_.setSize({BW, BH});
            wallRect_.setFillColor(sf::Color(40, 20, 20, 220));
            wallRect_.setPosition({bx, by});
            target.draw(wallRect_);
            wallRect_.setSize({BW * std::clamp(e.hp / ENEMY_HP, 0.f, 1.f), BH});
            wallRect_.setFillColor(sf::Color(210, 60, 50, 240));
            wallRect_.setPosition({bx, by});
            target.draw(wallRect_);
        }
    }

    // Attack VFX paint LAST, so the arc and the burst always read on top of
    // the bodies they belong to — and, on the postfx path, into the very
    // same scene RT the grade runs over (see drawAttackFx).
    drawAttackFx(target, ox, oy);
}

// ── Day / night helpers (VISUAL ONLY) ──────────────────────────────────
// Small PURE helpers that sit next to the darkness() ramp and the overlay
// that consumes them — no state, no side effects, easy to find.
namespace {

constexpr float kPi = 3.14159265f;

// Smoothstep: a 0→1 ramp position that starts and ends flat, so the ramps
// join full day / the night floor without the visible "corner" the old
// piecewise-linear version had.
float easeRamp(float x) {
    const float c = std::clamp(x, 0.f, 1.f);
    return c * c * (3.f - 2.f * c);
}

sf::Color mix(sf::Color a, sf::Color b, float k) {
    const float t = std::clamp(k, 0.f, 1.f);
    const auto  ch = [t](std::uint8_t x, std::uint8_t y) {
        // Interpolate in float, then clamp: a value a hair below 0 or
        // above 255 must never reach the uint8_t cast.
        return static_cast<std::uint8_t>(
            std::clamp(x + (y - x) * t, 0.f, 255.f) + 0.5f);
    };
    return sf::Color(ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b));
}

// ── Overlay palette ────────────────────────────────────────────────────
// The night pair reads as a sky: deep indigo at the zenith, a little
// scattered light still hanging at the horizon (the horizon also runs at a
// slightly lower alpha, so it stays the brighter end of the gradient).
// The twilight pair is the colour the ramp ADDS while the light is coming
// back (dawn, warm ember) or going out (dusk, blue-hour violet) — the same
// moment of the cycle, opposite temperatures, so dawn and dusk no longer
// look identical.
constexpr sf::Color kNightTop(6, 9, 34);        // zenith, night edges
constexpr sf::Color kNightTopDeep(3, 5, 22);    // zenith, midnight
constexpr sf::Color kNightBot(15, 19, 58);      // horizon, night edges
constexpr sf::Color kNightBotDeep(9, 11, 40);   // horizon, midnight
constexpr sf::Color kDawnWarm(152, 80, 48);     // sunrise ember
constexpr sf::Color kDuskCool(46, 54, 136);     // blue-hour violet

struct Sky {
    sf::Color top; // zenith
    sf::Color bot; // horizon
};

// How deep into the night we are, measured from MIDNIGHT (t = 0):
// 0 at the night's two edges, 1 at midnight itself. Wrap-aware — the night
// span runs 21:00 → 06:00 across the wrap, so the dusk side (21:00 → 00:00,
// 3 h) and the dawn side (00:00 → the 05:30 ramp start, 5.5 h) each
// normalise by its own length. The raised cosine has zero slope at BOTH
// ends, so the swell joins the ramps' `base` level flat — no corner, same
// trick as the smoothstep ramps. Shared by darkness() and nightSky() so the
// alpha and the colour can never disagree about where midnight is.
float midnightSwell(float t) {
    const float dawnEdge = MC_DAY_START_T - MC_RAMP_T; // 05:30, ramp start
    const bool  duskSide = t >= MC_NIGHT_START_T;
    const float d    = duskSide ? 1.f - t : t;          // distance to midnight
    const float side = duskSide ? 1.f - MC_NIGHT_START_T : dawnEdge;
    const float w = side > 0.f ? std::clamp(1.f - d / side, 0.f, 1.f) : 0.f;
    return 0.5f - 0.5f * std::cos(kPi * w);             // 0 at edges, 1 at t=0
}

// Both stops of the overlay gradient for the current moment. Pure: reads
// only (timeOfDay, darkness). The ramp position is recovered as
// dark / (1 − MC_NIGHT_DEPTH) — 0..1 inside a ramp, ≥1 at night (clamped)
// — so colour hands over to the night branch at exactly the same place the
// alpha does (both equal at the joins → no pop).
Sky nightSky(float t, float dark) {
    const float base = 1.f - MC_NIGHT_DEPTH;

    if (t >= MC_NIGHT_START_T || t < MC_DAY_START_T - MC_RAMP_T) { // night
        const float mid = midnightSwell(t); // 0 at the edges → 1 at midnight
        return {mix(kNightTop, kNightTopDeep, mid),
                mix(kNightBot, kNightBotDeep, mid)};
    }

    const float k     = std::clamp(dark / base, 0.f, 1.f);
    const bool  dawn  = t < MC_DAY_START_T; // ramp before 06:00 vs before 21:00
    const sf::Color tint = dawn ? kDawnWarm : kDuskCool;
    // Warm/cool lift concentrated near the horizon; the zenith only catches
    // a muted version of it (0.55 of the tint even before the cross-fade).
    return {mix(tint, kNightTop, 0.55f + 0.45f * k),
            mix(tint, kNightBot, k)};
}

} // namespace

// ── Day / night: 0 = full daylight, 1 = full night (VISUAL ONLY) ───────
// Still ONE pure, side-effect-free function — find it here, next to the
// palette, the swell and the overlay below. t = 0 is midnight (00:00) and
// the boundaries are real clock hours now (1 real second = 1 game minute):
//   t ∈ [05:30, 06:00)              dawn ramp  base → 0 (eased)
//   t ∈ [06:00, 20:30)              full day, EXACTLY 0 → overlay skipped
//   t ∈ [20:30, 21:00)              dusk ramp  0 → base (eased)
//   t ∈ [21:00, 1) ∪ [0, 05:30)     night: floor at both edges, cosine
//                                   swell to 1.0 AT MIDNIGHT (t = 0)
// floor = 1 − MC_NIGHT_DEPTH, so the night opens and closes shallow (right
// after 21:00, right before 06:00) and is deepest exactly at midnight —
// that replaces the old flat-across-the-night version. The two ramp windows
// (05:30–06:00, 20:30–21:00) are 15 hours apart, so they can never overlap.
float Game::darkness() const {
    const float t         = timeOfDay_;
    const float base      = 1.f - MC_NIGHT_DEPTH;
    const float duskBegin = MC_NIGHT_START_T - MC_RAMP_T; // 20:30
    const float dawnBegin = MC_DAY_START_T - MC_RAMP_T;   // 05:30

    if (t >= duskBegin && t < MC_NIGHT_START_T)        // dusk ramp up (20:30→21:00)
        return base * easeRamp((t - duskBegin) / MC_RAMP_T);
    if (t >= dawnBegin && t < MC_DAY_START_T)          // dawn ramp down (05:30→06:00)
        return base * (1.f - easeRamp((t - dawnBegin) / MC_RAMP_T));
    if (t >= MC_NIGHT_START_T || t < dawnBegin)        // night + midnight swell
        return base + MC_NIGHT_DEPTH * midnightSwell(t);
    return 0.f;                                        // day
}

// ── Scene texture (the post path's off-screen target) ────────────────────
// Sized to the LETTERBOXED VIEWPORT in device pixels and recreated only
// when the window size actually changes, so the graded composite lands 1:1
// on screen at any window size — no resampling of the graded scene, no
// blurry fullscreen pass after a resize. Every failure (allocation, context
// trouble) just returns false, which switches the run back to the plain
// render path for good; it can never block startup.
bool Game::ensureSceneRT() {
    const sf::Vector2u win = window_.getSize();
    if (win.x == 0 || win.y == 0)
        return false;
    const float scale = std::min(static_cast<float>(win.x) / static_cast<float>(WIN_W),
                                 static_cast<float>(win.y) / static_cast<float>(WIN_H));
    const sf::Vector2u need(
        std::max(1u, static_cast<unsigned>(std::lround(static_cast<float>(WIN_W) * scale))),
        std::max(1u, static_cast<unsigned>(std::lround(static_cast<float>(WIN_H) * scale))));
    if (need == sceneRTSize_)
        return true;

    bool built = false;
    try {
        built = sceneRT_.resize(need);
    } catch (const std::exception& e) {
        sf::err() << "[shader] scene target threw: " << e.what() << std::endl;
    }
    if (!built) {
        sf::err() << "[shader] scene target " << need.x << "x" << need.y
                  << " unavailable — plain render path" << std::endl;
        sceneRTSize_ = {0u, 0u};
        return false;
    }
    sceneRTSize_ = need;
    return true;
}

// ── Lantern pool radius (task 3e) — PURE: window-less, Game-state-free ──
// The night stop flips between the plain pool and the torch pool; darkness()
// still owns the lerp, so 06:00..21:00 ramps are the SAME curves as before
// and only a LIT torch widens the island after dark. APOC_TORCH_TEST calls
// both directly.
float Game::lanternTargetRadius(float dark, bool torch) {
    const float nightStop = torch ? LIGHT_RADIUS_TORCH_NIGHT
                                  : LANTERN_RADIUS_NIGHT;
    return LANTERN_RADIUS_DAY + dark * (nightStop - LANTERN_RADIUS_DAY);
}

float Game::stepLightRadius(float cur, float target) {
    const float d = target - cur;
    if (d > LIGHT_R_SMOOTH_STEP)
        return cur + LIGHT_R_SMOOTH_STEP;
    if (d < -LIGHT_R_SMOOTH_STEP)
        return cur - LIGHT_R_SMOOTH_STEP;
    return target; // inside one step: land exactly (never crawl)
}

bool Game::torchHeld() const {
    return inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS &&
           inv_.slots[inv_.selected].count > 0 &&
           inv_.slots[inv_.selected].type == ItemType::Torch;
}

void Game::renderGameAndPause(float dt) {
    window_.clear(sf::Color(20, 20, 30));
    // ── fxTime_ advances by a FIXED 1/60 per frame, not by wall-clock dt ──
    // It feeds exactly two consumers, both pure decoration: the shader's
    // grain phase (fract(uTime), postfx.frag §6) and the autosave badge's
    // ring rotation (game_ui.cpp). With dt, fract(Σ wall-clock deltas)
    // jittered with machine load, so two runs of the SAME input produced
    // two different grain fields — shader-path screenshots were never
    // reproducible (rule 1 violation: deterministic output per frame idx).
    // Fixed-step keeps the grain animating (a full phase cycle every 60
    // frames) and the badge spinning, while every frame index maps to ONE
    // phase forever. Game logic never reads fxTime_ — timing fields
    // (attackCd_, toastTimer_, day/night) all advance from updateGame's own
    // dt, untouched here. Proof: 3 same-env APOC_UI=confirm captures give
    // one hash on BOTH paths after this change (they differed before).
    fxTime_ += 1.f / 60.f;

    // Perf: stage-split the render path (APOC_PERF prints these).
    const auto tick = std::chrono::steady_clock::now;
    const auto us = [](auto a, auto b) {
        return std::chrono::duration_cast<std::chrono::duration<double, std::micro>>(b - a).count();
    };

    // ── Scene target: with the shader live, the world draws into sceneRT_
    //    and is composited through the grade below; with it off (APOC_NO_SHADER,
    //    no GLSL, compile failure, failed allocation) the very same draw
    //    calls go straight to the window. The split is WHERE, not WHAT. ──
    if (post_.ok && !ensureSceneRT()) {
        post_.ok = false;
        post_.status = "scene target unavailable";
        std::cout << "[shader] program=off (" << post_.status << ")" << std::endl;
    }
    const bool post = post_.ok;
    sf::RenderTarget* target = &window_;
    if (post) {
        sceneRT_.setView(sceneView_); // logical 800×800, letterbox-free
        sceneRT_.clear(sf::Color(20, 20, 30));
        target = &sceneRT_;
    }

    const auto s0 = tick();
    drawWorld(*target);
    const auto s1 = tick();
    drawGroundItems(*target); // world loot under the player sprite
    const auto s1b = tick();

    const float psx = (player_.x - camera_.cx) + WIN_W * 0.5f;
    const float psy = (player_.y - camera_.cy) + WIN_H * 0.5f;
    drawEntities(*target, psx, psy); // zombies + player, feet-Y sorted
    const auto s2 = tick();

    // ── Night ── the shader path does it inside the composite below
    //    (per-pixel falloff + dither + the player lantern); the plain path
    //    keeps the original full-window VertexArray gradient. Both read the
    //    SAME darkness()/nightSky(), so the two paths can't drift apart.
    //    Drawn after world and sprites but BEFORE every HUD/UI element, so
    //    bars, hotbar, banner and menus stay un-dimmed — they're drawn
    //    after this. ──
    const float dark = darkness();
    if (post) {
        sceneRT_.display();
        // The RT now holds a REAL game frame (world + entities, no HUD) —
        // writeNewSlot()'s preferred screenshot source from here on.
        sceneRendered_ = true;

        const Sky sky = nightSky(timeOfDay_, dark);
        PostFx::Frame f;
        f.view      = {static_cast<float>(WIN_W), static_cast<float>(WIN_H)};
        f.time      = fxTime_;
        f.dark      = dark;
        f.nightTop  = sky.top;
        f.nightBot  = sky.bot;
        f.nightATop = dark * MC_NIGHT_ALPHA / 255.f;
        // Horizon stays a touch lighter than the zenith (less light lost) —
        // the same 0.92 the VertexArray overlay uses.
        f.nightABot = dark * MC_NIGHT_ALPHA * 0.92f / 255.f;
        f.light     = {psx / static_cast<float>(WIN_W),
                       (psy + sprites_.drawHeight() * 0.5f) /
                           static_cast<float>(WIN_H)}; // player centre, uv
        // Lantern pool radius, torch-aware (task 3e): the TARGET comes from
        // the pure helper (selected torch → LIGHT_RADIUS_TORCH_NIGHT, else
        // LANTERN_RADIUS_NIGHT — both lerped on darkness(), day == DAY for
        // either hand), and the radius EASES toward it at LIGHT_R_SMOOTH_STEP
        // per frame so flipping the hotbar can never pop the pool. Purely
        // visual: lightROut_ never reaches the save; < 0 = not settled yet
        // (first frame snaps, and APOC_TORCH re-snaps after handing itself
        // a torch so its screenshot shows the settled island, not frame 1).
        const float lightTarget =
            lanternTargetRadius(dark, torchHeld());
        if (lightROut_ < 0.f)
            lightROut_ = lightTarget;
        else
            lightROut_ = stepLightRadius(lightROut_, lightTarget);
        // Lantern pool radius: LANTERN_RADIUS_DAY → LANTERN_RADIUS_NIGHT on
        // the same darkness() the night overlay uses, so the light island
        // tightens smoothly as the night deepens (no 21:00 step). Shader
        // path ONLY — the APOC_NO_SHADER VertexArray overlay below never
        // reads lightR, so the plain path keeps its original full-window
        // gradient exactly as shipped.
        f.lightR    = lightROut_; // eased, torch-aware target (above)
        f.hurt      = std::clamp(hurtFlash_ / PLAYER_HURT_FLASH, 0.f, 1.f);
        f.camera    = {camera_.cx, camera_.cy};
        f.ambient   = POST_AMBIENT;
        post_.apply(f);

        // Composite the scene across the full logical view (the texture is
        // already sized to the viewport, so this lands 1:1 on screen).
        sf::Sprite comp(sceneRT_.getTexture());
        comp.setScale({static_cast<float>(WIN_W) /
                          static_cast<float>(sceneRTSize_.x),
                       static_cast<float>(WIN_H) /
                          static_cast<float>(sceneRTSize_.y)});
        window_.draw(comp, &post_.shader);
    } else if (dark > 0.f) {
        const Sky sky = nightSky(timeOfDay_, dark);
        const auto aTop = static_cast<std::uint8_t>(dark * MC_NIGHT_ALPHA);
        // Horizon stays a touch lighter than the zenith (less light lost).
        const auto aBot = static_cast<std::uint8_t>(dark * MC_NIGHT_ALPHA * 0.92f);
        const float W = static_cast<float>(WIN_W);
        const float H = static_cast<float>(WIN_H);

        const auto vert = [](float x, float y, sf::Color c, std::uint8_t a) {
            return sf::Vertex{{x, y}, sf::Color(c.r, c.g, c.b, a)};
        };
        sf::VertexArray night(sf::PrimitiveType::TriangleStrip, 4);
        night[0] = vert(0.f, 0.f, sky.top, aTop);
        night[1] = vert(W,   0.f, sky.top, aTop);
        night[2] = vert(0.f, H,   sky.bot, aBot);
        night[3] = vert(W,   H,   sky.bot, aBot);
        window_.draw(night);
    }
    const auto s2b = tick();

    hudAlpha_ = updateHudAlpha(hudAlpha_, state_ == GameState::Game,
                              psx, psy,
                              sprites_.halfWidth(), sprites_.drawHeight(), dt);

    const auto sHud0 = tick();
    drawHud(window_, uiFont_, baseView_,
            HudParams{lang_, uiFontOk_, hudAlpha_, &survival_, days_, timeOfDay_});
    const auto sHud1 = tick();
    drawHotbar(window_, uiFont_, uiFontOk_, lang_, inv_, hudAlpha_,
               itemTex_, itemTexOk_);
    const auto s3 = tick();
    // Suppressed while a modal is up — the toast is re-drawn AFTER it below
    // so a load-failure message is never hidden behind the dialog that
    // reported it (the pause path keeps its single draw at the same spot).
    if (toastTimer_ > 0.f && uiMode_ == UiModal::None)
        drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    const auto s4 = tick();

    lastStage_ = {us(s0, s1), us(s1, s1b), us(s1b, s2), us(s2, s2b), 0.,
                  us(s3, s4)};
    hudSprite_ = us(s2b, sHud0);  // updateHudAlpha
    hudBars_   = us(sHud0, sHud1);
    hudHot_    = us(sHud1, s3);

    // Autosave badge: HUD phase, straight to the window (identical on the
    // postfx and APOC_NO_SHADER paths), under the pause/death overlays so
    // it never competes with a menu for attention.
    drawAutosaveBadge();

    // District banner (top-centre), alpha ramped in fast and faded out last
    // BANNER_FADE seconds; frozen while paused (updateGame doesn't run).
    if (bannerTimer_ > 0.f) {
        const float total   = BANNER_SHOW + BANNER_FADE;
        const float elapsed = total - bannerTimer_;
        const float fadeIn  = std::min(1.f, elapsed / 0.25f);
        const float fadeOut = std::min(1.f, bannerTimer_ / BANNER_FADE);
        const District& d = district(lastBlockR_, lastBlockC_);
        const char* tag = nullptr;
        if (d.tag == DistrictTag::Safe)
            tag = lang_ == Lang::ZH ? "—— 安全区 · 可休息回血 ——"
                                    : "— Safe Zone · rest heals —";
        else if (d.tag == DistrictTag::Hazard)
            tag = lang_ == Lang::ZH ? "—— 污染区 · 疾跑消耗翻倍 · 掉落更多 ——"
                                    : "— Hazard Zone · sprint costs ×2 · richer loot —";
        drawDistrictBanner(window_, uiFont_, lang_, uiFontOk_,
                           lang_ == Lang::ZH ? d.nameZh : d.nameEn,
                           tag,
                           255.f * fadeIn * fadeOut);
    }

    // Pause overlay on top of the (frozen) game frame — suppressed while the
    // craft panel is up (it owns its own dim and chrome; the pause LIST is
    // not what you opened, so its rows must not compete with the recipes).
    if (state_ == GameState::Pause && uiMode_ != UiModal::Craft)
        drawPauseOverlay(window_, uiFont_, uiFontOk_, lang_, pauseSel_,
                         anySaves());

    // ── Save-system modals over everything drawn so far (they are only ever
    //    opened FROM the pause list), then the toast on top of them. ──
    if (uiMode_ == UiModal::Browser) {
        drawLoadBrowser(window_, uiFont_, uiFontOk_, lang_, browser_,
                        browserSel_, modalHover());
        if (toastTimer_ > 0.f)
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Confirm) {
        drawConfirmDialog(window_, uiFont_, uiFontOk_, lang_, confirmSel_,
                          modalHover());
    } else if (uiMode_ == UiModal::Craft) {
        drawCraftPanel(window_, uiFont_, uiFontOk_, lang_, inv_, craftSel_,
                       modalHover());
        if (toastTimer_ > 0.f) // crafted / full / missing says so ON the panel
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    }

    // Death overlay drawn last (after the banner, so both could coexist —
    // though updateGame stops the banner timer on death anyway).
    if (state_ == GameState::Dead)
        drawDeathOverlay(window_, uiFont_, uiFontOk_, lang_);
}
