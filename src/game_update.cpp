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

// ── Per-frame simulation: updateGame's ordered sub-steps ─────────────────────
// updateGame() (game.cpp) is ONLY the dispatch: autosave → clock → input →
// district/room alert → horde + airdrop guards → sprint+move → combat
// (BEFORE enemy AI) → survival → enemies + death check → pickup → HUD
// timers → camera. Each sub-step below
// holds the ORIGINAL block verbatim — including the FIX/design comments
// that explain WHY the order matters. Do not re-order the dispatch.

// Shorthand for the SFX hook call sites below (Audio::Sfx is a nested enum).
using Sfx = Audio::Sfx;

void Game::updateAutosave(float dt) {
    // ── Periodic autosave — FIRST statement, and the ONLY place
    //    autoSaveTimer_ advances. run() calls updateGame only while
    //    state_ == Game, so pause/menu/dead frames never tick or fire it
    //    (death's save-deletion below stays authoritative: on a death
    //    frame this block would run while the player is still alive —
    //    health reaches 0 later in this same frame — and the death branch
    //    then clears the whole store afterwards). Silent for the player
    //    (no toast); one stdout line for observability. ──
    autoSaveTimer_ += dt;
    if (autoSaveTimer_ >= autoSaveSec_) {
        autoSaveTimer_ = 0.f;
        const bool ok = writeNewSlot();
        std::cout << "[autosave] " << (ok ? "ok" : "FAILED") << std::endl;
        // ── Autosave badge: ONLY this periodic save raises it (the manual
        //    保存 entry has its own toast, the window-close checkpoint runs
        //    during teardown with no frame left to show, a failed write must
        //    not congratulate anyone). ──
        if (ok) {
            badgeTimer_ = BADGE_LIFE;
            std::printf("[ui] autosave badge (%.2fs)\n", BADGE_LIFE);
        }
    }
}

void Game::updateClock(float dt) {
    // ── Day / night clock: the ONE place time advances — only run() calls
    //    updateGame, and only while state_ == Game, so pause/menu/death
    //    frames freeze the clock, the day counter and the dusk-hint latch
    //    below alike (a load restores all three from the save). ──
    timeOfDay_ += dt / MC_DAY_CYCLE_SEC;
    while (timeOfDay_ >= 1.f) {
        timeOfDay_ -= 1.f;
        ++days_;
        nightWarned_ = false; // midnight opens a NEW night → hint re-arms
        // ── Midnight horde: armed HERE because this wrap is the ONLY place
        //    days_ changes. updateHorde() spends the flag later this frame;
        //    the spawn itself is refused (with a toast) in Safe districts
        //    and interiors, so the telegraph at dusk is actionable advice,
        //    not a warning card. ──
        if (isHordeNight(days_))
            hordePending_ = true;
    }

    // ── Dusk hint (MC_DUSK_WARN_T..MC_DUSK_WARN_END_T = 20:30..21:00, the
    //    ramp's leading edge to its end): a light bilingual toast in the
    //    existing toast lane beside the HUD clock, ONCE per night.
    //    State + window, not a bare edge:
    //      • the LATCH is serialized (save v3 `warn`): a load at 20:40 with
    //        nightWarned_ still false can't re-pop the hint the player read
    //        before saving — the repeat the spec forbids;
    //      • the END bound kills the honest failure mode: past 21:00
    //        "夜幕将至" would be false (it IS night), so a load at 22:00 — or
    //        a v1/v2 upgrade whose clock already sits deep in the night —
    //        stays silent, and the hint can never render outside its window.
    //        The window is 30 game minutes = 10 real seconds, so the 2.5 s
    //        toast always fits inside it even if triggered on the last frame;
    //    the midnight wrap above re-arms the latch, so each night warns
    //    exactly once, inside the window. ──
    if (!nightWarned_ && timeOfDay_ >= MC_DUSK_WARN_T &&
        timeOfDay_ < MC_DUSK_WARN_END_T) {
        nightWarned_ = true;
        // Horde night is telegraphed with the SAME once-per-night latch, so
        // the player gets exactly one warning and it lands in the dusk lane
        // they already read. The advice is the counter-play: Safe districts
        // and interiors both refuse the spawn.
        if (isHordeNight(days_ + 1)) {
            toast_ = lang_ == Lang::ZH
                         ? "兽潮今晚午夜降临——回避难中心或躲进屋里！"
                         : "Horde at midnight — reach a Safe zone or get indoors!";
            toastTimer_ = HORDE_TOAST_SEC;
        } else {
            toast_ = lang_ == Lang::ZH ? "夜幕将至,建议撤回避难中心"
                                       : "Nightfall soon — head for shelter";
            toastTimer_ = DUSK_TOAST_SEC;
        }
    }

    // ── Daily airdrop (the crate lives 06:00 → 06:00): the swap belongs to
    //    the ONE place time advances, and it runs BEFORE the victory check
    //    so an ending run can never leave a dawn toast on screen — the
    //    victory card speaks for itself. ──
    syncAirdrop(true);

    // ── Victory: surviving WIN_DAYS nights ends the run WELL ──
    // Checked here because this function is the only writer of days_, so the
    // goal is evaluated exactly when the counter can cross it — no polling in
    // the update chain, no chance of missing the frame.
    //   • guarded on Game: a paused or already-ended run must not flip again,
    //     and APOC_NIGHT_TEST drives updateClock directly.
    //   • the win freezes the world exactly like death (run() calls updateGame
    //     only while state_ == Game), so the last frame is the one the player
    //     actually reached.
    if (state_ == GameState::Game && days_ >= WIN_DAYS) {
        state_ = GameState::Won;
        audio_.play(Sfx::Confirm, 1.f);
        toastTimer_ = 0.f; // the victory card speaks for itself
        std::printf("[win] survived %d days — Last Sanctuary reached\n", days_);
    }
}

// ── Daily airdrop ────────────────────────────────────────────────────────
// `want` is the day the crate on the ground belongs to: from 06:00 of day N
// until 06:00 of day N+1 (night included — yesterday's drop is still there
// when you leave shelter at dawn). It only ever steps forward AT dawn,
// because the midnight wrap bumps days_ while tod is still before 06:00, so
// `days_ - 1` is unchanged there. That single fact is why the announce below
// can fire exactly once per day with no extra latch: the forward step IS
// the dawn.
void Game::syncAirdrop(bool announce) {
    const int want = timeOfDay_ >= MC_DAY_START_T ? days_ : days_ - 1;
    if (want == airdropDay_)
        return; // every other frame of the day: no scan, no alloc, no toast

    // The toast fires only on a real FORWARD step — never on a spawn, a load
    // (both reset airdropDay_ to 0 first) or a clock a test rewound.
    const bool dawn = announce && airdropDay_ > 0 && want == airdropDay_ + 1;
    syncAirdropChest(chests_, want); // prune the old day's crate, fill today's
    airdropDay_ = want;
    if (dawn) {
        // Names the KEY, because the destination is invisible without it.
        toast_ = lang_ == Lang::ZH
                     ? "空投补给已落地 · 按 Tab 打开地图"
                     : "Airdrop landed — Tab for the map";
        toastTimer_ = AIRDROP_TOAST_SEC;
        const sf::Vector2f p = airdropPos(want);
        std::printf("[airdrop] day %d crate at (%.0f, %.0f)\n", want, p.x, p.y);
    }
}

// The HUD compass is live exactly while today's crate is a real errand:
// no crate yet (before the first dawn), no crate on the ground, or a crate
// you already emptied → nothing to point at. Looked up by POSITION, the same
// rule syncAirdrop uses to prune, so this cannot disagree with what the
// world actually holds.
bool Game::airdropHudVisible() const {
    if (airdropDay_ <= 0)
        return false; // day 1 before 06:00: nothing has dropped yet
    const sf::Vector2f p = airdropPos(airdropDay_);
    for (const Chest& c : chests_)
        if (c.x == p.x && c.y == p.y)
            return !c.empty(); // an emptied crate is not a destination
    return false;
}

