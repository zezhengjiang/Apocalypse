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

// ── Rattle pulse: where the noise IS ────────────────────────────────────────
// The diversion leaves nothing on the floor (no GroundItem — the effect
// lives on the bodies as runtime-only divert fields), so the ringing point
// is READ BACK from whichever bodies still carry the stamp: divertX/divertY
// is the landing point and the longest timer left says how loud it still is.
// Drawn in the ground layer, ahead of drawEntities like the fire ring, so a
// body walking to its noise still reads on top of it. Two thin rings rather
// than a filled disc: this is sound, not fire — the drawn thing has to say
// what the mechanic is (rule 1) — and the alpha fades with the countdown, so
// the pulse dies on the same frames the diversion does.
void Game::drawDivertPulse(sf::RenderTarget& target) {
    float left = 0.f, px = 0.f, py = 0.f;
    for (const Enemy& e : enemies_) {
        if (!e.alive || e.divertTimer <= left)
            continue;
        left = e.divertTimer;
        px = e.divertX;
        py = e.divertY;
    }
    if (left <= 0.f)
        return; // nobody is under its spell: there is no ring to draw
    const float ox = WIN_W * 0.5f - camera_.cx;
    const float oy = WIN_H * 0.5f - camera_.cy;
    const float rx = px + ox, ry = py + oy;
    if (rx + RATTLE_PULSE_RADIUS < 0.f ||
        rx - RATTLE_PULSE_RADIUS > static_cast<float>(WIN_W) ||
        ry + RATTLE_PULSE_RADIUS < 0.f ||
        ry - RATTLE_PULSE_RADIUS > static_cast<float>(WIN_H))
        return; // culled: off the 800×800 view
    const float loud = std::min(1.f, left / RATTLE_DIVERT_SEC);
    const auto alpha = static_cast<std::uint8_t>(46.f + 130.f * loud);
    const float radii[2] = {RATTLE_PULSE_RADIUS, RATTLE_PULSE_RADIUS * 0.58f};
    for (const float r : radii) {
        sf::CircleShape ring(r);
        ring.setOrigin({r, r});
        ring.setPosition({rx, ry});
        ring.setFillColor(sf::Color::Transparent);
        ring.setOutlineColor(sf::Color(150, 220, 255, alpha)); // sonar blue
        ring.setOutlineThickness(2.f);
        target.draw(ring);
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

        // ── Burning patch: draw the circle that burns, at the ONE radius
        //    damage (updateFirePatches) and fire-shy avoidance
        //    (updateEnemies) both read through firePatchCircle — what you
        //    see is exactly what burns and what the light bodies walk
        //    around (rule 1). It is drawn BEFORE the bodies
        //    (drawGroundItems runs ahead of drawEntities), so a zombie
        //    standing in the fire still reads on top of it. The alpha
        //    fades with the remaining fuel: a dying patch dims before it
        //    goes out. Own, wider cull — the ring reaches MOLOTOV_PATCH_RADIUS
        //    (60 px) past the icon's 26. ──
        float pcx, pcy, prad;
        if (firePatchCircle(it, pcx, pcy, prad)) {
            const float rx = pcx + ox, ry = pcy + oy;
            if (rx + prad >= 0.f &&
                rx - prad <= static_cast<float>(WIN_W) &&
                ry + prad >= 0.f &&
                ry - prad <= static_cast<float>(WIN_H)) {
                const float fuel =
                    std::min(1.f, static_cast<float>(it.durability) /
                                      static_cast<float>(MOLOTOV_START_DUR));
                const auto alpha = static_cast<std::uint8_t>(60.f + 110.f * fuel);
                sf::CircleShape disc(prad);
                disc.setOrigin({prad, prad});
                disc.setPosition({rx, ry});
                disc.setFillColor(sf::Color(230, 96, 24, alpha));
                target.draw(disc);
                sf::CircleShape ring(prad);
                ring.setOrigin({prad, prad});
                ring.setPosition({rx, ry});
                ring.setFillColor(sf::Color::Transparent);
                ring.setOutlineColor(sf::Color(255, 176, 64, alpha));
                ring.setOutlineThickness(2.f);
                target.draw(ring);
            }
        }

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
        // The elite and the brute are drawn larger from the same feet line,
        // so their visible box is wider and reaches higher than the shared
        // cull box. Culling them with the normal box would pop them in only
        // after their head was already on screen. One scale covers both.
        const float sc = enemyDrawScale(e.id);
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
        const float drawSc = enemyDrawScale(e.id);
        if (drawSc != 1.f) {
            // Bigger bodies keep their FEET on the same ground line. The
            // sprite's origin is the content TOP-centre, so scaling grows it
            // downward; shifting up by the extra height restores the anchor
            // the player shares.
            const sf::Vector2f base = spr.getScale();
            spr.setScale({base.x * drawSc, base.y * drawSc});
            spr.setPosition({pos.x, pos.y - dh * (drawSc - 1.f)});
        } else {
            spr.setPosition(pos);
        }
        // Body tint: hit flash wins; otherwise the elite and the two variant
        // bodies must read apart at a glance (green shambler, jaundiced
        // runner, rust brute).
        sf::Color tint(150, 205, 120); // infected green (shambler)
        if (elite)
            tint = sf::Color(235, 120, 110);
        else if (enemyVariant(e.id) == EnemyVariant::Runner)
            tint = sf::Color(218, 194, 112); // fast, pale
        else if (enemyVariant(e.id) == EnemyVariant::Brute)
            tint = sf::Color(170, 132, 96);  // heavy, rust
        spr.setColor(e.hitFlash > 0.f ? sf::Color(255, 110, 100) : tint);
        target.draw(spr);

        // Damage bar above wounded zombies (hidden at full HP). The bar uses
        // the body's OWN maximum, or a runner would look wounded from birth
        // and a brute would look full at 20 HP. Width and head offset follow
        // the same draw scale, so the bar clears every silhouette.
        const float maxHp = enemyMaxHp(e.id);
        if (e.hp < maxHp) {
            const float BW = 46.f * drawSc, BH = 5.f * drawSc;
            const float bx = e.x + ox - BW * 0.5f;
            const float by = e.y + oy - dh * (drawSc - 1.f) - 10.f;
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
// Six silhouettes, not one recoloured box: a pitched house with a chimney, a
// shop with an awning and storefront, a clinic with a roof cross, a low
// corrugated warehouse with a roll-up door, a sawtooth workshop, and a chapel
// with a steeple. All are primitives — no textures — so they stay crisp at
// the room-snapped camera scale.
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

        const int kind = (bd.kind >= 0 && bd.kind < BK_COUNT) ? bd.kind : BK_HOME;
        const int cond = (bd.condition >= 0 && bd.condition < BCOND_COUNT)
                             ? bd.condition
                             : BCOND_INTACT;

        sf::Color roof(122, 86, 62), wall(92, 74, 60), trim(52, 40, 32);
        switch (kind) {
            case BK_SHOP:
                roof = {88, 96, 72};  wall = {100, 92, 70};  trim = {48, 46, 34};
                break;
            case BK_CLINIC:
                roof = {100, 116, 120}; wall = {156, 164, 160}; trim = {70, 84, 86};
                break;
            case BK_WAREHOUSE:
                roof = {86, 90, 96};  wall = {108, 104, 96}; trim = {52, 50, 46};
                break;
            case BK_WORKSHOP:
                roof = {96, 84, 70};  wall = {116, 106, 90}; trim = {58, 48, 38};
                break;
            case BK_CHAPEL:
                roof = {100, 88, 112}; wall = {124, 114, 132}; trim = {60, 52, 72};
                break;
            case BK_HOME:
            default:
                break;
        }
        // Condition reads BEFORE the player commits to the door: a stocked
        // place is still painted and barred, a ransacked shell is grimed and
        // boarded, a burnt one is nearly black. The silhouette stays the
        // archetype's — the place is still recognisable.
        if (cond == BCOND_STOCKED) {
            roof = sf::Color(roof.r + 16, roof.g + 14, roof.b + 12);
            wall = sf::Color(wall.r + 14, wall.g + 12, wall.b + 10);
            trim = sf::Color(trim.r + 10, trim.g + 9, trim.b + 8);
        } else if (cond == BCOND_RANSACKED) {
            roof = sf::Color(roof.r * 3 / 4, roof.g * 3 / 4, roof.b * 3 / 4);
            wall = sf::Color(wall.r * 3 / 4, wall.g * 3 / 4, wall.b * 3 / 4);
            trim = sf::Color(trim.r * 3 / 4, trim.g * 3 / 4, trim.b * 3 / 4);
        } else if (cond == BCOND_BURNT) {
            roof = sf::Color(56, 48, 43);
            wall = sf::Color(72, 62, 56);
            trim = sf::Color(32, 28, 26);
        }

        // Shared primitives. Outlines keep every shape readable against the
        // room floor without loading a single texture.
        const auto rect = [&](float x, float y, float w, float h,
                              sf::Color fill, sf::Color outline,
                              float thick) {
            sf::RectangleShape r({w, h});
            r.setPosition({x, y});
            r.setFillColor(fill);
            r.setOutlineColor(outline);
            r.setOutlineThickness(thick);
            target.draw(r);
        };
        const auto roofShape = [&](std::initializer_list<sf::Vector2f> pts,
                                   sf::Color fill) {
            sf::ConvexShape s(pts.size());
            int k = 0;
            for (const sf::Vector2f& p : pts)
                s.setPoint(static_cast<std::size_t>(k++), p);
            s.setPosition({sx, sy});
            s.setFillColor(fill);
            s.setOutlineColor(sf::Color(28, 24, 22));
            s.setOutlineThickness(2.f);
            target.draw(s);
        };

        // Body height differs by kind: flat-roofed commercial buildings start
        // higher than pitched houses.
        const float roofBand = (kind == BK_HOME)     ? 26.f
                             : (kind == BK_CHAPEL)   ? 30.f
                             : (kind == BK_WORKSHOP) ? 18.f
                                                     : 16.f;
        rect(sx, sy + roofBand, BUILDING_W, BUILDING_H - roofBand,
             sf::Color(wall.r - 34, wall.g - 30, wall.b - 28), sf::Color(30, 28, 26), 2.f);

        // ── Roof + facade per archetype ──
        if (kind == BK_HOME) {
            roofShape({{0.f, 26.f}, {BUILDING_W * 0.5f, 0.f},
                       {BUILDING_W, 26.f}, {0.f, 26.f}}, roof);
            rect(sx + 104.f, sy - 4.f, 16.f, 34.f, sf::Color(96, 62, 48),
                 sf::Color(34, 26, 24), 1.f); // chimney
        } else if (kind == BK_SHOP) {
            rect(sx - 3.f, sy + 8.f, BUILDING_W + 6.f, 12.f, roof,
                 sf::Color(28, 24, 22), 1.f); // flat parapet
            // Awning over the door: alternating stripes.
            for (int s = 0; s < 5; ++s) {
                rect(sx + 33.f + s * 17.f, sy + BUILDING_H - 60.f, 17.f, 14.f,
                     (s % 2 == 0) ? sf::Color(152, 58, 50)
                                  : sf::Color(214, 200, 168),
                     sf::Color(40, 30, 26), 1.f);
            }
            rect(sx + BUILDING_W * 0.5f - 30.f, sy + 24.f, 60.f, 16.f,
                 sf::Color(210, 196, 160), sf::Color(44, 38, 30), 1.f); // sign
        } else if (kind == BK_CLINIC) {
            rect(sx - 3.f, sy + 4.f, BUILDING_W + 6.f, 10.f, roof,
                 sf::Color(28, 30, 30), 1.f);
            // Roof cross in a white sign box.
            rect(sx + BUILDING_W - 52.f, sy - 10.f, 30.f, 30.f,
                 sf::Color(238, 238, 232), sf::Color(70, 80, 82), 1.f);
            rect(sx + BUILDING_W - 43.f, sy - 5.f, 12.f, 20.f, sf::Color(198, 54, 48), sf::Color::Transparent, 0.f);
            rect(sx + BUILDING_W - 48.f, sy, 22.f, 10.f, sf::Color(198, 54, 48), sf::Color::Transparent, 0.f);
        } else if (kind == BK_WAREHOUSE) {
            rect(sx - 3.f, sy + 6.f, BUILDING_W + 6.f, 12.f, roof,
                 sf::Color(28, 28, 30), 1.f);
            for (int cLine = 0; cLine < 3; ++cLine) // corrugated roof ridges
                rect(sx + 14.f + cLine * 44.f, sy + 7.f, 30.f, 10.f,
                     sf::Color(roof.r + 18, roof.g + 18, roof.b + 18),
                     sf::Color::Transparent, 0.f);
            // Roll-up door with slats.
            rect(sx + BUILDING_W * 0.5f - 32.f, sy + BUILDING_H - 46.f,
                 64.f, 46.f, sf::Color(84, 88, 86), sf::Color(32, 34, 34), 1.f);
            for (int slat = 0; slat < 4; ++slat)
                rect(sx + BUILDING_W * 0.5f - 30.f,
                     sy + BUILDING_H - 40.f + slat * 10.f, 60.f, 3.f,
                     sf::Color(114, 118, 114), sf::Color::Transparent, 0.f);
        } else if (kind == BK_WORKSHOP) {
            // Sawtooth roof: three teeth across the top.
            for (int tooth = 0; tooth < 3; ++tooth) {
                const float x0 = static_cast<float>(tooth) * (BUILDING_W / 3.f);
                roofShape({{x0, 18.f}, {x0 + BUILDING_W / 6.f, 0.f},
                           {x0 + BUILDING_W / 3.f, 18.f}}, roof);
            }
            rect(sx + 26.f, sy - 8.f, 10.f, 26.f, sf::Color(72, 68, 62),
                 sf::Color(30, 28, 26), 1.f); // vent pipe
            rect(sx + BUILDING_W - 42.f, sy - 14.f, 10.f, 32.f,
                 sf::Color(72, 68, 62), sf::Color(30, 28, 26), 1.f);
        } else if (kind == BK_CHAPEL) {
            roofShape({{0.f, 30.f}, {BUILDING_W * 0.5f, -12.f},
                       {BUILDING_W, 30.f}, {0.f, 30.f}}, roof);
            // Steeple + cross, rising above the ridge.
            const float cx = BUILDING_W * 0.5f;
            rect(sx + cx - 11.f, sy - 26.f, 22.f, 30.f, sf::Color(138, 126, 146),
                 sf::Color(30, 26, 32), 1.f);
            rect(sx + cx - 2.f, sy - 44.f, 4.f, 20.f, sf::Color(70, 62, 78),
                 sf::Color::Transparent, 0.f);
            rect(sx + cx - 9.f, sy - 38.f, 18.f, 4.f, sf::Color(70, 62, 78),
                 sf::Color::Transparent, 0.f);
        }

        // ── Door + windows ──
        if (kind == BK_CLINIC) {
            rect(sx + 20.f, sy + 40.f, 58.f, 30.f, sf::Color(176, 202, 202),
                 sf::Color(64, 78, 80), 1.f); // wide glazing
            rect(sx + BUILDING_W * 0.5f - 22.f, sy + BUILDING_H - 34.f,
                 44.f, 34.f, sf::Color(64, 84, 86), sf::Color(28, 34, 34), 1.f);
        } else if (kind == BK_CHAPEL) {
            const float doorL = sx + BUILDING_W * 0.5f - 20.f;
            sf::CircleShape arch(20.f, 18);
            arch.setPosition({doorL, sy + BUILDING_H - 56.f});
            arch.setFillColor(sf::Color(74, 60, 50));
            target.draw(arch);
            rect(doorL, sy + BUILDING_H - 38.f, 40.f, 38.f,
                 sf::Color(74, 60, 50), sf::Color(28, 22, 20), 1.f);
            for (int winI = 0; winI < 2; ++winI) {
                const float wx = sx + (winI == 0 ? 32.f : BUILDING_W - 46.f);
                rect(wx, sy + 46.f, 14.f, 36.f, sf::Color(166, 176, 214),
                     sf::Color(44, 38, 52), 1.f);
                sf::CircleShape top(7.f, 14);
                top.setPosition({wx, sy + 40.f});
                top.setFillColor(sf::Color(166, 176, 214));
                target.draw(top);
            }
        } else {
            // Standard plank door (a wide one for the workshop/warehouse).
            const float doorW = (kind == BK_WAREHOUSE)   ? 64.f
                              : (kind == BK_WORKSHOP)    ? 52.f
                                                          : 44.f;
            if (kind != BK_WAREHOUSE) // warehouse already drew its roll-up
                rect(sx + BUILDING_W * 0.5f - doorW * 0.5f,
                     sy + BUILDING_H - 34.f, doorW, 34.f,
                     sf::Color(48, 36, 28), sf::Color(24, 20, 18), 1.f);
            // Windows: shop gets a wide storefront, the rest get two panes.
            if (kind == BK_SHOP) {
                rect(sx + 18.f, sy + 44.f, 46.f, 30.f, sf::Color(150, 170, 160, 210),
                     sf::Color(40, 38, 30), 1.f);
                rect(sx + BUILDING_W - 64.f, sy + 44.f, 46.f, 30.f,
                     sf::Color(150, 170, 160, 210), sf::Color(40, 38, 30), 1.f);
            } else {
                rect(sx + 22.f, sy + 44.f, 26.f, 20.f, sf::Color(150, 170, 160, 200),
                     sf::Color::Transparent, 0.f);
                rect(sx + BUILDING_W - 48.f, sy + 44.f, 26.f, 20.f,
                     sf::Color(150, 170, 160, 200), sf::Color::Transparent, 0.f);
            }
        }

        // ── Condition overlay: drawn last so it sits on the facade ──
        if (cond == BCOND_STOCKED) {
            // Still sealed: the door is barred with fresh timber, not boarded
            // over the glazing. A chalk mark says somebody meant to return.
            const float doorW = (kind == BK_WAREHOUSE)   ? 64.f
                              : (kind == BK_WORKSHOP)    ? 52.f
                              : (kind == BK_CHAPEL)      ? 40.f
                                                          : 44.f;
            const float doorL = sx + BUILDING_W * 0.5f - doorW * 0.5f;
            for (int b = 0; b < 2; ++b)
                rect(doorL - 4.f, sy + BUILDING_H - 28.f + b * 14.f,
                     doorW + 8.f, 7.f, sf::Color(122, 96, 62),
                     sf::Color(48, 36, 24), 1.f);
            rect(sx + BUILDING_W * 0.5f - 5.f, sy + BUILDING_H - 54.f,
                 10.f, 10.f, sf::Color(206, 198, 168, 190),
                 sf::Color::Transparent, 0.f);
        } else if (cond == BCOND_RANSACKED) {
            // Boards nailed across the glazing: stripped and shut up.
            for (int b = 0; b < 3; ++b)
                rect(sx + 10.f, sy + 40.f + b * 12.f, BUILDING_W - 20.f, 7.f,
                     sf::Color(92, 70, 50), sf::Color(44, 34, 24), 1.f);
        } else if (cond == BCOND_BURNT) {
            // A collapsed corner and soot streaks: the fire took the roof.
            roofShape({{BUILDING_W, roofBand}, {BUILDING_W - 52.f, roofBand},
                       {BUILDING_W, roofBand + 46.f}},
                      sf::Color(20, 18, 17));
            roofShape({{0.f, roofBand}, {34.f, roofBand},
                       {0.f, roofBand + 26.f}},
                      sf::Color(20, 18, 17));
            for (int s = 0; s < 4; ++s)
                rect(sx + 16.f + s * 33.f, sy + roofBand + 2.f, 9.f,
                     BUILDING_H - roofBand - 4.f, sf::Color(12, 10, 9, 150),
                     sf::Color::Transparent, 0.f);
            // Blown-out glazing: two black panes, whatever the archetype had.
            rect(sx + 18.f, sy + 42.f, 46.f, 34.f,
                 sf::Color(16, 15, 14), sf::Color(34, 30, 27), 1.f);
            rect(sx + BUILDING_W - 66.f, sy + 42.f, 46.f, 34.f,
                 sf::Color(16, 15, 14), sf::Color(34, 30, 27), 1.f);
            // The doorway is a black hole in a burnt shell.
            rect(sx + BUILDING_W * 0.5f - 22.f, sy + BUILDING_H - 32.f,
                 44.f, 32.f, sf::Color(10, 9, 8), sf::Color(26, 22, 20), 1.f);
        }

        if (i == buildingIdx_ && state_ == GameState::Game) {
            sf::RectangleShape hl({BUILDING_W + 6.f, BUILDING_H + 6.f});
            hl.setPosition({sx - 3.f, sy - 3.f});
            hl.setFillColor(sf::Color(120, 210, 230, 18));
            hl.setOutlineColor(sf::Color(120, 210, 230, 230));
            hl.setOutlineThickness(2.f);
            target.draw(hl);

            if (uiFontOk_) {
                const std::string hint =
                    std::string(lang_ == Lang::ZH ? "按 E 进入 · "
                                                 : "E: enter · ") +
                    (lang_ == Lang::ZH ? buildingNameZh(kind)
                                       : buildingNameEn(kind));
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
// is not needed to see. The furniture comes from buildInteriorWalls(); the
// palette and floor decals come from the archetype, so the room reads as the
// kind of place it is before you open a single chest.
void Game::drawInterior(sf::RenderTarget& target) {
    const float W = INTERIOR_PX;
    int kind = BK_HOME;
    int cond = BCOND_INTACT;
    int layout = 0;
    if (inBuilding_ >= 0 && inBuilding_ < static_cast<int>(buildings_.size())) {
        const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
        if (bd.kind >= 0 && bd.kind < BK_COUNT)
            kind = bd.kind;
        if (bd.condition >= 0 && bd.condition < BCOND_COUNT)
            cond = bd.condition;
        if (bd.layout >= 0 && bd.layout < BK_LAYOUTS)
            layout = bd.layout;
    }

    sf::Color floor(64, 58, 50), wall(108, 102, 92);
    switch (kind) {
        case BK_SHOP:      floor = {60, 64, 52}; wall = {104, 108, 88}; break;
        case BK_CLINIC:    floor = {58, 66, 68}; wall = {120, 136, 138}; break;
        case BK_WAREHOUSE: floor = {58, 56, 54}; wall = {96, 92, 86}; break;
        case BK_WORKSHOP:  floor = {54, 52, 50}; wall = {102, 94, 84}; break;
        case BK_CHAPEL:    floor = {58, 54, 64}; wall = {112, 104, 124}; break;
        case BK_HOME:
        default:           break;
    }
    // Same palette shifts as the exterior, so the inside agrees with the
    // promise the outside made: kept, grimy-but-standing, or a burnt-out shell.
    if (cond == BCOND_STOCKED) {
        floor = sf::Color(floor.r + 16, floor.g + 14, floor.b + 12);
        wall = sf::Color(wall.r + 14, wall.g + 12, wall.b + 10);
    } else if (cond == BCOND_RANSACKED) {
        floor = sf::Color(floor.r * 4 / 5, floor.g * 4 / 5, floor.b * 4 / 5);
        wall = sf::Color(wall.r * 4 / 5, wall.g * 4 / 5, wall.b * 4 / 5);
    } else if (cond == BCOND_BURNT) {
        floor = sf::Color(38, 34, 31);
        wall = sf::Color(60, 52, 48);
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

    // Floor decals: pure decoration, never collision (the walls/chests are
    // what block). They are drawn BEFORE the walls so furniture sits on top.
    const auto decal = [&](float x, float y, float w, float h, sf::Color c) {
        sf::RectangleShape r({w, h});
        r.setPosition({x, y});
        r.setFillColor(c);
        target.draw(r);
    };
    if (cond == BCOND_STOCKED) {
        // Stocked: everything squared away. Neat crate rows against the
        // walls and a swept centre line — nobody looted this room.
        for (int s = 0; s < 4; ++s)
            decal(118.f + s * 26.f, 484.f, 22.f, 18.f,
                  sf::Color(122, 98, 64, 110));
        decal(548.f, 296.f, 58.f, 38.f, sf::Color(98, 80, 56, 100));
        decal(282.f, 300.f, 4.f, 218.f, sf::Color(0, 0, 0, 26));
    } else if (cond == BCOND_INTACT) {
        switch (kind) {
            case BK_HOME:
                decal(280.f, 470.f, 240.f, 92.f,
                      sf::Color(116, 66, 54, 70)); // rug
                break;
            case BK_SHOP:
                decal(120.f, 292.f, 380.f, 4.f,
                      sf::Color(20, 20, 16, 40)); // aisle
                decal(120.f, 432.f, 380.f, 4.f, sf::Color(20, 20, 16, 40));
                break;
            case BK_CLINIC:
                decal(380.f, 244.f, 40.f, 12.f,
                      sf::Color(74, 156, 116, 60)); // floor cross
                decal(394.f, 230.f, 12.f, 40.f, sf::Color(74, 156, 116, 60));
                break;
            case BK_WAREHOUSE:
                for (int s = 0; s < 6; ++s) // hazard stripes
                    decal(110.f + s * 34.f, 606.f, 18.f, 8.f,
                          sf::Color(196, 164, 66, 70));
                break;
            case BK_WORKSHOP: {
                sf::CircleShape stain(30.f, 18); // oil stain
                stain.setPosition({330.f, 440.f});
                stain.setFillColor(sf::Color(18, 18, 16, 60));
                target.draw(stain);
                break;
            }
            case BK_CHAPEL:
                decal(372.f, 238.f, 56.f, 500.f,
                      sf::Color(112, 42, 48, 70)); // aisle runner
                break;
            default:
                break;
        }
    } else if (cond == BCOND_RANSACKED) {
        // Anything worth taking is gone; what is left is dragged around.
        decal(140.f, 300.f, 90.f, 12.f, sf::Color(58, 48, 38, 130));
        decal(520.f, 420.f, 70.f, 10.f, sf::Color(58, 48, 38, 130));
        decal(160.f, 600.f, 40.f, 36.f, sf::Color(30, 26, 22, 100));
        decal(600.f, 500.f, 26.f, 22.f, sf::Color(30, 26, 22, 100));
    } else {
        // Burnt: ash beds and fallen beams, all flat (never collision).
        decal(110.f, 230.f, 190.f, 64.f, sf::Color(20, 18, 16, 120));
        decal(430.f, 380.f, 220.f, 80.f, sf::Color(20, 18, 16, 95));
        decal(200.f, 560.f, 60.f, 10.f, sf::Color(28, 24, 20, 150)); // beam
        decal(520.f, 150.f, 10.f, 70.f, sf::Color(28, 24, 20, 150)); // beam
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
        wallRect_.setFillColor(wall);
        target.draw(wallRect_);
    }

    // The workshop bench is the room's one VERB (see repairSelectedWeapon):
    // a metal plate on the floor in front of the real bench. It lights up
    // when the player is in reach and carries its own hint, so the key is
    // advertised only where pressing it does something.
    float wx = 0.f, wy = 0.f;
    if (buildingWorkbenchSpot(kind, layout, wx, wy)) {
        const sf::Color edge = workbenchNear_ ? sf::Color(120, 210, 230, 235)
                                              : sf::Color(40, 44, 46, 230);
        sf::RectangleShape plate({30.f, 18.f});
        plate.setPosition({wx - 15.f, wy - 9.f});
        plate.setFillColor(sf::Color(76, 82, 86));
        plate.setOutlineColor(edge);
        plate.setOutlineThickness(2.f);
        target.draw(plate);
        sf::RectangleShape bar({22.f, 4.f});
        bar.setPosition({wx - 11.f, wy - 2.f});
        bar.setFillColor(sf::Color(178, 186, 190));
        target.draw(bar);
        sf::RectangleShape grip({6.f, 10.f});
        grip.setPosition({wx + 6.f, wy - 5.f});
        grip.setFillColor(sf::Color(140, 146, 150));
        target.draw(grip);
        if (workbenchNear_ && uiFontOk_) {
            const char* hint = lang_ == Lang::ZH
                                   ? "E 修理武器 · 金属零件 ×1"
                                   : "E: repair weapon · 1 Metal Parts";
            CachedText ct = cachedText(uiFont_, std::string_view(hint), 14);
            ct.text.setFillColor(sf::Color(120, 210, 230, 235));
            // BELOW the plate: every plan puts the real bench wall directly
            // above the station, and dark cyan on dark wood is unreadable.
            // The floor under the plate is open in every authored plan.
            placeText(ct, wx - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
                      wy + 34.f);
            target.draw(ct.text);
        }
    }

    // The shop counter is the general store's verb (see tradeAtShop): a
    // wooden slab with a small crate on it, drawn at the interaction spot so
    // the floor decal and the reach square are the same thing. The hint
    // prints the ACTUAL offer for this building (condition included), so
    // the player never has to guess a rate. A burnt shop has no counter at
    // all — the fire took it, and nothing here can be worked.
    float sx = 0.f, sy = 0.f;
    if (buildingShopCounterSpot(kind, cond, layout, sx, sy)) {
        const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
        const ShopTrade offer = shopTradeOffer(bd);
        const sf::Color edge = shopNear_ ? sf::Color(238, 202, 120, 235)
                                         : sf::Color(46, 42, 36, 230);
        sf::RectangleShape top({38.f, 14.f});
        top.setPosition({sx - 19.f, sy - 7.f});
        top.setFillColor(sf::Color(112, 82, 52));
        top.setOutlineColor(edge);
        top.setOutlineThickness(2.f);
        target.draw(top);
        sf::RectangleShape legL({4.f, 9.f});
        legL.setPosition({sx - 15.f, sy + 7.f});
        legL.setFillColor(sf::Color(78, 56, 36));
        target.draw(legL);
        sf::RectangleShape legR({4.f, 9.f});
        legR.setPosition({sx + 11.f, sy + 7.f});
        legR.setFillColor(sf::Color(78, 56, 36));
        target.draw(legR);
        sf::RectangleShape crate({12.f, 9.f});
        crate.setPosition({sx - 6.f, sy - 15.f});
        crate.setFillColor(sf::Color(140, 104, 62));
        target.draw(crate);
        if (shopNear_ && uiFontOk_) {
            const ItemDef& payDef = itemDef(offer.pay);
            const ItemDef& getDef = itemDef(offer.get);
            const char* payName = lang_ == Lang::ZH ? payDef.nameZh
                                                    : payDef.nameEn;
            const char* getName = lang_ == Lang::ZH ? getDef.nameZh
                                                    : getDef.nameEn;
            const std::string hint =
                lang_ == Lang::ZH
                    ? std::string("E 以物易物 · ") +
                          std::to_string(offer.payCount) + " " + payName +
                          " → " + std::to_string(offer.getCount) + " " + getName
                    : std::string("E: trade ") +
                          std::to_string(offer.payCount) + " " + payName +
                          " for " + std::to_string(offer.getCount) + " " +
                          getName;
            CachedText ct = cachedText(uiFont_, hint, 14);
            ct.text.setFillColor(sf::Color(238, 202, 120, 235));
            // ABOVE the counter, clear of the crate and of a player standing
            // in front of it: the floor under the counter is where you stand,
            // so a downward hint would be printed across the character.
            placeText(ct, sx - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
                      sy - 34.f);
            target.draw(ct.text);
        }
    }

    // The warehouse salvage press is that archetype's verb (see
    // salvageSelectedWeapon): a squat metal block with a lever and a scrap
    // tray. It exists in every condition — the fire took the stock, not the
    // press. The hint names the SELECTED weapon and its actual yield when
    // one is held, so the player can see what a scrap would return.
    float px = 0.f, py = 0.f;
    if (buildingSalvageSpot(kind, layout, px, py)) {
        const sf::Color edge = salvageNear_ ? sf::Color(150, 214, 236, 235)
                                            : sf::Color(34, 38, 42, 230);
        sf::RectangleShape base({40.f, 20.f});
        base.setPosition({px - 20.f, py - 8.f});
        base.setFillColor(sf::Color(62, 68, 74));
        base.setOutlineColor(edge);
        base.setOutlineThickness(2.f);
        target.draw(base);
        sf::RectangleShape anvil({24.f, 7.f});
        anvil.setPosition({px - 12.f, py - 16.f});
        anvil.setFillColor(sf::Color(104, 112, 120));
        target.draw(anvil);
        sf::RectangleShape lever({4.f, 20.f});
        lever.setPosition({px + 12.f, py - 30.f});
        lever.setFillColor(sf::Color(150, 148, 142));
        target.draw(lever);
        sf::RectangleShape knob({9.f, 7.f});
        knob.setPosition({px + 9.5f, py - 34.f});
        knob.setFillColor(sf::Color(188, 94, 72));
        target.draw(knob);
        sf::RectangleShape tray({28.f, 5.f});
        tray.setPosition({px - 14.f, py + 13.f});
        tray.setFillColor(sf::Color(38, 42, 46));
        target.draw(tray);
        if (salvageNear_ && uiFontOk_) {
            ItemType mat = ItemType::MetalParts;
            int n = 0;
            const ItemStack sel =
                (inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS)
                    ? inv_.slots[static_cast<std::size_t>(inv_.selected)]
                    : ItemStack{};
            const bool canScrap = salvageYield(sel.type, mat, n);
            const ItemDef& selDef = itemDef(sel.type);
            const ItemDef& matDef = itemDef(mat);
            const char* selName = lang_ == Lang::ZH ? selDef.nameZh
                                                    : selDef.nameEn;
            const char* matName = lang_ == Lang::ZH ? matDef.nameZh
                                                    : matDef.nameEn;
            const std::string hint =
                canScrap
                    ? (lang_ == Lang::ZH
                           ? std::string("E 拆解 ") + selName + " → " +
                                 std::to_string(n) + " " + matName
                           : std::string("E: scrap ") + selName + " for " +
                                 std::to_string(n) + " " + matName)
                    : (lang_ == Lang::ZH
                           ? "E 拆解武器（先在快捷栏选中）"
                           : "E: scrap a weapon (select one first)");
            CachedText ct = cachedText(uiFont_, hint, 14);
            ct.text.setFillColor(sf::Color(150, 214, 236, 235));
            placeText(ct, px - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
                      py - 52.f);
            target.draw(ct.text);
        }
    }

    // The chapel altar is the chapel's verb (see keepVigil): a stone slab
    // with a lit candle. It stands in every condition — the fire took the
    // roof, not the stone. The hint prints the rate of the CURRENT hour
    // (night is cheaper and stronger), so the player can time the visit.
    float ax = 0.f, ay = 0.f;
    if (buildingChapelAltarSpot(kind, layout, ax, ay)) {
        const bool night = darkness() > 0.f;
        const int cost = static_cast<int>(night ? VIGIL_NIGHT_COST
                                                : VIGIL_DAY_COST);
        const int gain = static_cast<int>(night ? VIGIL_NIGHT_HEAL
                                                : VIGIL_DAY_HEAL);
        const sf::Color edge = vigilNear_ ? sf::Color(242, 214, 132, 235)
                                          : sf::Color(48, 44, 54, 230);
        sf::RectangleShape slab({40.f, 18.f});
        slab.setPosition({ax - 20.f, ay - 6.f});
        slab.setFillColor(sf::Color(122, 116, 134));
        slab.setOutlineColor(edge);
        slab.setOutlineThickness(2.f);
        target.draw(slab);
        sf::RectangleShape step({48.f, 6.f});
        step.setPosition({ax - 24.f, ay + 12.f});
        step.setFillColor(sf::Color(86, 82, 96));
        target.draw(step);
        sf::RectangleShape candle({5.f, 11.f});
        candle.setPosition({ax - 2.5f, ay - 17.f});
        candle.setFillColor(sf::Color(232, 222, 190));
        target.draw(candle);
        sf::RectangleShape flame({7.f, 9.f});
        flame.setPosition({ax - 3.5f, ay - 27.f});
        flame.setFillColor(sf::Color(250, 188, 74, 235));
        target.draw(flame);
        if (vigilNear_ && uiFontOk_) {
            const std::string hint =
                lang_ == Lang::ZH
                    ? std::string("E 守夜祈祷 · -") + std::to_string(cost) +
                          " 饥饿/-" + std::to_string(cost) + " 口渴 → +" +
                          std::to_string(gain) + " 生命"
                    : std::string("E: vigil · -") + std::to_string(cost) +
                          " hunger/-" + std::to_string(cost) + " thirst → +" +
                          std::to_string(gain) + " HP";
            CachedText ct = cachedText(uiFont_, hint, 14);
            ct.text.setFillColor(sf::Color(242, 214, 132, 235));
            // The side-altar plan puts the station near the left wall, so
            // clamp the centred label inside the room instead of clipping it.
            const float hw = ct.bounds.size.x;
            const float tx =
                std::clamp(ax - hw * 0.5f - ct.bounds.position.x, 16.f,
                           INTERIOR_PX - hw - 16.f);
            // BELOW the altar: the top of the room is where the HUD and the
            // entry toast live, and the altar sits high in every plan. The
            // floor below it is open in all three layouts.
            const float ty = ay + 78.f;
            // A dark backing keeps the rate readable over pew walls and at
            // night, where the chapel is the darkest room in the game.
            sf::RectangleShape bg({hw + 12.f, ct.bounds.size.y + 6.f});
            bg.setPosition({tx - 6.f, ty - 3.f});
            bg.setFillColor(sf::Color(10, 12, 16, 190));
            target.draw(bg);
            placeText(ct, tx, ty);
            target.draw(ct.text);
        }
    }

    // The clinic triage cot is the clinic's second verb (see treatBleeding):
    // a low treatment bed with a red cross. It is furniture, not stock, so
    // every condition keeps it. The hint prints whether there is a wound to
    // close and the exact meter price; a refusal costs nothing.
    float cx = 0.f, cy = 0.f;
    if (buildingClinicTriageSpot(kind, layout, cx, cy)) {
        const bool bleeding = survival_.bleedStacks > 0;
        const sf::Color edge = triageNear_ ? sf::Color(150, 236, 214, 235)
                                           : sf::Color(44, 58, 58, 230);
        sf::RectangleShape frame({48.f, 20.f});
        frame.setPosition({cx - 24.f, cy - 8.f});
        frame.setFillColor(sf::Color(64, 76, 78));
        frame.setOutlineColor(edge);
        frame.setOutlineThickness(2.f);
        target.draw(frame);
        sf::RectangleShape mattress({40.f, 12.f});
        mattress.setPosition({cx - 20.f, cy - 6.f});
        mattress.setFillColor(sf::Color(206, 222, 218));
        target.draw(mattress);
        sf::RectangleShape pillow({10.f, 8.f});
        pillow.setPosition({cx - 17.f, cy - 4.f});
        pillow.setFillColor(sf::Color(238, 242, 238));
        target.draw(pillow);
        // Red cross on the foot of the cot: the room's medical marker.
        sf::RectangleShape crossV({4.f, 12.f});
        crossV.setPosition({cx + 8.f, cy - 5.f});
        crossV.setFillColor(sf::Color(198, 54, 48));
        target.draw(crossV);
        sf::RectangleShape crossH({12.f, 4.f});
        crossH.setPosition({cx + 4.f, cy - 1.f});
        crossH.setFillColor(sf::Color(198, 54, 48));
        target.draw(crossH);
        if (triageNear_ && uiFontOk_) {
            const int costH = static_cast<int>(TRIAGE_HUNGER_COST);
            const int costT = static_cast<int>(TRIAGE_THIRST_COST);
            const int heal = static_cast<int>(TRIAGE_HEAL);
            const std::string hint =
                bleeding
                    ? (lang_ == Lang::ZH
                           ? std::string("E 处理伤口 · -") +
                                 std::to_string(costH) + " 饥饿/-" +
                                 std::to_string(costT) + " 口渴 → 止血 +" +
                                 std::to_string(heal) + " 生命"
                           : std::string("E: treat wound · -") +
                                 std::to_string(costH) + " hunger/-" +
                                 std::to_string(costT) + " thirst → close +" +
                                 std::to_string(heal) + " HP")
                    : (lang_ == Lang::ZH
                           ? "E 处理伤口（当前没有流血）"
                           : "E: treat wound (no bleeding now)");
            CachedText ct = cachedText(uiFont_, hint, 14);
            ct.text.setFillColor(bleeding ? sf::Color(150, 236, 214, 235)
                                          : sf::Color(150, 170, 168, 220));
            const float hw = ct.bounds.size.x;
            const float tx =
                std::clamp(cx - hw * 0.5f - ct.bounds.position.x, 16.f,
                           INTERIOR_PX - hw - 16.f);
            placeText(ct, tx, cy + 34.f);
            target.draw(ct.text);
        }
    }
}
