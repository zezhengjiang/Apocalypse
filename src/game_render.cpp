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
    if (inBuilding_ >= 0) {
        drawInterior(target); // the building IS the map while inside
        return;
    }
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
                          sy - SPRITE_PX - 4.f);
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
    // No zombies indoors (the interior has no spawns; they stay outside).
    const int drawEnemies = (inBuilding_ >= 0)
                                ? 0
                                : static_cast<int>(enemies_.size());
    for (int i = 0; i < drawEnemies; ++i) {
        const Enemy& e = enemies_[i];
        if (!e.alive)
            continue;
        const float sx = e.x + ox;
        const float sy = e.y + oy;
        // The elite is drawn HORDE_ELITE_SCALE× larger from the same feet
        // line, so its visible box is wider and reaches higher than the
        // shared cull box. Culling it with the normal box would pop it in
        // only after its head was already on screen.
        const bool eliteCull = isEliteId(e.id);
        const float sc = eliteCull ? HORDE_ELITE_SCALE : 1.f;
        const float eHalfW = hw * sc;
        const float eTop = sy - dh * (sc - 1.f);
        if (sx + eHalfW < 0.f || sx - eHalfW > static_cast<float>(WIN_W) ||
            eTop > static_cast<float>(WIN_H) || sy + dh < 0.f)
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
        const bool elite = isEliteId(e.id);
        sf::Sprite spr = sprites_.sprite(e.dir, e.frame);
        const sf::Vector2f pos{e.x + ox, e.y + oy};
        if (elite) {
            // The elite must read at a glance: bigger, crimson, and it keeps
            // its FEET on the same ground line. The sprite's origin is the
            // content TOP-centre, so scaling grows it downward; shifting up
            // by the extra height restores the anchor the player shares.
            const sf::Vector2f base = spr.getScale();
            spr.setScale({base.x * HORDE_ELITE_SCALE,
                          base.y * HORDE_ELITE_SCALE});
            spr.setPosition({pos.x,
                             pos.y - dh * (HORDE_ELITE_SCALE - 1.f)});
        } else {
            spr.setPosition(pos);
        }
        spr.setColor(e.hitFlash > 0.f
                         ? sf::Color(255, 110, 100)   // just hit
                         : elite ? sf::Color(235, 120, 110)  // the horde elite
                                 : sf::Color(150, 205, 120)); // infected green
        target.draw(spr);

        // Damage bar above wounded zombies (hidden at full HP). The elite
        // uses ITS OWN maximum, or the bar would read full for 100 HP.
        const float maxHp = enemyMaxHp(e.id);
        if (e.hp < maxHp) {
            const float BW = elite ? 64.f : 46.f, BH = elite ? 7.f : 5.f;
            const float bx = e.x + ox - BW * 0.5f;
            // The bar floats above the HEAD. The elite is drawn taller by
            // scaling from the same feet line, so its head is 0.4×dh higher
            // than a normal zombie's — a shared 10 px offset would put the
            // bar across its chest.
            const float by = e.y + oy -
                             (elite ? dh * (HORDE_ELITE_SCALE - 1.f) + 10.f
                                    : 10.f);
            wallRect_.setSize({BW, BH});
            wallRect_.setFillColor(sf::Color(40, 20, 20, 220));
            wallRect_.setPosition({bx, by});
            target.draw(wallRect_);
            wallRect_.setSize({BW * std::clamp(e.hp / maxHp, 0.f, 1.f), BH});
            wallRect_.setFillColor(elite ? sf::Color(230, 60, 70, 245)
                                         : sf::Color(210, 60, 50, 240));
            wallRect_.setPosition({bx, by});
            target.draw(wallRect_);
        }
    }

    // Attack VFX paint LAST, so the arc and the burst always read on top of
    // the bodies they belong to — and, on the postfx path, into the very
    // same scene RT the grade runs over (see drawAttackFx).
    drawAttackFx(target, ox, oy);
}