// ── The airdrop's sentries ────────────────────────────────────────────────
// Guards are REVEALED, not simulated: the pack is posted on a frame where the
// player is standing outdoors in the crate's own room and the box still holds
// something. That is the room-entry alert's own rule — the world reacts when
// you arrive — and it is why nothing here runs from updateClock: a dawn swap
// must not touch the enemy list in a room nobody is watching (the night
// harness clears that list and counts it exactly), and guards that existed
// from 06:00 in every crate room of the run would be a fight the player
// never chose.
//
// Every gate is a fact about the WORLD, so there is no latch to desync: the
// spawn itself is idempotent (spawnAirdropGuards matches the day's exact ids,
// and a killed sentry stays a corpse carrying its own), the haven rule lives
// with the spawn, and an emptied box has nothing left to guard — no free fight
// after the loot, and no second pack for a crate you already cleared.
void Game::syncAirdropGuards() {
    if (airdropDay_ <= 0 || inBuilding_ >= 0)
        return; // no crate yet, or indoors (world rooms mean nothing there)
    const sf::Vector2f p = airdropPos(airdropDay_);
    const int pr =
        std::clamp(static_cast<int>(player_.y / ROOM_PX), 0, ROOMS_N - 1);
    const int pc =
        std::clamp(static_cast<int>(player_.x / ROOM_PX), 0, ROOMS_N - 1);
    const int cr = std::clamp(static_cast<int>(p.y / ROOM_PX), 0, ROOMS_N - 1);
    const int cc = std::clamp(static_cast<int>(p.x / ROOM_PX), 0, ROOMS_N - 1);
    if (pr != cr || pc != cc)
        return; // the crate is elsewhere: this room has nothing to reveal

    const Chest* crate = nullptr;
    for (const Chest& c : chests_)
        if (c.x == p.x && c.y == p.y) {
            crate = &c;
            break;
        }
    if (!crate || crate->empty())
        return; // nothing on the ground (or nothing left in it)

    const std::size_t before = enemies_.size();
    spawnAirdropGuards(enemies_, airdropDay_);
    if (enemies_.size() == before)
        return; // already posted — or a haven day, which posts nobody

    // Names the threat, in the lane the dawn announcement already uses. The
    // heavy bodies are the tell: they shrug off rattle and fire, so the
    // advice is distance and a real weapon, not a tool.
    toast_ = lang_ == Lang::ZH ? "空投有守卫 · 重家伙守着箱子"
                               : "Guards on the airdrop — the heavy ones";
    toastTimer_ = AIRDROP_TOAST_SEC;
    std::printf("[airdrop] day %d guards posted at (%.0f, %.0f)\n", airdropDay_,
                p.x, p.y);
}

bool Game::canRest() const {
    if (state_ != GameState::Game || uiMode_ != UiModal::None)
        return false; // a menu/modal owns the frame; R must not act behind it
    // Daytime has no night to skip. This is also the hint's gate: the key is
    // advertised only where it works.
    if (timeOfDay_ < MC_NIGHT_START_T && timeOfDay_ >= MC_DAY_START_T)
        return false;

    // Indoors, only the archetypes that actually have a bed: a home or a
    // clinic is a shelter in ANY district (the barricaded door is the point),
    // while shops, warehouses, workshops and chapels stay storage, not
    // bedrooms. The economics are unchanged — sleeping still pays both
    // meters and abandons the night's drops.
    if (inBuilding_ >= 0) {
        if (inBuilding_ >= static_cast<int>(buildings_.size()))
            return false;
        const int kind = buildings_[static_cast<std::size_t>(inBuilding_)].kind;
        return kind == BK_HOME || kind == BK_CLINIC;
    }

    return district(lastBlockR_, lastBlockC_).tag == DistrictTag::Safe;
}

void Game::restUntilDawn() {
    if (!canRest())
        return; // daytime / unsafe / no bed / modal: R is inert, no toast
    if (survival_.hunger.level < MC_SLEEP_FOOD_MIN ||
        survival_.thirst.level < MC_SLEEP_FOOD_MIN) {
        toast_ = lang_ == Lang::ZH
                     ? "太饿或太渴，睡不着（饥饿与口渴都要 ≥ 7）"
                     : "Too hungry or thirsty to sleep (need both >= 7)";
        toastTimer_ = 2.0f;
        audio_.play(Audio::Sfx::Fail, 1.f);
        return;
    }

    // How much of the cycle the night has left: 21:00..24:00 wraps through
    // midnight, 00:00..06:00 is a plain remainder to the dawn fraction.
    const float skipped = (timeOfDay_ >= MC_NIGHT_START_T)
                              ? (1.f - timeOfDay_) + MC_DAY_START_T
                              : MC_DAY_START_T - timeOfDay_;
    const float hours = skipped * 24.f;

    // ONE time writer: updateClock() advances days_ across midnight, re-arms
    // the dusk latch and evaluates the WIN_DAYS victory on this same call —
    // sleeping through the final midnight must win exactly like staying up.
    updateClock(skipped * MC_DAY_CYCLE_SEC);

    // The price: both meters pay for the hours that passed, and the shelter
    // heals slowly. addExhaustion keeps the MC saturation-first rule, so a
    // full buffer absorbs part of it.
    addExhaustion(survival_.hunger, hours * MC_SLEEP_EXHAUST_PER_HOUR);
    addExhaustion(survival_.thirst, hours * MC_SLEEP_EXHAUST_PER_HOUR);
    survival_.health = std::min(
        MC_HP_MAX, survival_.health + hours * MC_SLEEP_HEAL_PER_HOUR);

    if (state_ == GameState::Game) { // a sleep that won shows the win card
        toast_ = lang_ == Lang::ZH
                     ? "睡到天亮 · 第 " + std::to_string(days_) + " 天"
                     : "Slept until dawn · Day " + std::to_string(days_);
        toastTimer_ = 2.5f;
        audio_.play(Audio::Sfx::Confirm, 1.f);
    }
}

// ── Midnight horde ─────────────────────────────────────────────────────
// The one event in the arc that can kill a prepared player: at the midnight
// wrap of days 10/20/30/40 a pack plus one elite enters the ROOM the player
// stands in. It is denied — visibly, with a toast — in Safe districts and
// interiors, which is the whole strategic point of the dusk telegraph: the
// map's two "walls" are time and shelter, and the player chooses.
void Game::updateHorde() {
    if (!hordePending_)
        return;
    hordePending_ = false; // one-shot: a denied horde is denied, not queued

    if (inBuilding_ >= 0) {
        toast_ = lang_ == Lang::ZH
                     ? "兽潮在屋外徘徊——室内是安全的"
                     : "The horde circles outside — this building holds";
        toastTimer_ = HORDE_TOAST_SEC;
        std::printf("[horde] day %d denied: indoors\n", days_);
        return;
    }

    if (district(lastBlockR_, lastBlockC_).tag == DistrictTag::Safe) {
        toast_ = lang_ == Lang::ZH
                     ? "避难中心的灯火挡住了兽潮"
                     : "The shelter's lights turn the horde away";
        toastTimer_ = HORDE_TOAST_SEC;
        std::printf("[horde] day %d denied: safe district\n", days_);
        return;
    }

    spawnHorde(enemies_, player_.x, player_.y, days_);
    addShake(SHAKE_HORDE_MAG, SHAKE_HORDE_TIME); // the ground shudders
    toast_ = lang_ == Lang::ZH
                 ? "兽潮！第 " + std::to_string(days_) + " 天午夜"
                 : "HORDE! Midnight of day " + std::to_string(days_);
    toastTimer_ = HORDE_TOAST_SEC;
    audio_.play(Sfx::Horde, 1.f);
    std::printf("[horde] day %d spawned %d + elite (%zu in list)\n",
                days_, hordeCount(days_), enemies_.size());
}

