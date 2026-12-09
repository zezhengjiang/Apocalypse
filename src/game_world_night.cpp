// ── Rendering: day/night, scene RT, lantern, HUD frame ──────────────────────
// Split OUT of game_render.cpp VERBATIM (same bodies, same order): the
// combined TU crossed 600 lines, so the three world DRAW functions stay in
// game_render.cpp while everything that COMPUTES or COMPOSITS here moves
// together — the darkness ramp, its palette/swell free helpers (anon ns,
// moved with their only caller), ensureSceneRT, the four lantern helpers of
// task 3e, and renderGameAndPause. One cohesive "when is it dark, what does
// the frame look like" cluster; cross-TU calls are all Game members declared
// in game.hpp. Pure file move — byte baselines re-verified after the split.

#include "game.hpp"

#include "district.hpp"
#include "save.hpp"
#include "sprite_selftest.hpp"
#include "story.hpp"         // epilogue bands (days survived)
#include "ui_draw_text.hpp"  // textMid for the epilogue line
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
// the boundaries are real clock hours now (1 real second = 3 game minutes):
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
    if (inBuilding_ < 0) {
        drawBuildings(*target);   // structures stand on the ground
        drawDivertPulse(*target); // rattle's ringing point on the floor
        drawGroundItems(*target); // world loot under the player sprite
        drawNPCs(*target);        // survivors stand on the ground like loot
    }
    drawChests(*target);      // containers hold the world loot (active list)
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
    // Lantern pool radius, torch-aware (task 3e) — OUTSIDE the post/NO_SHADER
    // branch on purpose (audit fix): the ease used to live inside `if (post)`,
    // so a hot APOC_NO_SHADER=1 — validation's whole point, measured by
    // DIFFING the two paths — froze lightROut_ at its last shader-path value
    // and switching back eased in from that stale radius instead of the
    // current target. Stepping every frame keeps the state a function of the
    // target; the no-post path below simply never reads it (no pool by
    // design), and a dead target only costs idle step-toward-target math.
    // The TARGET comes from the pure helper (selected torch OR a burning
    // campfire at your feet → LIGHT_RADIUS_TORCH_NIGHT, else
    // LANTERN_RADIUS_NIGHT — both lerped on darkness(), day == DAY for
    // either hand) and the radius eases toward it at LIGHT_R_SMOOTH_STEP per
    // frame so flipping the hotbar never pops the pool. The campfire joins
    // the OR here ONLY: it buys the torch-sized pool without the `lit` mark
    // (updateEnemies reads burnGate alone), which is the whole point of the
    // fire — light you don't carry. Purely visual: lightROut_ never reaches
    // the save; < 0 = not settled yet (first frame snaps).
    const float lightTarget =
        lanternTargetRadius(dark, torchHeld(inv_) || litByCampfire());
    if (lightROut_ < 0.f)
        lightROut_ = lightTarget;
    else
        lightROut_ = stepLightRadius(lightROut_, lightTarget);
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
        // Player centre in SCREEN fractions, y-DOWN (psy is screen space).
        // postfx.frag's uv is the OPPOSITE (y-UP — measured, see that
        // file's header), so the POOL code flips the uv side; this value
        // stays y-down, matching everything else this file computes.
        // Feeding it y-UP instead would be the mirror bug all over again.
        f.light     = {psx / static_cast<float>(WIN_W),
                       (psy + sprites_.drawHeight() * 0.5f) /
                           static_cast<float>(WIN_H)};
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
    // Airdrop compass (top-right): today's crate as bearing + distance, so
    // the Tab map's marker stays useful ON THE WALK there. Indoors it
    // measures from where the body stands OUTSIDE (the same position the
    // map shows) — the crate is out there, not in the interior. Gated on
    // the crate still holding loot: a box you already emptied is not a
    // destination, and the surface never advertises dead errands (the same
    // rule as the R sleep hint below).
    // The watch count is taken ONCE here and handed to BOTH surfaces (the
    // map modal below reads the same variable): one number, so the chip's
    // suffix and the map's red ring can never disagree about whether the
    // sentries still stand. The same one-value-two-surfaces rule covers the
    // DESTINATION itself: `airdropLive` is the chip's gate (crate exists,
    // is today's, still holds loot) and the map reads the same bool, so an
    // emptied crate drops the amber square and the chip together.
    const int  airdropGuards = airdropGuardsLeft(enemies_, airdropDay_);
    const bool airdropLive   = airdropHudVisible();
    if (airdropLive && uiFontOk_)
        drawAirdropIndicator(
            window_, uiFont_, uiFontOk_, lang_, hudAlpha_,
            airdropBearing(inBuilding_ >= 0 ? sf::Vector2f(outX_, outY_)
                                            : sf::Vector2f(player_.x,
                                                           player_.y),
                           airdropPos(airdropDay_)),
            airdropGuards);
    // Contextual sleep hint: printed ONLY where R works (a Safe district or
    // a HOME/CLINIC bed at night, no modal), so the surface never advertises
    // a dead key. Sits in the free band between the pause list and the
    // toast/name rows.
    if (canRest() && uiFontOk_) {
        // Indoors the exit hint owns the low band and the player stands at
        // the door on entry; lift the sleep line above their head so the two
        // never overlap while standing on the door mat.
        const float hintY = inBuilding_ >= 0 ? 500.f : 640.f;
        ui_draw::textMid(window_, uiFont_,
                         lang_ == Lang::ZH ? "按 R 睡到天亮"
                                           : "R: sleep till dawn",
                         15, sf::Color(240, 220, 140, 220),
                         static_cast<float>(WIN_W) * 0.5f, hintY);
    }
    const auto s3 = tick();
    // Suppressed while a modal is up — the toast is re-drawn AFTER it below
    // so a load-failure message is never hidden behind the dialog that
    // reported it (the pause path keeps its single draw at the same spot).
    // Debug panels draw their OWN toast below — their action confirmations
    // must be readable ON the panel (craft/browser already do this); the
    // debug key handler runs while paused, so this gate is the only other
    // live surface it could hide behind.
    if (toastTimer_ > 0.f &&
        (uiMode_ == UiModal::None || uiMode_ == UiModal::Debug))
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
    if (state_ == GameState::Pause && uiMode_ == UiModal::None)
        drawPauseOverlay(window_, uiFont_, uiFontOk_, lang_, anySaves(),
                         modalHover());

    // ── Save-system modals over everything drawn so far (they are only ever
    //    opened FROM the pause list), then the toast on top of them. ──
    if (uiMode_ == UiModal::Browser) {
        drawLoadBrowser(window_, uiFont_, uiFontOk_, lang_, browser_,
                        browserSel_, modalHover());
        if (toastTimer_ > 0.f)
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Confirm) {
        drawConfirmDialog(window_, uiFont_, uiFontOk_, lang_, modalHover());
    } else if (uiMode_ == UiModal::Craft) {
        // avail = recipeVisibleCount — the SAME number draw/hover/click/key all
        // read, so the highlight can't drift from what Enter does.
        if (const int h = modalHover(); h >= 0)
            craftSel_ = h; // the scroll window follows the pointer
        drawCraftPanel(window_, uiFont_, uiFontOk_, lang_, inv_, craftSel_,
                       modalHover(),
                       recipeVisibleCount(inv_), debugMode_);
        if (toastTimer_ > 0.f) // crafted / full / missing says so ON the panel
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Inventory) {
        // The name line follows the POINTER (there is no default selection);
        // with nothing hovered it keeps the slot the screen opened on.
        {
            const int hv = modalHover();
            drawInventoryPanel(window_, uiFont_, uiFontOk_, lang_, inv_,
                               hv >= 0 ? hv : invCursor_, held_,
                               logicalMouse(), itemTex_, itemTexOk_);
        }
    } else if (uiMode_ == UiModal::Chest) {
        // The ACTIVE container list, not the world one: indoors the chest
        // target and every click/move go through activeChests() (the
        // building's interior), so drawing chests_[chestIdx_] showed a
        // DIFFERENT container's contents than the one being edited — or
        // nothing at all when the world list was shorter.
        const std::vector<Chest>& list = activeChests();
        if (chestIdx_ >= 0 && chestIdx_ < static_cast<int>(list.size()))
            drawChestPanel(window_, uiFont_, uiFontOk_, lang_,
                           list[static_cast<std::size_t>(chestIdx_)],
                           inv_, modalHover(), held_, logicalMouse(),
                           itemTex_, itemTexOk_);
        if (toastTimer_ > 0.f)
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Dialogue) {
        if (talkNpcIdx_ >= 0 && talkNpcIdx_ < static_cast<int>(npcs_.size())) {
            const NPC& n = npcs_[talkNpcIdx_];
            // The row's wording is the SAME formatter the T handler reads,
            // so what the screen promises and what the press does cannot
            // drift (empty = a plain survivor, nothing painted).
            drawDialogue(window_, uiFont_, uiFontOk_, lang_, npcDialogue(n.id),
                         n.line, dialogueBarterText(lang_, n));
        }
        // A barter receipt (T) must READ while the box is up: the toast
        // paints at y 678, clear of the box's 520..670, so the confirmation
        // never covers the offer row it confirms. Without this line the
        // trade fired into silence — the receipt existed, nobody saw it.
        if (toastTimer_ > 0.f)
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Debug) {
        drawDebugPanel(window_, uiFont_, uiFontOk_, lang_, debugSel_,
                       modalHover());
        if (toastTimer_ > 0.f) // action confirmations read ON the panel
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Help) {
        drawHelpPanel(window_, uiFont_, uiFontOk_, lang_, debugMode_);
    } else if (uiMode_ == UiModal::Settings) {
        // Options over the frozen run (opened from the pause list): the
        // pause overlay itself is NOT drawn behind it — same rule as Help —
        // so Esc returning to uiMode_::None brings the list back.
        drawSettings(window_, uiFont_, uiFontOk_, lang_, opts_, modalHover(),
                     setRow_);
    } else if (uiMode_ == UiModal::Map) {
        // Read-only reference over the frozen frame: the player's OUTSIDE
        // position (indoors the game state parks outX/outY there — that is
        // where the body physically is), the regenerable building list, and
        // the day whose supply crate is on the ground (0 = none). The watch
        // count AND the destination verdict are the compass's own values
        // from above — ONE per frame, both surfaces painted from them, so
        // the map can never keep pointing at a crate the chip refused.
        drawMapPanel(window_, uiFont_, uiFontOk_, lang_,
                     inBuilding_ >= 0 ? outX_ : player_.x,
                     inBuilding_ >= 0 ? outY_ : player_.y, buildings_,
                     airdropDay_, airdropLive, airdropGuards);
    }

    // Death overlay drawn last (after the banner, so both could coexist —
    // though updateGame stops the banner timer on death anyway).
    if (state_ == GameState::Dead) {
        drawDeathOverlay(window_, uiFont_, uiFontOk_, lang_);
        // ── Story epilogue ──
        // One authored line under YOU DIED, chosen by how many days the run
        // survived (epilogueBand). Drawn AFTER the overlay so it lands on the
        // dim, between the death title and the respawn hint. Purely
        // presentational: it reads days_, it never writes state, and it is
        // absent when the font failed (like every other text surface).
        if (uiFontOk_) {
            const EpilogueBand band = epilogueBand(days_);
            const char* line = (lang_ == Lang::ZH) ? epilogueZh(band)
                                                  : epilogueEn(band);
            ui_draw::textMid(window_, uiFont_, line, 16,
                             sf::Color(186, 174, 158), WIN_W * 0.5f, 344.f);
        }
    }
    // Won is Dead's mirror and must stay a SIBLING of it, never nested inside
    // it: the original nesting made this condition unreachable (state_ cannot
    // be both), so surviving the goal day froze the world on a plain game frame
    // with no victory card at all.
    if (state_ == GameState::Won)
        drawWinOverlay(window_, uiFont_, uiFontOk_, lang_);
}