// ── NPCs ────────────────────────────────────────────────────────────────
// No artwork yet, so a survivor is a two-shape figure (head + body) in a
// cool slate/teal — deliberately unlike the loot (textures or bright ItemDef
// colour squares) and unlike the zombies (warm sprite art). At 26 px the
// silhouette is what has to read, and a head over a body does.
//
// The talk target is drawn with the SAME ring-plus-hint treatment the loot
// highlight uses, so "walk up and press E" looks identical everywhere.
void Game::drawNPCs(sf::RenderTarget& target) {
    const float ox = WIN_W * 0.5f - camera_.cx;
    const float oy = WIN_H * 0.5f - camera_.cy;

    for (int i = 0; i < static_cast<int>(npcs_.size()); ++i) {
        const NPC& n = npcs_[i];
        const float sx = n.x + ox;
        const float sy = n.y + oy;
        if (sx + ITEM_BOX < 0.f || sx > static_cast<float>(WIN_W) ||
            sy + ITEM_BOX < 0.f || sy > static_cast<float>(WIN_H))
            continue; // culled

        if (npcTexOk_[n.id]) {
            // Player-scale figure: SPRITE_PX tall, feet on the box bottom,
            // horizontally centred on the box. Same anchor maths as the
            // procedural shapes below, so switching art cannot move anybody.
            const sf::Vector2u sz = npcTex_[n.id].getSize();
            const float sc = SPRITE_PX / static_cast<float>(sz.y);
            sf::Sprite spr(npcTex_[n.id]);
            spr.setScale({sc, sc});
            spr.setPosition({sx + ITEM_BOX * 0.5f - static_cast<float>(sz.x) * sc * 0.5f,
                             sy + ITEM_BOX - static_cast<float>(sz.y) * sc});
            target.draw(spr);
        } else {
        // Body: a short coat block, slightly narrower than the box.
        wallRect_.setSize({ITEM_BOX * 0.62f, ITEM_BOX * 0.52f});
        wallRect_.setFillColor(sf::Color(74, 96, 106));
        wallRect_.setPosition({sx + ITEM_BOX * 0.19f, sy + ITEM_BOX * 0.44f});
        target.draw(wallRect_);
        // Head: a circle sitting on the shoulders.
        sf::CircleShape head(ITEM_BOX * 0.19f);
        head.setFillColor(sf::Color(148, 176, 184));
        head.setPosition({sx + ITEM_BOX * 0.5f - ITEM_BOX * 0.19f,
                          sy + ITEM_BOX * 0.10f});
        target.draw(head);
        }

        if (i == talkNpcIdx_ && state_ == GameState::Game) {
            // The highlight must cover the FIGURE, not the interaction box.
            // The box is the 26 px footprint at the feet while the sprite is
            // SPRITE_PX (72) tall, so a box around it framed the survivor's
            // legs — reported as "靠近时只有下半身有个方框". The rect now
            // matches what is drawn, and falls back to the small box only
            // when there is no sprite (the procedural figure really is small).
            // Geometry lives in npcHighlightRect (ui.hpp) so a headless probe
            // can pin it: the frame must cover the FIGURE, not the 26 px
            // footprint whose legs it used to frame.
            float dw = 0.f;
            if (npcTexOk_[n.id]) {
                const sf::Vector2u sz = npcTex_[n.id].getSize();
                dw = static_cast<float>(sz.x) *
                     (SPRITE_PX / static_cast<float>(sz.y));
            }
            const ScreenRect hr = npcHighlightRect(
                sx, sy, dw, SPRITE_PX, npcTexOk_[n.id]);
            sf::RectangleShape hl({hr.w, hr.h});
            hl.setPosition({hr.x, hr.y});
            // A 70-alpha wash looked right over a 26 px box but tints a
            // full-height figure blue; with a sprite the outline carries the
            // signal and the fill is a hint.
            hl.setFillColor(npcTexOk_[n.id] ? sf::Color(120, 210, 230, 22)
                                            : sf::Color(120, 210, 230, 70));
            hl.setOutlineColor(sf::Color(120, 210, 230, 230));
            hl.setOutlineThickness(2.f);
            target.draw(hl);

            if (uiFontOk_) {
                const NPCDialogue& d = npcDialogue(n.id);
                const char* nm = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
                CachedText nameCt = cachedText(uiFont_, std::string_view(nm), 14);
                nameCt.text.setFillColor(sf::Color(190, 232, 240, 235));
                placeText(nameCt,
                          sx + ITEM_BOX * 0.5f - nameCt.bounds.size.x * 0.5f -
                              nameCt.bounds.position.x,
                          sy - SPRITE_PX - 22.f);
                target.draw(nameCt.text);

                const char* hint = lang_ == Lang::ZH ? "按 E 交谈" : "E: talk";
                CachedText ct = cachedText(uiFont_, std::string_view(hint), 14);
                ct.text.setFillColor(sf::Color(120, 210, 230, 230));
                placeText(ct,
                          sx + ITEM_BOX * 0.5f - ct.bounds.size.x * 0.5f -
                              ct.bounds.position.x,
                          sy - SPRITE_PX - 4.f);
                target.draw(ct.text);
            }
        }
    }
}