std::tuple<int, int> Game::updateInput() {
    // ── Input (no diagonal: only one axis at a time) ──
    int dirR = 0, dirC = 0;
    // FIX: sf::Keyboard::isKeyPressed() polls the GLOBAL key state and keeps
    // returning true while our window is unfocused (SFML docs), so alt-tabbing
    // into a terminal and typing would still steer the character. Gate
    // movement input on window focus.
    if (window_.hasFocus() && !inputMuted_) {
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::W) ||
            sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Up))
            dirR = -1;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::S) ||
            sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Down))
            dirR += 1;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::A) ||
            sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Left))
            dirC = -1;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::D) ||
            sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Right))
            dirC += 1;
    }

    // Cancel opposing inputs: both axes → keep the most recently tracked axis.
    if (dirR != 0 && dirC != 0) {
        if (player_.lastDirR != 0 && player_.lastDirC == 0)
            dirC = 0; // continue vertical
        else
            dirR = 0; // default: horizontal wins
    }

    player_.moving = (dirR != 0 || dirC != 0);
    if (player_.moving) {
        player_.lastDirC = dirC;
        player_.lastDirR = dirR;
    }
    return {dirR, dirC};
}

std::tuple<int, int, bool> Game::updateDistrictAndRoom(float dt) {
    // Indoors the player's coordinates are the INTERIOR's screen, meaningless
    // in the world map: no district, no room-crossing banner, no room alerts.
    // The last district stays latched so walking back out resumes it.
    if (inBuilding_ >= 0) {
        const int rc = std::clamp(lastRoomC_, 0, ROOMS_N - 1);
        const int rr = std::clamp(lastRoomR_, 0, ROOMS_N - 1);
        return {rr, rc, false};
    }
    // ── District: resolve FIRST, from the position at frame start. The
    //    banner block used to run at the END of this function, so on the
    //    first frame after startRun() lastBlockR_/C_ were still -1 and
    //    district() clamped to (0,0) = 灰烬墓园 (Hazard!) even though the
    //    player spawns in Safe 避难中心 — first frame applied the wrong
    //    effects. Resolving up front also means a death-frame early-return
    //    can never skip it. ──
    const int rc = std::clamp(static_cast<int>(player_.x / ROOM_PX), 0, ROOMS_N - 1);
    const int rr = std::clamp(static_cast<int>(player_.y / ROOM_PX), 0, ROOMS_N - 1);
    const int bc = rc / 5, br = rr / 5;
    if (br != lastBlockR_ || bc != lastBlockC_) {
        lastBlockR_ = br;
        lastBlockC_ = bc;
        bannerTimer_ = BANNER_SHOW + BANNER_FADE;
    }
    bannerTimer_ = std::max(0.f, bannerTimer_ - dt);

    // ── Room-entry alert: the ONLY zombie-attraction event is the room
    //    index changing (crossing a door) — detected once per frame from
    //    the same frame-start position as the district banner above, and
    //    consumed by updateEnemies at its call site below. Standing or
    //    moving inside one room never sets this. ──
    const bool roomChanged = (rr != lastRoomR_ || rc != lastRoomC_);
    lastRoomR_ = rr;
    lastRoomC_ = rc;
    return {rr, rc, roomChanged};
}

std::tuple<sf::Vector2f, bool> Game::updateSprint(int dirR, int dirC, float dt) {
    // ── Sprint (MC 1:1): hold Ctrl while moving → ×1.3 speed, 0.1
    //    exhaustion per meter. Impossible at hunger ≤ 6 — the gate is
    //    re-checked every frame, so hunger hitting 6 mid-sprint drops
    //    you to walking speed, exactly like vanilla. ──
    const bool wantSprint =
        window_.hasFocus() &&
        (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::LControl) ||
         sf::Keyboard::isKeyPressed(sf::Keyboard::Key::RControl));
    const bool sprint = player_.moving && wantSprint && survival_.canSprint();
    const float speedFactor = sprint ? MC_SPRINT_FACTOR : 1.f;

    const sf::Vector2f before(player_.x, player_.y);
    // Solid world entities: chests and survivors block the player. The test
    // is skipped for an entity the player is ALREADY inside (a save loaded on
    // top of one, a chest placed late) so nobody can be wedged in place — the
    // rule is "you cannot walk INTO it", not "you cannot exist in it".
    const float phw = sprites_.halfWidth();
    const float pdh = sprites_.drawHeight();
    const auto blocked = [this, phw, pdh](float l, float t, float r, float b) {
        const float cl = player_.x - phw, cr = player_.x + phw;
        const float ct = player_.y, cb = player_.y + pdh;
        if (inBuilding_ >= 0)
            return interiorBlocked(l, t, r, b, cl, ct, cr, cb);
        return blockedByWorldEntities(chests_, npcs_, l, t, r, b, cl, ct, cr, cb) ||
               blockedByBuildings(buildings_, l, t, r, b, cl, ct, cr, cb);
    };
    // Indoors the room grid does not apply — the building has its own walls.
    updateMovement(player_, dirC, dirR, dt, phw, pdh, speedFactor, blocked,
                   inBuilding_ < 0);

    // The exit is the DOOR GAP, which is a hole in the perimeter: without a
    // clamp the player could walk straight out of the interior screen through
    // it. Leaving is E on the mat, never falling off the map.
    if (inBuilding_ >= 0) {
        player_.x = std::clamp(player_.x, WALL_THICK + phw,
                               INTERIOR_PX - WALL_THICK - phw);
        player_.y = std::clamp(player_.y, WALL_THICK,
                               INTERIOR_PX - WALL_THICK - pdh);
    }
    return {before, sprint};
}

void Game::updateCombat(float dt) {
    // ── Player melee: one swing per Space press, gated by PLAYER_ATTACK_CD.
    //    Runs BEFORE enemy AI so a killing blow lands before the victim
    //    gets a retaliatory bite in the same frame. ──
    attackCd_    = std::max(0.f, attackCd_ - dt);
    attackFlash_ = std::max(0.f, attackFlash_ - dt);
    hurtFlash_   = std::max(0.f, hurtFlash_ - dt);
    updateAttackFx(dt); // ages last swing's arc/burst/sparks; BEFORE the
                        // block below so a freshly spawned effect keeps its
                        // full life on the frame it is born
    // ── Step C — equipped weapon = the SELECTED hotbar slot when it holds a
    //    Weapon (the spec's "no separate equip UI: selecting it IS equipping
    //    it"); anything else swings empty-handed at the PLAYER_ATTACK_* 7 /
    //    110 px / 0.6 s defaults. Stats are read ONCE here so the cooldown,
    //    reach and damage can never disagree about which weapon is in hand.
    const ItemStack& hand =
        (inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS)
            ? inv_.slots[inv_.selected] : ItemStack{}; // empty-slot sentinel
    const bool armed = hand.count > 0 &&
        itemDef(hand.type).category == ItemCategory::Weapon;
    const ItemDef& wd = armed ? itemDef(hand.type)
                              : itemDef(ItemType::Bread); // unused when !armed
    if (attackNow_) {
        attackNow_ = false;
        if (attackCd_ <= 0.f) {
            attackCd_    = armed ? wd.cooldown  : PLAYER_ATTACK_CD;
            attackFlash_ = PLAYER_ATTACK_FLASH;
            audio_.play(Sfx::Swing, 1.f); // the swing always whooshes …
            // … and connects only if at least one enemy took the hit.
            // Snapshot the red flash BEFORE the swing: hitFlash is set by
            // nothing except playerAttack, so "was dark, is flashing now" is
            // an exact struck-set — except for an enemy saved mid-flash
            // (< ENEMY_HIT_FLASH after a load), which this excludes.
            fxFlashBefore_.assign(enemies_.size(), 0);
            for (std::size_t i = 0; i < enemies_.size(); ++i)
                fxFlashBefore_[i] = enemies_[i].hitFlash > 0.f ? 1u : 0u;
            spawnSlash(); // the arc belongs to the swing, hit or miss
            const int hits =
                playerAttack(enemies_, groundItems_, player_.x, player_.y,
                             player_.dir, sprites_.drawHeight(), darkness(),
                             armed ? wd.damage : PLAYER_ATTACK_DMG,
                             armed ? wd.range   : ATTACK_RANGE);
            if (hits > 0) {
                // One burst per struck zombie (bigger on a kill), at the
                // zombie's own centre — the connect is shown WHERE it landed.
                bool killed = false;
                for (std::size_t i = 0; i < enemies_.size(); ++i) {
                    const Enemy& e = enemies_[i];
                    if (fxFlashBefore_[i] || e.hitFlash <= 0.f)
                        continue;
                    spawnImpact(e.x, e.y + sprites_.drawHeight() * 0.5f,
                                !e.alive);
                    killed = killed || !e.alive;
                }
                // Killing blows get their own crunch; a plain connect keeps
                // the existing hit. Either way SOMETHING plays on a hit.
                audio_.play(killed ? Sfx::Kill : Sfx::Hit, 1.f);
                // Feel: freeze the sim for a blink and kick the camera. A
                // kill thumps harder than a graze; neither touches the sim.
                addHitStop(killed ? HIT_STOP_KILL : HIT_STOP_HIT);
                addShake(killed ? SHAKE_KILL_MAG : SHAKE_HIT_MAG,
                         killed ? SHAKE_KILL_TIME : SHAKE_HIT_TIME);
                // ── Step C durability: only CONNECTED swings pay (a whiff
                //    costs nothing), one point per enemy struck — and a
                //    break frees the slot this frame and says so. Materials/
                //    consumables in hand never reach here (armed gate). ──
                if (armed && inv_.consumeDurability(inv_.selected, hits)) {
                    audio_.play(Sfx::Fail, 1.f);
                    toast_ = lang_ == Lang::ZH ? "武器已损坏" : "Weapon broke!";
                    toastTimer_ = 1.6f;
                }
            }
        }
    }
}