// ── Chests ──────────────────────────────────────────────────────────────
// A chest is a box with a lid seam and a gold latch — three rectangles, no
// artwork needed, and it reads as "container" at 26 px. An EMPTIED chest is
// drawn darker with the lid open (a raised flap), so a cleared room is
// visibly cleared instead of hiding a second visit behind an identical
// sprite.
void Game::drawChests(sf::RenderTarget& target) {
    const float ox = WIN_W * 0.5f - camera_.cx;
    const float oy = WIN_H * 0.5f - camera_.cy;

    const std::vector<Chest>& list = activeChests();
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        const Chest& c = list[static_cast<std::size_t>(i)];
        const float sx = c.x + ox;
        const float sy = c.y + oy;
        if (sx + ITEM_BOX < 0.f || sx > static_cast<float>(WIN_W) ||
            sy + ITEM_BOX < 0.f || sy > static_cast<float>(WIN_H))
            continue; // culled

        const bool spent = c.empty();
        const int frame = spent ? 1 : 0;
        if (chestTexOk_[frame]) {
            // 128x128 source into the 26 px box, bottom-anchored so the chest
            // sits ON the ground the way the procedural one did. Aspect-fit
            // (never stretch): the art is square today, but a future
            // non-square chest must not skew.
            const sf::Vector2u sz = chestTex_[frame].getSize();
            const float sc = std::min(ITEM_BOX / static_cast<float>(sz.x),
                                      ITEM_BOX / static_cast<float>(sz.y));
            sf::Sprite spr(chestTex_[frame]);
            spr.setScale({sc, sc});
            spr.setPosition({sx + (ITEM_BOX - static_cast<float>(sz.x) * sc) * 0.5f,
                             sy + ITEM_BOX - static_cast<float>(sz.y) * sc});
            target.draw(spr);
        } else {
        // Body.  (procedural fallback: art missing or failed to load)
        wallRect_.setSize({ITEM_BOX, ITEM_BOX * 0.62f});
        wallRect_.setFillColor(spent ? sf::Color(74, 58, 44) : sf::Color(120, 86, 52));
        wallRect_.setPosition({sx, sy + ITEM_BOX * 0.38f});
        target.draw(wallRect_);
        // Lid: flat when full, tilted-up (a shorter band lifted) when empty.
        wallRect_.setSize({ITEM_BOX, ITEM_BOX * (spent ? 0.20f : 0.30f)});
        wallRect_.setFillColor(spent ? sf::Color(92, 70, 52) : sf::Color(146, 106, 66));
        wallRect_.setPosition({sx, sy + ITEM_BOX * (spent ? 0.10f : 0.08f)});
        target.draw(wallRect_);
        // Latch.
        wallRect_.setSize({ITEM_BOX * 0.16f, ITEM_BOX * 0.18f});
        wallRect_.setFillColor(spent ? sf::Color(120, 104, 80) : sf::Color(226, 190, 96));
        wallRect_.setPosition({sx + ITEM_BOX * 0.42f, sy + ITEM_BOX * 0.34f});
        target.draw(wallRect_);
        }

        if (i == chestIdx_ && state_ == GameState::Game) {
            sf::RectangleShape hl({ITEM_BOX + 6.f, ITEM_BOX + 6.f});
            hl.setPosition({sx - 3.f, sy - 3.f});
            hl.setFillColor(sf::Color(226, 190, 96, 60));
            hl.setOutlineColor(sf::Color(240, 210, 120, 230));
            hl.setOutlineThickness(2.f);
            target.draw(hl);

            if (uiFontOk_) {
                const char* hint = c.empty()
                    ? (lang_ == Lang::ZH ? "空箱子" : "Empty")
                    : (lang_ == Lang::ZH ? "按 E 打开" : "E: open");
                CachedText ct = cachedText(uiFont_, std::string_view(hint), 14);
                ct.text.setFillColor(sf::Color(240, 210, 120, 230));
                placeText(ct, sx + ITEM_BOX * 0.5f - ct.bounds.size.x * 0.5f -
                                  ct.bounds.position.x,
                          sy - SPRITE_PX - 4.f);
                target.draw(ct.text);
            }
        }
    }
}

// ── Buildings ────────────────────────────────────────────────────────────
// A footprint with a pitched roof, a door on the south side and a small
// window: enough to read as "a place" at this scale. The highlight and the
// hint appear when the player is close enough for E.
void Game::drawBuildings(sf::RenderTarget& target) {
    const float ox = WIN_W * 0.5f - camera_.cx;
    const float oy = WIN_H * 0.5f - camera_.cy;

    for (int i = 0; i < static_cast<int>(buildings_.size()); ++i) {
        const Building& bd = buildings_[static_cast<std::size_t>(i)];
        const float sx = bd.x + ox;
        const float sy = bd.y + oy;
        if (sx + BUILDING_W < 0.f || sx > static_cast<float>(WIN_W) ||
            sy + BUILDING_H < 0.f || sy > static_cast<float>(WIN_H))
            continue; // culled

        // Roof colour per kind: residential brown, shop olive, shelter slate.
        sf::Color roof(120, 84, 60);
        if (bd.kind == 1) roof = sf::Color(96, 100, 76);
        else if (bd.kind == 2) roof = sf::Color(84, 92, 104);

        sf::RectangleShape body({BUILDING_W, BUILDING_H - 26.f});
        body.setPosition({sx, sy + 26.f});
        body.setFillColor(sf::Color(roof.r - 34, roof.g - 30, roof.b - 28));
        body.setOutlineColor(sf::Color(30, 28, 26));
        body.setOutlineThickness(2.f);
        target.draw(body);

        // Roof: a trapezoid, drawn as a stretched triangle-topped slab.
        sf::ConvexShape roofShape(4);
        roofShape.setPoint(0, {0.f, 26.f});
        roofShape.setPoint(1, {BUILDING_W * 0.5f, 0.f});
        roofShape.setPoint(2, {BUILDING_W, 26.f});
        roofShape.setPoint(3, {0.f, 26.f});
        roofShape.setPosition({sx, sy});
        roofShape.setFillColor(roof);
        roofShape.setOutlineColor(sf::Color(28, 24, 22));
        roofShape.setOutlineThickness(2.f);
        target.draw(roofShape);

        // Door (south face, centred) — also the visual promise of "press E".
        sf::RectangleShape door({44.f, 34.f});
        door.setPosition({sx + BUILDING_W * 0.5f - 22.f, sy + BUILDING_H - 34.f});
        door.setFillColor(sf::Color(48, 36, 28));
        door.setOutlineColor(sf::Color(24, 20, 18));
        door.setOutlineThickness(1.f);
        target.draw(door);

        // Window, so the building is not a featureless block.
        sf::RectangleShape win({26.f, 20.f});
        win.setPosition({sx + 22.f, sy + 44.f});
        win.setFillColor(sf::Color(150, 170, 160, 200));
        target.draw(win);
        win.setPosition({sx + BUILDING_W - 48.f, sy + 44.f});
        target.draw(win);

        if (i == buildingIdx_ && state_ == GameState::Game) {
            sf::RectangleShape hl({BUILDING_W + 6.f, BUILDING_H + 6.f});
            hl.setPosition({sx - 3.f, sy - 3.f});
            hl.setFillColor(sf::Color(120, 210, 230, 18));
            hl.setOutlineColor(sf::Color(120, 210, 230, 230));
            hl.setOutlineThickness(2.f);
            target.draw(hl);

            if (uiFontOk_) {
                const char* hint = lang_ == Lang::ZH ? "按 E 进入" : "E: enter";
                CachedText ct = cachedText(uiFont_, std::string_view(hint), 14);
                ct.text.setFillColor(sf::Color(120, 210, 230, 235));
                placeText(ct,
                          sx + BUILDING_W * 0.5f - ct.bounds.size.x * 0.5f -
                              ct.bounds.position.x,
                          sy - 20.f);
                target.draw(ct.text);
            }
        }
    }
}