void Game::updateSurvivalStep(float dt, const sf::Vector2f& before, bool sprint) {
    // ── Survival: MC exhaustion model — standing/walking cost NOTHING;
    //    only the meters actually sprinted this frame add exhaustion.
    //    Real displacement (not intended step): a wall-blocked player
    //    didn't actually move and must not pay for it. ──
    // ── District effects: hazard doubles sprint exhaustion; safe zones
    //    rest you back up. The heal is caller-gated (district check below),
    //    and safeTimer is cleared the moment you leave so a half-charged
    //    heal never banks across the border. ──
    float sprintMeters = 0.f;
    if (sprint) {
        const sf::Vector2f moved(player_.x - before.x, player_.y - before.y);
        sprintMeters = std::sqrt(moved.x * moved.x + moved.y * moved.y) * METERS_PER_PX;
        if (district(lastBlockR_, lastBlockC_).tag == DistrictTag::Hazard)
            sprintMeters *= HAZARD_EXHAUST_MULT;
    }
    updateSurvival(survival_, sprintMeters, dt);
}

// ── Place trap: the field verb for a Placeable ──────────────────────────
// E on a Placeable sets it at the player's centre and spends one from the
// stack. OUTDOORS ONLY: interiors are a separate coordinate space, so an
// interior drop would land at (≈400,400) of some unrelated world room — the
// refusal is a correctness gate, not a balance choice. An armed trap is a
// GroundItem like any other (it saves through the existing `gitem` line),
// but pickup ignores Placeables so it cannot be vacuumed back up.
bool Game::placeTrap() {
    if (inv_.selected < 0 || inv_.selected >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = inv_.slots[static_cast<std::size_t>(inv_.selected)];
    if (st.count <= 0 || !itemPlaceable(st.type))
        return false;
    if (inBuilding_ >= 0) {
        toast_ = lang_ == Lang::ZH ? "室内无法放置"
                                   : "Can't set that indoors";
        toastTimer_ = 1.4f;
        audio_.play(Sfx::Fail, 1.f);
        return true; // the keypress was an answer; nothing was spent
    }
    const float cx = player_.x;
    const float cy = player_.y + sprites_.drawHeight() * 0.5f;
    const ItemType what = st.type; // capture BEFORE the stack may clear
    // Fuel rides the standard `dur` field (v14+ gitem shape): the bear trap
    // is a one-shot with dur 0, the campfire starts full (CAMPFIRE_START_DUR).
    groundItems_.push_back({what, cx - ITEM_BOX * 0.5f,
                            cy - ITEM_BOX * 0.5f,
                            itemDef(what).durability});
    --st.count;
    if (st.count <= 0)
        st = ItemStack{}; // armed copy lives on the floor, slot is free
    toast_ = lang_ == Lang::ZH
                 ? (what == ItemType::Campfire ? "篝火已点燃（会烧完）"
                                               : "捕兽夹已布下（一次性）")
                 : (what == ItemType::Campfire ? "Campfire lit (burns down)"
                                               : "Trap armed (one use)");
    toastTimer_ = 1.4f;
    audio_.play(Sfx::Confirm, 1.f);
    return true;
}

// ── Shared landing for the field throws ────────────────────────────────────
// Both E-on-a-Throwable verbs need the same thing: a point ahead of the
// player, in the direction they FACE, that is free of walls, the world edge
// and building footprints — found by walking back from full range in 10 px
// steps, so something in the way stops the throw instead of being landed on
// — and never closer than `minRange` to the thrower. `minRange` is the piece
// each caller brings: the molotov passes MOLOTOV_PATCH_RADIUS + 40 so the
// burning circle can never touch your own box, the rattle passes
// RATTLE_MIN_RANGE so the noise lands far enough out that the bodies it
// draws cannot converge on top of you. False = every candidate from `range`
// down to `minRange` is blocked; the caller refuses and spends nothing.
bool Game::findThrowLanding(float range, float minRange, float& landX,
                            float& landY) {
    const sf::Vector2f f = facingVec(player_.dir);
    const float cx0 = player_.x;
    const float cy0 = player_.y + sprites_.drawHeight() * 0.5f;
    for (float d = range; d >= minRange; d -= 10.f) {
        const float px = cx0 + f.x * d;
        const float py = cy0 + f.y * d;
        if (isWallAt(px, py))
            continue; // wall, doorless border, or outside the world
        bool inB = false;
        for (const Building& b : buildings_)
            if (px >= b.x && px < b.x + BUILDING_W && py >= b.y &&
                py < b.y + BUILDING_H) {
                inB = true;
                break;
            }
        if (inB)
            continue;
        // Keep the point inside the world on ALL four sides: the molotov's
        // landing becomes a ground row whose TOP-LEFT corner (centre −
        // BOX/2) the save gate checks, so a landing near the edge would
        // otherwise write a file its own reader rejects.
        if (px < ITEM_BOX * 0.5f || py < ITEM_BOX * 0.5f ||
            px > WORLD_PX - ITEM_BOX * 0.5f || py > WORLD_PX - ITEM_BOX * 0.5f)
            continue;
        landX = px;
        landY = py;
        return true;
    }
    return false;
}

// ── Molotov: the field verb for a Throwable ─────────────────────────────
// E on a Molotov spends ONE the moment it lands (never recoverable, never
// re-thrown) and bursts a burning patch MOLOTOV_THROW_RANGE px ahead, in the
// direction you FACE. OUTDOORS ONLY — same correctness gate as placeTrap
// (interiors are a separate coordinate space). The landing point WALKS BACK
// toward you while it sits in a wall, the world edge or a building
// footprint — a bottle smashes against what it hits — and the throw is
// refused when no landing from full range down to the closest clear spot
// is free: every closer one would put the burning circle on your own feet
// (the +40 margin is findThrowLanding's `minRange` here, so the refusal only
// fires when you are backed against something).
// The patch is an ordinary GroundItem (type Molotov, remaining fuel in
// `dur`, the v14 gitem row — no new wire), pickup never targets it, and
// updateFirePatches burns it down to erasure.
bool Game::throwMolotov() {
    if (inv_.selected < 0 || inv_.selected >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = inv_.slots[static_cast<std::size_t>(inv_.selected)];
    if (st.count <= 0 || st.type != ItemType::Molotov)
        return false;
    if (inBuilding_ >= 0) {
        toast_ = lang_ == Lang::ZH ? "室内无法投掷"
                                   : "Can't throw that indoors";
        toastTimer_ = 1.4f;
        audio_.play(Sfx::Fail, 1.f);
        return true; // the keypress was an answer; nothing was spent
    }
    float landX = 0.f, landY = 0.f;
    if (!findThrowLanding(MOLOTOV_THROW_RANGE,
                          MOLOTOV_PATCH_RADIUS + 40.f, landX, landY)) {
        toast_ = lang_ == Lang::ZH ? "前面被挡住了"
                                   : "Something's in the way";
        toastTimer_ = 1.4f;
        audio_.play(Sfx::Fail, 1.f);
        return true; // refused: nothing was spent
    }
    const ItemType what = st.type; // capture BEFORE the stack may clear
    groundItems_.push_back({what, landX - ITEM_BOX * 0.5f,
                            landY - ITEM_BOX * 0.5f, MOLOTOV_START_DUR});
    --st.count;
    if (st.count <= 0)
        st = ItemStack{}; // the patch lives on the floor, slot is free
    toast_ = lang_ == Lang::ZH ? "燃烧瓶投出去了" : "Molotov away";
    toastTimer_ = 1.4f;
    audio_.play(Sfx::Confirm, 1.f);
    return true;
}

// ── Rattles: the field verb for a diversion ────────────────────────────────
// E on a Rattle spends ONE the moment it lands and RINGS at the landing
// point RATTLE_THROW_RANGE px ahead, in the direction you FACE — same
// outdoor-only gate and same walk-back landing as the molotov, but nothing
// is left on the floor: the effect is the ringing itself, stamped onto the
// bodies as runtime-only divert fields (no GroundItem, no `dur`, no save
// row — the same policy as stunTimer, so a load mid-ring frees everyone).
// REFUSED, nothing spent, unless at least one body in this room is BOTH
// already hunting you and light enough to fall for it: a quiet room has
// nobody to fool (the wake rule is still room-entry only) and a pack of
// heavies does not care (enemyFallsForRattle), so a throw that cannot work
// says why instead of eating the tool. The stamp itself goes on every
// alerted body in the room — a brute standing in the ringing pack keeps
// coming, which is exactly what enemyFallsForRattle decides at READ time
// inside updateEnemies.
bool Game::throwRattle() {
    if (inv_.selected < 0 || inv_.selected >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = inv_.slots[static_cast<std::size_t>(inv_.selected)];
    if (st.count <= 0 || st.type != ItemType::Rattle)
        return false;
    if (inBuilding_ >= 0) {
        toast_ = lang_ == Lang::ZH ? "室内无法投掷"
                                   : "Can't ring that indoors";
        toastTimer_ = 1.4f;
        audio_.play(Sfx::Fail, 1.f);
        return true; // the keypress was an answer; nothing was spent
    }
    // Same clamped room math as the alert and horde blocks: this ring only
    // reaches the room the thrower is standing in.
    const int myR =
        std::clamp(static_cast<int>(player_.y / ROOM_PX), 0, ROOMS_N - 1);
    const int myC =
        std::clamp(static_cast<int>(player_.x / ROOM_PX), 0, ROOMS_N - 1);
    const auto inMyRoom = [&](const Enemy& e) {
        return std::clamp(static_cast<int>(e.y / ROOM_PX), 0,
                          ROOMS_N - 1) == myR &&
               std::clamp(static_cast<int>(e.x / ROOM_PX), 0,
                          ROOMS_N - 1) == myC;
    };
    int alerted = 0, foolable = 0;
    for (const Enemy& e : enemies_) {
        if (!e.alive || !e.alerted || !inMyRoom(e))
            continue;
        ++alerted;
        if (enemyFallsForRattle(e.id))
            ++foolable;
    }
    if (alerted == 0 || foolable == 0) {
        // Two refusals, two reasons: "nobody is after you" (the wake rule
        // means you cannot pre-clear a quiet room with this) and "only
        // heavies are" (the partition rule, taught by the refusal itself).
        toast_ = alerted == 0
                     ? (lang_ == Lang::ZH ? "没有可引开的目标"
                                          : "Nothing to divert")
                     : (lang_ == Lang::ZH ? "重家伙不吃这一套"
                                          : "The heavy ones don't fall for it");
        toastTimer_ = 1.4f;
        audio_.play(Sfx::Fail, 1.f);
        return true; // refused: nothing was spent
    }
    float landX = 0.f, landY = 0.f;
    if (!findThrowLanding(RATTLE_THROW_RANGE, RATTLE_MIN_RANGE, landX,
                          landY)) {
        toast_ = lang_ == Lang::ZH ? "前面被挡住了"
                                   : "Something's in the way";
        toastTimer_ = 1.4f;
        audio_.play(Sfx::Fail, 1.f);
        return true; // refused: nothing was spent
    }
    for (Enemy& e : enemies_) {
        if (!e.alive || !e.alerted || !inMyRoom(e))
            continue;
        e.divertTimer = RATTLE_DIVERT_SEC;
        e.divertX = landX;
        e.divertY = landY;
    }
    --st.count;
    if (st.count <= 0)
        st = ItemStack{}; // spent the moment it rings, slot is free
    toast_ = lang_ == Lang::ZH ? "响罐!感染者被声音引开了"
                               : "Rattle! They're drawn to the noise";
    toastTimer_ = 1.4f;
    audio_.play(Sfx::Confirm, 1.f);
    return true;
}

// ── Bear traps: snap, wound, pin, consume ───────────────────────────────
// A placed trap is an ordinary GroundItem (save `gitem` line), so the format
// needs no new row. Scanning is by INDEX, not iterator: spawnCorpseLoot may
// push drops into the same vector, and an index survives that reallocation
// while an iterator would not. One trap eats at most one body; the erase
// happens after the enemy loop so the trap reference stays valid while it
// acts.
void Game::updateTraps() {
    const float halfW = sprites_.halfWidth();
    const float drawH = sprites_.drawHeight();
    for (std::size_t i = 0; i < groundItems_.size();) {
        if (groundItems_[i].type != ItemType::BearTrap) {
            ++i;
            continue;
        }
        bool snapped = false;
        bool killed = false;
        for (Enemy& e : enemies_) {
            if (!e.alive || !trapSnaps(groundItems_[i], e, halfW, drawH))
                continue;
            snapped = true;
            if (e.hp <= 0.f) {
                e.alive = false;
                // Same rule as a swing kill: the corpse pays exactly what it
                // would have paid the player. Drops land in groundItems_ (the
                // same vector we are indexing), which is why the erase below
                // is index-based.
                spawnCorpseLoot(e, groundItems_, darkness(), drawH);
                killed = true;
            }
            break;
        }
        if (!snapped) {
            ++i;
            continue;
        }
        groundItems_.erase(
            groundItems_.begin() + static_cast<std::ptrdiff_t>(i));
        audio_.play(killed ? Sfx::Kill : Sfx::Hit, 1.f);
        toast_ = lang_ == Lang::ZH ? "捕兽夹咬住了感染者"
                                   : "The trap snapped shut";
        toastTimer_ = 1.2f;
    }
}

// ── Campfires: burn fuel past dusk ────────────────────────────────────
// The two-way half of the fire: standing IN its light is free, but the fire
// itself pays CAMPFIRE_BURN_TICK_SEC of fuel per point, all night, whether
// or not anyone is home — daylight is free (the SAME burnGate the torch
// uses, held hard-wired true: a fire is always "in hand" where it stands).
// Fuel lives on the ground row's `dur` (v14+ gitem line, save truth); a fire
// that reaches 0 is ERASED here — a fuel-bearing row with dur 0 would be
// rejected by the loader, so "burned out" must mean "gone", not "empty".
void Game::updateCampfireBurn(float dt) {
    if (!burnGate(darkness(), true))
        return; // daylight / dusk floor: free fuel, exactly like the torch
    campfireBurnCd_ += dt;
    bool burnedOut = false;
    while (campfireBurnCd_ >= CAMPFIRE_BURN_TICK_SEC) {
        campfireBurnCd_ -= CAMPFIRE_BURN_TICK_SEC; // keep the overshoot: no drift
        // Index scan: the erase below shifts later rows, so re-walk from 0
        // after every removal rather than trusting an iterator mid-tick.
        for (std::size_t i = 0; i < groundItems_.size();) {
            GroundItem& g = groundItems_[i];
            if (g.type != ItemType::Campfire || g.durability <= 0) {
                ++i;
                continue;
            }
            if (--g.durability > 0) {
                ++i;
                continue;
            }
            groundItems_.erase(
                groundItems_.begin() + static_cast<std::ptrdiff_t>(i));
            burnedOut = true;
        }
    }
    if (burnedOut) {
        toast_ = lang_ == Lang::ZH ? "篝火熄灭了" : "The campfire burned out";
        toastTimer_ = CAMPFIRE_OUT_TOAST_SEC;
    }
}

// ── Fire patches: burn fuel, burn bodies, die ───────────────────────────
// A molotov's burst is a GroundItem like any other (fuel in `dur`, v14
// row), but it lives OUTSIDE the torch's burnGate on purpose: a fire is a
// fire, day or night — the campfire's "daylight is free" economy does not
// apply to a patch you threw to kill something. Every CAMPFIRE_BURN_TICK_SEC
// it spends one fuel and deals MOLOTOV_DPS × tick to EVERY box inside the
// circle it is drawn as — zombies AND you, no mercy window, no Safe-district
// exemption (fire is not a zombie, and standing in your own patch is exactly
// as fatal as standing in anyone else's). Fuel 0 means ERASED — the same
// rule the campfire uses, because a dur-0 fuel row is unrepresentable.
//
// Runs BEFORE the AI (updateEnemiesStep calls it beside updateTraps): a body
// that walks in this frame burns before it can bite, and a lethal tick pays
// corpse loot through the same spawnCorpseLoot path the trap uses. Index
// scan, no held reference across the enemy loop: spawnCorpseLoot pushes
// into the SAME vector and may reallocate it.
void Game::updateFirePatches(float dt) {
    if (groundItems_.empty())
        return;
    fireBurnCd_ += dt;
    const float halfW = sprites_.halfWidth();
    const float drawH = sprites_.drawHeight();
    const float tickDmg = MOLOTOV_DPS * CAMPFIRE_BURN_TICK_SEC;
    while (fireBurnCd_ >= CAMPFIRE_BURN_TICK_SEC) {
        fireBurnCd_ -= CAMPFIRE_BURN_TICK_SEC; // keep the overshoot: no drift
        for (std::size_t i = 0; i < groundItems_.size();) {
            // The ONE burning-patch test: centre + radius come from
            // firePatchCircle (live molotov only), and the overlap is the
            // shared boxTouchesCircle. Damage, avoidance (updateEnemies) and
            // the drawn ring all read these, so the circle that burns is the
            // circle that scares the light bodies (rule 1). Centre first,
            // into locals: the enemy loop below may reallocate groundItems_.
            float cx, cy, rad;
            if (!firePatchCircle(groundItems_[i], cx, cy, rad)) {
                ++i;
                continue;
            }
            const auto burns = [&](float l, float t, float r, float b) {
                return boxTouchesCircle(l, t, r, b, cx, cy, rad);
            };
            for (Enemy& e : enemies_) {
                if (!e.alive ||
                    !burns(e.x - halfW, e.y, e.x + halfW, e.y + drawH))
                    continue;
                e.hp -= tickDmg;
                e.hitFlash = ENEMY_HIT_FLASH;
                if (e.hp <= 0.f) {
                    e.alive = false;
                    // Same rule as a swing/trap kill: the corpse pays what
                    // it would have paid. Drops land in groundItems_ (the
                    // vector we are indexing), which is why every access
                    // below re-indexes instead of holding a reference.
                    spawnCorpseLoot(e, groundItems_, darkness(), drawH);
                }
            }
            if (burns(player_.x - halfW, player_.y, player_.x + halfW,
                      player_.y + drawH)) {
                survival_.health = std::max(0.f, survival_.health - tickDmg);
                hurtFlash_       = PLAYER_HURT_FLASH;
                audio_.play(Sfx::Hurt, 1.f); // standing in fire must be noticed
                addShake(SHAKE_HURT_MAG, SHAKE_HURT_TIME);
            }
            if (--groundItems_[i].durability > 0) {
                ++i;
                continue;
            }
            groundItems_.erase(
                groundItems_.begin() + static_cast<std::ptrdiff_t>(i));
            // no ++i: the next row shifted into slot i (re-walk, never trust
            // an iterator across the erase — same pattern as updateTraps)
        }
    }
}

// ── Campfires: the light you don't carry ──────────────────────────────
// TRUE while a fuelled fire burns within CAMPFIRE_LIGHT_RADIUS of your box
// — the predicate the lantern pool reads to take the torch-sized radius
// WITHOUT the torch's price: the `lit` mark stays bound to a HELD torch
// alone (see the updateEnemies call below), so a fire beside you lights the
// world and tells the zombies nothing. Outdoor-only twice over: placement
// refuses interiors (placeTrap) and stepping inside a building leaves the
// fire behind — interiors are a separate coordinate space, so an overlap
// there would be a phantom light.
bool Game::litByCampfire() const {
    if (inBuilding_ >= 0)
        return false;
    const float halfW = sprites_.halfWidth();
    const float drawH = sprites_.drawHeight();
    const float pl = player_.x - halfW, pr = player_.x + halfW;
    const float pt = player_.y, pb = player_.y + drawH;
    for (const GroundItem& g : groundItems_) {
        if (g.type != ItemType::Campfire || g.durability <= 0)
            continue; // burned out (or erased): no light
        const float cl = g.x, cr = g.x + ITEM_BOX;
        const float ct = g.y, cb = g.y + ITEM_BOX;
        // Gap between the two boxes on each axis (0 when they overlap):
        // circle-to-box distance, so "within the radius" hugs the flame
        // instead of rewarding a centre point the player can stand on.
        const float gx = std::max(0.f, std::max(cl - pr, pl - cr));
        const float gy = std::max(0.f, std::max(ct - pb, pt - cb));
        if (gx * gx + gy * gy <=
            CAMPFIRE_LIGHT_RADIUS * CAMPFIRE_LIGHT_RADIUS)
            return true;
    }
    return false;
}

bool Game::updateEnemiesStep(float dt, bool roomChanged, int rr, int rc) {
    // Interiors are their own map: the district's zombies stay outside (they
    // have no interior to path through, and a horde phasing through a wall
    // would be worse than no threat at all).
    if (inBuilding_ >= 0)
        return true;
    // Traps resolve BEFORE the AI: a body that walks onto a trap this frame
    // is pinned before it can chase or bite, and a lethal snap removes it
    // from the update entirely. Placement is outdoor-only (see placeTrap),
    // so a trap can never exist on the interior map.
    updateTraps();
    // Fire patches resolve beside the traps, BEFORE the AI: a body standing
    // in the burst this frame burns before it can bite (and the player's
    // own step in the fire resolves in the same place — the death check
    // below still sees it).
    updateFirePatches(dt);
    // Rebuild the live-patch list for the AI: groundItems_ filtered through
    // firePatchCircle (a burning molotov with fuel left, nothing else).
    // updateEnemies reads it so fire-shy bodies refuse to step into what
    // actually burns; it is a scratch list rebuilt every frame and never
    // serialized (it is derived from groundItems_).
    firePatches_.clear();
    for (const GroundItem& g : groundItems_) {
        float cx, cy, rad;
        if (firePatchCircle(g, cx, cy, rad))
            firePatches_.push_back(g);
    }
    // ── Enemy AI: alert/chase/wander/attack (Safe-district players are
    //    immune — updateEnemies itself enforces that and the haven no-entry
    //    rule). Damage feeds survival_ BEFORE the death check below. ──
    //
    // FIX: this call used to stop at `rc`, so `night` silently took its old
    // 0.f default — the night speed buff and the shortened first-hit mercy
    // were DEAD in the shipped game. Every harness passed `night` explicitly,
    // which is why eleven green gates never noticed. The defaults are gone
    // now, so forgetting either argument is a compile error rather than a
    // quiet behaviour change.
    // The lantern predicate is read HERE, not inlined: burnGate is the same
    // one the fuel bar and the light pool use, so "lit" in the sim and "lit"
    // on screen are one fact. Cost is scoped to night by litMul inside.
    // A campfire deliberately does NOT join this predicate: light you leave
    // standing on the ground is not a signal you carry (see litByCampfire),
    // so only a HELD torch ever marks you to the horde.
    const float enemyDmg = updateEnemies(enemies_, player_.x, player_.y,
                                          sprites_.halfWidth(),
                                          sprites_.drawHeight(), dt,
                                          roomChanged, rr, rc,
                                          darkness(), nightDangerMul(days_),
                                          burnGate(darkness(), torchHeld(inv_)),
                                          firePatches_);
    if (enemyDmg > 0.f) {
        survival_.health = std::max(0.f, survival_.health - enemyDmg);
        hurtFlash_ = PLAYER_HURT_FLASH;
        audio_.play(Sfx::Hurt, 1.f); // the player must always notice a bite
        addShake(SHAKE_HURT_MAG, SHAKE_HURT_TIME); // the world jolts
    }
    // A heavy bite leaves a wound. The enemy step only MARKS the bodies that
    // actually connected (bitThisFrame); bleedStacksFromBites is the single
    // rule that turns those marks into Survival input, so a brute's orange
    // body and the HUD's blood tag can never disagree.
    addBleed(survival_, bleedStacksFromBites(enemies_));

    if (district(lastBlockR_, lastBlockC_).tag == DistrictTag::Safe)
        // darkness() goes in explicitly: the night speed-up of the rest timer
        // was dead for exactly as long as this argument was omitted behind a
        // defaulted parameter (same failure mode as updateEnemies' old night
        // default). The parameter has no default now, so it cannot regress.
        applySafeHeal(survival_, dt, darkness());
    else
        survival_.safeTimer = 0.f; // left the safe zone: bank nothing
    if (survival_.dead()) {
        state_ = GameState::Dead;
        audio_.play(Sfx::Death, 1.f); // last sound of the run
        // Rolling-store semantics of the old single-slot delete: a dead run
        // is not continuable, so EVERY slot (and screenshot) goes now — the
        // next run's spawn checkpoint starts from an empty store, and there
        // is no stale-save flag to maintain.
        clearAllSaves();
        toastTimer_ = 0.f; // toast only ticks in updateGame — drop it so it can't freeze over the death overlay
        player_.frame = Frame::Idle; // freeze on a calm pose, not mid-step
        return false; // no camera/banner work on the death frame
    }
    return true;
}

void Game::updatePickup() {
    // ── Pickup target: first ground item under the player, recomputed
    //    EVERY frame (the highlight must follow the player instantly, and
    //    stored indexes go stale the moment an item is erased). ──
    pickupIdx_ = groundPickupIndex(groundItems_, player_.x, player_.y,
                                   sprites_.halfWidth(), sprites_.drawHeight());

    // ── Pickup: hold E, OR just walk over it — 走动自动拾取 is a setting
    //    (ON by default, the behaviour the run has always had). The swallow
    //    window below is shared by both paths, so auto-pickup cannot vacuum
    //    a pile in one frame any more than a held E can: one grab every
    //    ~8 frames while something is underfoot; per grab EVERY item under
    //    the player is taken (stack merging handles the space).
    //    Screenshot runs stay read-only either way (inputMuted_ gates BOTH
    //    paths — an APOC_SHOTS capture must not change the world it is
    //    comparing). ──
    const bool useHeld =
        (opts_.autoPickup && !inputMuted_) ||
        (!inputMuted_ && // APOC_SHOTS runs are read-only for the player
         window_.hasFocus() && sf::Keyboard::isKeyPressed(sf::Keyboard::Key::E));
    if (!useHeld) {
        pickupTimer_ = 0; // released → immediately eligible again
    } else if (pickupTimer_ > 0) {
        --pickupTimer_;
    } else if (pickupIdx_ >= 0) {
        int taken = 0;
        const ItemType firstType = groundItems_[pickupIdx_].type;
        // Reverse scan while erasing: indexes above the erased one shift,
        // reverse order keeps every remaining index valid as we go.
        for (int i = static_cast<int>(groundItems_.size()) - 1; i >= 0; --i)
            if (!itemPlaceable(groundItems_[i].type) &&
                !itemThrowable(groundItems_[i].type) &&
                pickupOverlap(player_.x, player_.y, sprites_.halfWidth(),
                              sprites_.drawHeight(), groundItems_[i])) {
                if (inv_.add(groundItems_[i].type,
                             groundItems_[i].durability)) {
                    groundItems_.erase(groundItems_.begin() + i);
                    ++taken;
                }
            }
        pickupIdx_ = -1; // indexes shifted by the erases above
        if (taken > 0) {
            audio_.play(Sfx::Pickup, 1.f); // item actually entered the hotbar
            const ItemDef& d = itemDef(firstType);
            const char* nm = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
            if (taken == 1) {
                toast_ = lang_ == Lang::ZH ? std::string("拾取 ") + nm
                                           : std::string("Picked up ") + nm;
            } else {
                char buf[64];
                std::snprintf(buf, sizeof buf,
                              lang_ == Lang::ZH ? "拾取 %d 件" : "Picked up %d items",
                              taken);
                toast_ = buf;
            }
            toastTimer_ = 1.6f;
            pickupTimer_ = 8; // swallow ~8 frames before the next grab
        } else {
            // Something overlapped (we're inside pickupIdx_ >= 0) but no
            // add succeeded → the only possible reason is a full hotbar.
            toast_ = lang_ == Lang::ZH ? "背包已满" : "Inventory full";
            toastTimer_ = 1.2f;
            pickupTimer_ = 24; // don't spam the warning every frame
        }
    }
}

// ── NPC talk target: first NPC under the player, recomputed EVERY frame ──
void Game::updateNPCTalk() {
    if (inBuilding_ >= 0) {
        talkNpcIdx_ = -1; // the survivors stayed outside
        return;
    }
    talkNpcIdx_ = -1;
    for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
        if (pickupOverlap(player_.x, player_.y, sprites_.halfWidth(),
                          sprites_.drawHeight(), npcs_[i])) {
            talkNpcIdx_ = i;
            break;
        }
}

// ── Guard patrol: the "I walk the perimeter every day" promise, paid ─────
// Only guards move — no other survivor's line claims a patrol — and the
// spot is npcPatrolPos(home, patrolT), a pure function of the lane phase.
// The phase is the CLOCK's (synced on first sight, so a spawn or a load
// resumes exactly where the saved timeOfDay_ says), except while you stand
// on him: that overlap — the same pickupOverlap() the talk target reads —
// freezes the phase, so he holds still under your feet (the hint cannot
// flicker) and never walks through you. He resumes where he froze, which
// means walking back onto the lane, not teleporting to it.
void Game::updateNPCPatrol(float dt) {
    const bool here = inBuilding_ < 0; // indoors is another coordinate space
    for (int i = 0; i < static_cast<int>(npcs_.size()); ++i) {
        NPC& n = npcs_[static_cast<std::size_t>(i)];
        if (n.id != NPC_GUARD)
            continue; // traders/medics/librarians/settlers stand fast
        if (n.patrolT < 0.f)
            n.patrolT = timeOfDay_; // fresh body: sync to the clock once
        const bool held =
            here && pickupOverlap(player_.x, player_.y, sprites_.halfWidth(),
                                  sprites_.drawHeight(), n);
        if (!held) {
            n.patrolT += dt / MC_DAY_CYCLE_SEC;
            while (n.patrolT >= 1.f)
                n.patrolT -= 1.f;
        }
        const sf::Vector2f spot = npcPatrolPos(n, n.patrolT);
        n.x = spot.x;
        n.y = spot.y;
    }
}

// ── Chest target: first container under the player, recomputed every frame ──
void Game::updateChestTarget() {
    chestIdx_ = -1;
    const std::vector<Chest>& list = activeChests();
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        const Chest& c = list[static_cast<std::size_t>(i)];
        // Same reach square as loot/NPCs (see pickupOverlap), expressed on
        // the chest's own box so all three interactions feel identical.
        const float l = player_.x - sprites_.halfWidth();
        const float r = player_.x + sprites_.halfWidth();
        const float t = player_.y;
        const float b = player_.y + sprites_.drawHeight();
        const float cl = c.x - ITEM_PICKUP_TOL, ct = c.y - ITEM_PICKUP_TOL;
        const float cr = c.x + ITEM_BOX + ITEM_PICKUP_TOL;
        const float cb = c.y + ITEM_BOX + ITEM_PICKUP_TOL;
        if (l < cr && r > cl && t < cb && b > ct) {
            chestIdx_ = i;
            break;
        }
    }
}

// ── Task 4/5: torch fuel ───────────────────────────────────────────────────
// One dur point per TORCH_BURN_TICK_SEC, gated by items.cpp's PURE
// burnGate(darkness, held) — "night (strictly past the floor) AND the
// SELECTED slot holds a torch": an unselected torch in the bag is dormant
// (held = burning), daylight never costs fuel. The predicate itself is what
// APOC_TORCH_TEST asserts (all four quadrants, edge-exact) — THIS member
// stays out of the harness on purpose: its wall-dt accumulation would flake
// fixed-window checks, so burnDur() carries the protocol asserts instead
// (the gate no longer needs a skip: calling it is one pure function).
// The burn shows only in the hotbar strip/toasts; the lantern radius does
// its own darkness() lerp every frame — this feeds NO renderer state.
// Fuel lives on the STACK (`dur`, save v7): this block only spends it.
void Game::updateTorchBurn(float dt) {
    if (!burnGate(darkness(), torchHeld(inv_)))
        return; // pure gate: daylight / unselected → free fuel
    torchBurnCd_ += dt; // the ONLY burn accumulator (one Cd_, no ghost
                        // timer — see game.hpp's note)
    while (torchBurnCd_ >= TORCH_BURN_TICK_SEC) {
        torchBurnCd_ -= TORCH_BURN_TICK_SEC; // keep the overshoot: no drift
        burnDur(inv_, inv_.selected, lang_, audio_, toast_, toastTimer_);
    }
}

// Spend ONE dur point on `slot`'s torch and run the empty-stack protocol
// (free function next to its fuel so the harness APOC_TORCH_TEST calls it
// directly). Fuel lives on the FRONT member of the stack — an unselected
// torch in the bag is dormant, only the selected one burns. Non-torch slot
// or daylight... callers gate; here: no-op returning false.
//   part 1  count>1 → dur −1, front's fuel spent;
//   part 2  front hits 0 → pop it (count−1) and the NEW front starts fresh
//           (TORCH_START_DUR) — a fresh stick per stick, never fuelless;
//   part 3  last stick (count==1) gone → slot EMPTY + the burn-out toast.
bool burnDur(Inventory& inv, int slot, Lang lang, Audio& audio,
             std::string& toast, float& toastTimer) {
    if (slot < 0 || slot >= HOTBAR_SLOTS)
        return false;
    ItemStack& st = inv.slots[slot];
    if (st.count <= 0 || st.type != ItemType::Torch)
        return false;
    // A zero-fuel FRONT stick is already spent (a file/manipulation edge can
    // produce one). Treat it with the same pop protocol instead of refusing:
    // refusing left the slot in a state that BURNED FOREVER — count > 0 and
    // dur 0 reads as "torch held", so the lantern stayed lit while burnDur
    // never consumed anything. One spent stick, then a fresh one (or the
    // burn-out), exactly like a stick that reached 0 by burning.
    if (st.durability > 0 && --st.durability > 0) {
        // Task 5 low-fuel ping: fires EXACTLY on the crossing (dur == the
        // threshold), so once per stick by construction — no latch state,
        // nothing to serialize; a stack pings one stick at a time. Same
        // voice & lifetime as the burn-out line (they share the single
        // toast lane and the same 2 s — the burn-out always comes later
        // in a sequence and overwrites it, which is the correct order).
        if (st.durability == TORCH_LOW_FUEL_WARN) {
            audio.play(Audio::Sfx::Fail, 1.f); // quiet attention cue
            toast = lang == Lang::ZH ? "火把燃料不足" : "Torch fuel low";
            toastTimer = TORCH_BURN_TOAST_SEC;
        }
        return false; // front stick still has fuel
    }
    --st.count;
    if (st.count > 0) {
        st.durability = TORCH_START_DUR; // fresh stick takes over the burn
        return false;
    }
    st = ItemStack{}; // last stick gone → slot frees (recomputed by pickup)
    audio.play(Audio::Sfx::Fail, 1.f);
    toast = lang == Lang::ZH ? "火把烧尽了" : "The torch burned out";
    toastTimer = TORCH_BURN_TOAST_SEC;
    return true;
}

void Game::updateHudTimers(float dt) {
    if (toastTimer_ > 0.f)
        toastTimer_ = std::max(0.f, toastTimer_ - dt);

    // Autosave badge lifetime rides with the other HUD timers: it freezes
    // while paused (like the toast and the district banner) and resumes in
    // Game. drawAutosaveBadge() only reads it.
    if (badgeTimer_ > 0.f)
        badgeTimer_ = std::max(0.f, badgeTimer_ - dt);

    // The ambience bed follows the light, every frame: darkness() is 0 only
    // in full daylight, >0 across the dusk ramp, the night and the dawn
    // ramp — the same "half-ramp and darker" threshold the web build uses,
    // and the reason the world's sound and the screen's dim agree. Cheap to
    // call every frame: Audio::ambience() is a no-op for the bed already
    // playing (the caller may drive it per frame by contract).
    audio_.ambience(darkness() > 0.f ? Audio::Amb::Night : Audio::Amb::Day);
}

void Game::addShake(float magnitude, float seconds) {
    // 屏幕震动 off (settings): the camera never jolts — gated HERE, at the
    // single entry point every shake funnels through, so a toggle cannot
    // leave half the shakes in (the horde rumble and the hurt jolt both die
    // with the rest). Nothing downstream reads a shake that never started.
    if (!opts_.shake)
        return;
    // Stronger requests win; a weaker one never cancels a big hit. The phase
    // keeps running only while a shake is live, so no shake means no offset.
    if (magnitude <= 0.f || seconds <= 0.f)
        return;
    if (magnitude * seconds >= shakeMag_ * shakeTime_) {
        shakeMag_ = magnitude;
        shakeDur_ = seconds;
        shakeTime_ = seconds;
    }
}

void Game::addHitStop(float seconds) {
    hitStop_ = std::max(hitStop_, seconds);
}

void Game::updateCamera(float dt) {
    // ── Camera ──
    // Shake is a RENDER offset, not camera state: remove last frame's offset
    // first, then lerp the clean camera, then add the new offset. Without the
    // subtraction the shake would feed its own lerp and drift the view.
    camera_.cx -= shakeOffX_;
    camera_.cy -= shakeOffY_;
    shakeOffX_ = 0.f;
    shakeOffY_ = 0.f;

    // Indoors the "room" IS the interior: point straight at its centre instead
    // of snapping to the world's room grid.
    if (inBuilding_ >= 0) {
        camera_.tx = INTERIOR_PX * 0.5f;
        camera_.ty = INTERIOR_PX * 0.5f;
    } else {
        updateCameraTarget(camera_, player_);
    }
    const float lerp = std::min(1.f, dt * 8.f);
    camera_.cx += (camera_.tx - camera_.cx) * lerp;
    camera_.cy += (camera_.ty - camera_.cy) * lerp;

    if (shakeTime_ > 0.f) {
        shakeTime_ = std::max(0.f, shakeTime_ - dt);
        const float falloff = shakeDur_ > 0.f ? shakeTime_ / shakeDur_ : 0.f;
        const float amp = shakeMag_ * falloff;
        shakePhase_ += dt * 47.f; // deterministic (no RNG in the render path)
        shakeOffX_ = std::sin(shakePhase_) * amp;
        shakeOffY_ = std::cos(shakePhase_ * 1.37f) * amp * 0.65f;
        camera_.cx += shakeOffX_;
        camera_.cy += shakeOffY_;
        if (shakeTime_ <= 0.f)
            shakeMag_ = shakeDur_ = 0.f;
    }

    updateAnimation(player_, dt);
    // ── Footstep: fire once per walk-cycle toggle flip, pitch-varied so
    //    consecutive steps don't sound machine-gun identical. ──
    if (player_.moving && player_.stepToggle != lastStepToggle_) {
        lastStepToggle_ = player_.stepToggle;
        audio_.play(Sfx::Step, 0.92f + (std::rand() % 16) / 100.f); // 0.92..1.07
    }
}