// ── Interior ─────────────────────────────────────────────────────────────
// One screen: floor, wall rects, the exit mat, and the containers (drawn by
// drawChests from activeChests). No ground items, no survivors, no zombies —
// an interior is a quiet place, and the lighting stays neutral so the lantern
// is not needed to see.
void Game::drawInterior(sf::RenderTarget& target) {
    const float W = INTERIOR_PX;
    sf::Color floor(64, 58, 50);
    if (inBuilding_ >= 0 && inBuilding_ < static_cast<int>(buildings_.size())) {
        const int k = buildings_[static_cast<std::size_t>(inBuilding_)].kind;
        if (k == 1) floor = sf::Color(56, 60, 48);
        else if (k == 2) floor = sf::Color(50, 56, 64);
    }
    floorRect_.setSize({W, W});
    floorRect_.setPosition({0.f, 0.f}); // camera sits on the interior centre
    floorRect_.setFillColor(floor);
    target.draw(floorRect_);

    // Plank lines, so the floor has scale without a texture.
    sf::RectangleShape plank({W, 2.f});
    plank.setFillColor(sf::Color(0, 0, 0, 26));
    for (float y = 40.f; y < W; y += 64.f) {
        plank.setPosition({0.f, y});
        target.draw(plank);
    }

    // Exit mat: the gap in the bottom wall, drawn as a threshold.
    const float gapL = (W - INTERIOR_DOOR_W) * 0.5f;
    sf::RectangleShape mat({INTERIOR_DOOR_W, 12.f});
    mat.setPosition({gapL, W - 14.f});
    mat.setFillColor(sf::Color(150, 120, 70));
    target.draw(mat);

    // "Press E to leave" while standing on the threshold.
    if (uiFontOk_ && onExitMat()) {
        const char* hint = lang_ == Lang::ZH ? "按 E 离开" : "E: leave";
        CachedText ct = cachedText(uiFont_, std::string_view(hint), 14);
        ct.text.setFillColor(sf::Color(240, 214, 150, 235));
        placeText(ct, W * 0.5f - ct.bounds.size.x * 0.5f -
                          ct.bounds.position.x,
                  W - 150.f);
        target.draw(ct.text);
    }

    for (const sf::FloatRect& w : interiorWalls_) {
        wallRect_.setSize(w.size);
        wallRect_.setPosition(w.position);
        wallRect_.setFillColor(sf::Color(108, 102, 92));
        target.draw(wallRect_);
    }
}
