// ── APOC_NIGHT_TEST harness (its own file: one harness, one file — keeps
// every *SelfTest near the ~600-line project ceiling) ─────────────────────
#include "game.hpp"

#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

// No burning patches: every pre-existing night gate exercises the baseline
// AI with nothing alight, so the fire-avoidance layer can never perturb a
// pinned number. The fire gate below builds its own list.
static const std::vector<GroundItem> kNoFire;

// ── APOC_NIGHT_TEST=1: the night gameplay couplings, asserted numerically ──
// Like collisionSelfTest this drives the FREE functions directly with an
// explicit `night` argument — the same darkness() values updateGame feeds —
// so noon (0), dusk (0.5) and midnight (1) are all exercised without running
// a single gameplay frame of the main loop (the window is the usual APOC_*
// construction, then closed; headless machines SKIP via main's exit 77).
// Expected numbers are DERIVED from config.hpp, never hardcoded, so
// retuning a multiplier can't silently rot the test:
//   1. speed   — night=0 moves EXACTLY the pre-night distance (the ×1.0 path
//                is asserted bit-identical), midnight × NIGHT_ENEMY_SPEED_MULT,
//                dusk the exact linear midpoint (the "no 21:00 cliff" claim);
//   2. alert   — a room entry at MIDNIGHT wakes exactly that room's zombie,
//                the neighbour room stays asleep (no cross-room wake —
//                spec item 2's "不被唤醒"), `alerted` never decays while the
//                player stays ("保持现状"), and an alerted chaser still stops
//                flush at its anchor room's threshold (room LOCK is
//                day-night invariant);
//   3. mercy   — first-contact delay ≈ ENEMY_FIRST_HIT_DELAY at noon,
//                × NIGHT_FIRST_HIT_MULT at midnight, interpolated at dusk —
//                while the repeat cadence after the first bite stays
//                ENEMY_ATTACK_CD at EVERY darkness (bitOnce's whole job);
//   4. heal    — Safe-zone rest ≈ SAFE_HEAL_INTERVAL at noon,
//                × NIGHT_SAFE_HEAL_MULT at midnight, midpoint at dusk.
// Timer bounds are ±1..2 frames (a 60 fps tick can only fire on a frame
// boundary) — the gaps between the three darknesses (0.35→0.175 s,
// 2.0→1.4 s) are far wider than that slack.
int Game::nightSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[night] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };
    const auto inRange = [](float got, float want) {
        // want ∈ [got − 2 frames, got + 2 frames] in seconds.
        return got >= want - 2.f / 60.f - 1e-4f &&
               got <= want + 2.f / 60.f + 1e-4f;
    };

    const float halfW = sprites_.halfWidth();
    const float drawH = sprites_.drawHeight();
    // Fixed scene, same room (0,0) as the collision harness: player at the
    // room centre (400,400) — the x=400 lane is proven wall-free there and
    // block (0,0) is Hazard (not Safe), so contact damage is real.
    constexpr float kPX = 400.f, kPY = 400.f;
    constexpr float kDt = 1.f / 60.f;
    constexpr int   kSteps = 45; // 0.75 s — no contact reached from y=100



    // ── 1. Chase speed over a clean lane (pure displacement) ──
    const auto stepFor = [&](float night, bool lit, float danger,
                             unsigned id) {
        std::vector<Enemy> foes(1);
        Enemy& e = foes[0];
        e.id = id;
        e.x = kPX;
        e.y = 100.f;
        e.hp = enemyMaxHp(id);
        e.alive = true;
        e.alerted = true;
        e.attackCd = ENEMY_FIRST_HIT_DELAY;
        e.rng = e.id | 1u;
        for (int i = 0; i < kSteps; ++i)
            updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                          /*roomChanged=*/false, 0, 0, night, danger, lit, kNoFire);
        return e.y - 100.f;
    };
    // The speed checks are about the BASELINE body, so find a shambler id
    // instead of assuming the old fixture id stayed one after the variant
    // table was added. The runner/brute comparisons below use their own ids.
    unsigned idSham = 0, idRun = 0, idBrute = 0;
    for (unsigned id = 1; id < 100000u && !(idSham && idRun && idBrute); ++id) {
        if (isEliteId(id))
            continue;
        switch (enemyVariant(id)) {
            case EnemyVariant::Shambler: if (!idSham)  idSham  = id; break;
            case EnemyVariant::Runner:   if (!idRun)   idRun   = id; break;
            case EnemyVariant::Brute:    if (!idBrute) idBrute = id; break;
        }
    }
    check(idSham && idRun && idBrute,
          "the id table reaches all three infected body types");
    // The bit-identical claim, asserted on the formula itself: at night=0
    // the multiplier collapses to exactly 1.0f (IEEE ×1.0 is a no-op), so
    // the day step is the pre-night expression bit for bit.
    check((ENEMY_SPEED * (1.f + 0.f * (NIGHT_ENEMY_SPEED_MULT - 1.f))) ==
              ENEMY_SPEED,
          "day formula: x1.0f path is bit-identical to pre-night step");
    const float dNoon = stepFor(0.f, false, 1.f, idSham);
    const float dMid  = stepFor(1.f, false, 1.f, idSham);
    const float dHalf = stepFor(0.5f, false, 1.f, idSham);
    const float base   = ENEMY_SPEED * kDt * kSteps; // ≈ displacement target
    const float kNight = NIGHT_ENEMY_SPEED_MULT;     // 1.3 at midnight
    const float kHalf  = 1.f + 0.5f * (kNight - 1.f); // dusk = midpoint
    check(inRange(dNoon, base),
          "noon: step == pre-night distance");
    check(inRange(dMid, base * kNight),
          "midnight: step x NIGHT_ENEMY_SPEED_MULT");
    check(inRange(dHalf, base * kHalf),
          "dusk: speed is the linear midpoint (no 21:00 cliff)");
    // SPEED vs speed (audit fix): the old left side was base·kNight — a
    // 0.75 s DISPLACEMENT compared against a per-second speed, which is true
    // for any sane multiplier and so proved nothing. Assert the real claim:
    // the midnight zombie's SPEED stays under the sprint's effective speed.
    // Checked at the WORST case the sim can build — night capped, day cap AND
    // the torch held — because that is the state that must not go unwinnable.
    check(ENEMY_SPEED * kNight <= MC_SPRINT_FACTOR * MOVE_SPEED,
          "night speed still below the player sprint (escape stays possible)");
    check(ENEMY_SPEED * kNight * DANGER_MAX * TORCH_NIGHT_SPEED_MULT <=
              MC_SPRINT_FACTOR * MOVE_SPEED,
          "lit + capped danger + midnight still below the sprint");

    // ── 1a. Body types: the id owns every stat, and the cap keeps the run
    //    winnable even for the fastest body at the worst night. ──
    {
        check(enemyMaxHp(idSham) == ENEMY_HP &&
                  enemyMaxHp(idRun) == ENEMY_HP * ENEMY_RUNNER_HP_MULT &&
                  enemyMaxHp(idBrute) == ENEMY_HP * ENEMY_BRUTE_HP_MULT,
              "each body type has its own max HP");
        check(enemySpeedMul(idSham) == 1.f &&
                  enemySpeedMul(idRun) == ENEMY_RUNNER_SPEED_MULT &&
                  enemySpeedMul(idBrute) == ENEMY_BRUTE_SPEED_MULT,
              "each body type has its own chase multiplier");
        check(enemyDamageMul(idSham) == 1.f && enemyDamageMul(idRun) == 1.f &&
                  enemyDamageMul(idBrute) == ENEMY_BRUTE_DAMAGE_MULT,
              "only the brute bites harder");
        check(enemyDrawScale(idSham) == 1.f &&
                  enemyDrawScale(idRun) == 1.f &&
                  enemyDrawScale(idBrute) == ENEMY_BRUTE_SCALE,
              "only the brute draws larger (the elite keeps its own scale)");
        // Wiring, not just the pure helper: one contact bite from each body
        // must actually deliver that body's damage.
        const auto firstBite = [&](unsigned id) {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = id;
            e.x = kPX;
            e.y = kPY - drawH + 10.f; // touching from frame 0
            e.hp = ENEMY_HP * 100.f;
            e.alive = true;
            e.alerted = true;
            e.attackCd = ENEMY_FIRST_HIT_DELAY;
            e.rng = e.id | 1u;
            for (int i = 0; i < 600; ++i) {
                const float dmg = updateEnemies(
                    foes, kPX, kPY, halfW, drawH, kDt,
                    /*roomChanged=*/false, 0, 0, 0.f, 1.f, false, kNoFire);
                if (dmg > 0.f)
                    return dmg;
            }
            return 0.f;
        };
        check(firstBite(idSham) == ENEMY_DAMAGE &&
                  firstBite(idRun) == ENEMY_DAMAGE &&
                  firstBite(idBrute) == ENEMY_DAMAGE * ENEMY_BRUTE_DAMAGE_MULT,
              "a brute's bite is 1.5x; the other two stay at ENEMY_DAMAGE");
        // The elite bit wins over the body roll, even when the roll would be
        // a runner or a brute: a horde boss must never inherit a variant.
        check(enemyMaxHp(ELITE_ID_BIT | idRun) ==
                      ENEMY_HP * HORDE_ELITE_HP_MULT &&
                  enemyDrawScale(ELITE_ID_BIT | idRun) == HORDE_ELITE_SCALE &&
                  enemySpeedMul(ELITE_ID_BIT | idRun) == 1.f,
              "the elite bit overrides the body type's stats and scale");

        const float dRun = stepFor(0.f, false, 1.f, idRun);
        const float dBrute = stepFor(0.f, false, 1.f, idBrute);
        check(inRange(dRun, base * ENEMY_RUNNER_SPEED_MULT) && dRun > dNoon,
              "runner covers more ground than a shambler by noon");
        check(inRange(dBrute, base * ENEMY_BRUTE_SPEED_MULT) && dBrute < dNoon,
              "brute covers less ground than a shambler by noon");
        // Worst case the sim can build: midnight + capped danger + lit torch.
        // The undiluted runner would be 1.15× the already-escalated chase,
        // so this pins that the clip is real and lands exactly on the cap.
        const float dWorstSham = stepFor(1.f, true, DANGER_MAX, idSham);
        const float dWorstRun  = stepFor(1.f, true, DANGER_MAX, idRun);
        check(inRange(dWorstSham,
                      ENEMY_SPEED * kNight * DANGER_MAX *
                          TORCH_NIGHT_SPEED_MULT * kDt * kSteps),
              "the shambler's worst case is below the cap (baseline intact)");
        check(inRange(dWorstRun, ENEMY_CHASE_SPEED_CAP * kDt * kSteps) &&
                  dWorstRun < dWorstSham * ENEMY_RUNNER_SPEED_MULT,
              "a worst-case runner is clipped to ENEMY_CHASE_SPEED_CAP");
        check(ENEMY_CHASE_SPEED_CAP < MC_SPRINT_FACTOR * MOVE_SPEED,
              "the chase cap itself stays under the player's sprint");
    }

    // ── 1c-bis. The campfire buys light WITHOUT the torch's mark ──
    //    `lit` is read at exactly one call site — the updateEnemies argument
    //    inside updateEnemiesStep — and the campfire deliberately does not
    //    join it: a fire STANDING on the ground widens the lantern pool
    //    (game_world_night) but must never hand the horde its night step.
    //    Drive the REAL member, not the free function, so the wiring itself
    //    is measured: the same lane twice, with a lit fire at the player's
    //    feet and without one. A mutation that folds campfire light into
    //    `lit` speeds the second lane by TORCH_NIGHT_SPEED_MULT and fails
    //    here; litByCampfire is asserted directly too, so a predicate that
    //    silently returns false can't hide that mutation from this test.
    {
        inBuilding_ = -1; // outdoors: placement is outdoor-only (placeTrap)
        const auto stepForReal = [&](bool withFire) {
            groundItems_.clear();
            player_.x = kPX; // the lane's fixed scene: the fire is placed
            player_.y = kPY; // where this helper's own coords say the player
            if (withFire)
                groundItems_.push_back(
                    {ItemType::Campfire, kPX - ITEM_BOX * 0.5f,
                     kPY + drawH * 0.5f - ITEM_BOX * 0.5f,
                     CAMPFIRE_START_DUR});
            check(withFire == litByCampfire(),
                  "litByCampfire: true with a fire at your feet, false without");
            timeOfDay_ = MC_NIGHT_START_T + 0.025f; // 21:36 — deep night
            lastBlockR_ = lastBlockC_ = -1; // district() clamps to (0,0):
                                            // Hazard, so no safe-heal skew
            state_ = GameState::Game;
            enemies_.clear();
            Enemy e;
            e.id = idSham;
            e.x = kPX;
            e.y = 100.f;
            e.hp = enemyMaxHp(idSham);
            e.alive = true;
            e.alerted = true;
            e.attackCd = 999.f; // no bite: this lane measures SPEED only
            e.rng = e.id | 1u;
            enemies_.push_back(e);
            const float hpBefore = survival_.health;
            const bool survived = updateEnemiesStep(kDt, false, 0, 0);
            const float moved = enemies_.empty() ? 0.f : enemies_[0].y - 100.f;
            check(survived && survival_.health == hpBefore,
                  "an out-of-reach shambler never lands a bite in the lane");
            groundItems_.clear();
            enemies_.clear();
            return moved;
        };
        const float noFire = stepForReal(false);
        const float litFire = stepForReal(true);
        check(inRange(litFire, noFire),
              "a lit campfire never marks you (the sim lane is unchanged)");
    }

    // ── 1a-bis. Gait and weight: the other half of a body's identity ──
    //    Every body now also OWNS an animation cadence and a knockback
    //    weight, both derived from the same id. The pure helpers are pinned
    //    first, then the WIRING: the walk cycle must actually flip frames at
    //    that cadence, and playerAttack must actually shove by that weight.
    {
        check(enemyGaitMul(idSham) == 1.f &&
                  enemyGaitMul(idRun) == ENEMY_RUNNER_GAIT_MULT &&
                  enemyGaitMul(idBrute) == ENEMY_BRUTE_GAIT_MULT &&
                  enemyGaitMul(ELITE_ID_BIT | idSham) == 1.f,
              "each body owns a walk-cadence multiplier (elite keeps 1.0)");
        check(enemyGaitMul(idRun) > enemyGaitMul(idSham) &&
                  enemyGaitMul(idBrute) < enemyGaitMul(idSham),
              "runner scuttles faster than a shambler, brute lumbers slower");
        check(enemyKnockbackMul(idSham) == 1.f,
              "shambler knockback is the pre-variant baseline (exactly 1.0)");
        check(enemyKnockbackMul(idRun) > enemyKnockbackMul(idSham) &&
                  enemyKnockbackMul(idBrute) < enemyKnockbackMul(idSham),
              "runner is light, brute is heavy");
        check(enemyKnockbackMul(ELITE_ID_BIT | idSham) <
                  enemyKnockbackMul(idBrute),
              "the elite is the heaviest body in the game");

        // Wiring 1: drive each body for 4 s and count walk-frame flips.
        // Alerted = it chases, so `moving` stays true the whole window; the
        // chase speed itself is pinned by section 1 and is NOT retested here
        // (gait must not touch it).
        const auto flips = [&](unsigned id) {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = id;
            e.x = kPX;
            e.y = 200.f;             // room (0,0), clean x=400 lane
            e.hp = ENEMY_HP * 100.f; // survives the whole run
            e.alive = true;
            e.alerted = true;
            e.rng = e.id | 1u;
            int n = 0;
            Frame prev = e.frame;
            for (int i = 0; i < 240; ++i) { // 4 s at 60 fps
                updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                              /*roomChanged=*/false, 0, 0, 0.f, 1.f, false, kNoFire);
                if (foes[0].frame != prev) {
                    ++n;
                    prev = foes[0].frame;
                }
            }
            return n;
        };
        const int fSham = flips(idSham), fRun = flips(idRun),
                  fBrute = flips(idBrute);
        check(fRun > fSham && fSham > fBrute && fBrute > 0,
              "walk cadence reaches the simulation: runner fastest, brute slowest");

        // Wiring 2: one connect on an identical target. The shove must be
        // exactly ENEMY_KNOCKBACK for a shambler, longer for a runner,
        // shorter for a brute, shortest for the elite.
        const auto shove = [&](unsigned id) {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = id;
            e.x = kPX;
            e.y = kPY - 30.f; // in front (Up), well inside ATTACK_RANGE
            e.hp = ENEMY_HP * 100.f;
            e.alive = true;
            std::vector<GroundItem> drops;
            const float x0 = e.x, y0 = e.y;
            const int hits = playerAttack(foes, drops, kPX, kPY, Dir::Up,
                                          drawH, 0.f, PLAYER_ATTACK_DMG,
                                          ATTACK_RANGE);
            const float dx = foes[0].x - x0, dy = foes[0].y - y0;
            return hits == 1 ? std::sqrt(dx * dx + dy * dy) : -1.f;
        };
        const float sSham = shove(idSham), sRun = shove(idRun),
                    sBrute = shove(idBrute),
                    sElite = shove(ELITE_ID_BIT | idSham);
        check(sRun > sSham && sSham > sBrute && sBrute > sElite &&
                  sElite > 0.f,
              "playerAttack shoves by the body's weight (runner > sham > brute > elite)");
        check(std::fabs(sSham - ENEMY_KNOCKBACK) < 1e-3f,
              "a connect on a shambler is exactly the old ENEMY_KNOCKBACK");
    }

    // ── 1a-ter. Heavy bites wound: the bridge into Survival ────────────
    //    Only brutes and elites open a bleeding stack; the mark is per-frame
    //    (cleared for every enemy before the range skip) so a body cannot
    //    re-open the same wound while standing still. bleedStacksFromBites
    //    is the exact transition Game calls after the enemy step.
    {
        check(enemyBleedStacks(idSham) == 0 && enemyBleedStacks(idRun) == 0 &&
                  enemyBleedStacks(idBrute) == ENEMY_BRUTE_BLEED_STACKS &&
                  enemyBleedStacks(ELITE_ID_BIT | idSham) ==
                      ENEMY_ELITE_BLEED_STACKS,
              "only brutes and elites open bleeding wounds");

        const auto biteMarks = [&](unsigned id) {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = id;
            e.x = kPX;
            e.y = kPY - drawH + 10.f; // touching from frame 0
            e.hp = ENEMY_HP * 100.f;
            e.alive = true;
            e.alerted = true;
            e.attackCd = 0.f;
            e.rng = e.id | 1u;
            for (int i = 0; i < 120; ++i) {
                const float dmg = updateEnemies(
                    foes, kPX, kPY, halfW, drawH, kDt,
                    /*roomChanged=*/false, 0, 0, 0.f, 1.f, false, kNoFire);
                if (dmg > 0.f) {
                    // EVERY landed bite sets the mark; the variant table is
                    // what decides whether the mark becomes a wound. A bite
                    // that failed to mark returns -2 and fails loudly.
                    return foes[0].bitThisFrame ? bleedStacksFromBites(foes)
                                                : -2;
                }
            }
            return -1; // never connected: the caller's check fails
        };
        check(biteMarks(idSham) == 0 && biteMarks(idRun) == 0 &&
                  biteMarks(idBrute) == ENEMY_BRUTE_BLEED_STACKS &&
                  biteMarks(ELITE_ID_BIT | idSham) ==
                      ENEMY_ELITE_BLEED_STACKS,
              "every bite marks, but only brutes/elites leave a wound");

        std::vector<Enemy> mixed(4);
        mixed[0].id = idBrute;
        mixed[0].alive = true;
        mixed[0].bitThisFrame = true;
        mixed[1].id = ELITE_ID_BIT | idSham;
        mixed[1].alive = true;
        mixed[1].bitThisFrame = true;
        mixed[2].id = idBrute;
        mixed[2].alive = true;
        mixed[2].bitThisFrame = false; // a brute that did NOT bite
        mixed[3].id = idBrute;
        mixed[3].alive = false;
        mixed[3].bitThisFrame = true; // a corpse's stale mark
        check(bleedStacksFromBites(mixed) ==
                  ENEMY_BRUTE_BLEED_STACKS + ENEMY_ELITE_BLEED_STACKS,
              "bleedStacksFromBites sums only living, marked bodies");

        // A stale mark must not survive a frame: the clear runs BEFORE the
        // range skip, so a brute that bit last frame and then walked out of
        // SIM_RANGE cannot keep re-opening the same wound every frame.
        std::vector<Enemy> stale(1);
        stale[0].id = idBrute;
        stale[0].alive = true;
        stale[0].bitThisFrame = true;
        stale[0].x = kPX + 5000.f; // far outside the simulation range
        stale[0].y = kPY;
        updateEnemies(stale, kPX, kPY, halfW, drawH, kDt,
                      /*roomChanged=*/false, 0, 0, 0.f, 1.f, false, kNoFire);
        check(!stale[0].bitThisFrame && bleedStacksFromBites(stale) == 0,
              "a bite mark is cleared every frame, even out of sim range");
    }

    // ── 1b. The torch's price: `lit` multiplies the chase, gated on night ──
    //    The light used to be free. Now holding it at midnight is measurably
    //    worse than shuttering it — and at NOON it changes nothing (the ×1.0
    //    path is bit-identical, like every other night knob in this file).
    {
        const float dNoonLit = stepFor(0.f, true, 1.f, idSham);
        const float dMidLit  = stepFor(1.f, true, 1.f, idSham);
        check(dNoonLit == dNoon,
              "noon: lit makes no difference (x1.0 path bit-identical)");
        check(inRange(dMidLit, base * kNight * TORCH_NIGHT_SPEED_MULT),
              "midnight lit: step x NIGHT x TORCH multipliers");
        check(dMidLit > dMid,
              "lit chase is strictly faster than the shuttered one");
        // And the price only exists where the light exists: dusk's edge is
        // still exactly the linear midpoint, so the torch cannot turn the
        // ramp into a cliff.
        const float dHalfLit = stepFor(0.5f, true, 1.f, idSham);
        check(inRange(dHalfLit, base * kHalf * (1.f + 0.5f *
                      (TORCH_NIGHT_SPEED_MULT - 1.f))),
              "midway lit: also the linear midpoint of the torch factor");
    }

    // ── 2. Alert semantics are NIGHT-INVARIANT (spec item 2: confirm only) ──
    {
        std::vector<Enemy> foes(2);
        Enemy& a = foes[0]; // room (0,0) — the entered room
        a.id = 0xA00Fu; a.x = kPX; a.y = 200.f;
        a.hp = ENEMY_HP; a.alive = true; a.attackCd = ENEMY_FIRST_HIT_DELAY;
        a.rng = a.id | 1u;
        Enemy& b = foes[1]; // room (0,1) — the neighbour, must NOT wake
        b.id = 0xBEEFu; b.x = 900.f; b.y = kPY;
        b.hp = ENEMY_HP; b.alive = true; b.attackCd = ENEMY_FIRST_HIT_DELAY;
        b.rng = b.id | 1u;

        // The player enters room (0,0) at MIDNIGHT: release-then-alert.
        updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                      /*roomChanged=*/true, 0, 0, 1.f, 1.f, false, kNoFire);
        check(a.alerted, "midnight entry wakes the entered room's zombie");
        check(!b.alerted,
              "neighbour room NOT woken (no cross-room alert; room lock kept)");

        // The player stays: no decay of a's alert, no new wake event.
        for (int i = 0; i < 120; ++i)
            updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                          /*roomChanged=*/false, 0, 0, 1.f, 1.f, false, kNoFire);
        check(a.alerted, "alert does NOT decay while the player stays (unchanged)");
        check(!b.alerted, "staying never wakes the neighbour either");

        // b alerted some other way still cannot cross into the player's
        // room: the box stops flush at the anchor threshold — at night.
        foes[1].alerted = true;
        for (int i = 0; i < 180; ++i)
            updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                          /*roomChanged=*/false, 0, 0, 1.f, 1.f, false, kNoFire);
        check(b.x >= ROOM_PX + halfW - 0.01f,
              "room LOCK holds at night: chaser stops flush at its anchor");
    }

    // ── 3+4. First-contact mercy / repeat cadence / safe-heal interval ──
    // Bites are located by the damage updateEnemies RETURNS (one frame per
    // bite), so no game state beyond the scene is involved.
    const auto biteTimes = [&](float night, float& first, float& repeat) {
        std::vector<Enemy> foes(1);
        Enemy& e = foes[0];
        e.id = 0xB17Eu;
        e.x = kPX;
        e.y = kPY - drawH + 10.f; // touching from frame 0 (overlap 10 px)
        e.hp = ENEMY_HP * 100.f;  // never dies — the cadence keeps firing
        e.alive = true;
        e.alerted = true;
        e.attackCd = ENEMY_FIRST_HIT_DELAY; // spawn grace, like generateEnemies
        e.rng = e.id | 1u;
        first = -1.f;
        repeat = -1.f;
        for (int i = 1; i <= 600; ++i) {
            const float dmg = updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                            /*roomChanged=*/false, 0, 0, night, 1.f, false, kNoFire);
            if (dmg > 0.f && first < 0.f)
                first = static_cast<float>(i) * kDt;
            else if (dmg > 0.f && repeat < 0.f)
                repeat = static_cast<float>(i) * kDt - first;
        }
    };

    float fNoon = 0.f, rNoon = 0.f, fHalf = 0.f, rHalf = 0.f, fMid = 0.f, rMid = 0.f;
    biteTimes(0.f,   fNoon, rNoon);
    biteTimes(0.5f,  fHalf,  rHalf);
    biteTimes(1.f,   fMid,  rMid);
    check(inRange(fNoon, ENEMY_FIRST_HIT_DELAY),
          "noon mercy == ENEMY_FIRST_HIT_DELAY");
    check(inRange(fMid, ENEMY_FIRST_HIT_DELAY * NIGHT_FIRST_HIT_MULT),
          "midnight mercy x NIGHT_FIRST_HIT_MULT");
    check(inRange(fHalf,
                  ENEMY_FIRST_HIT_DELAY *
                      (1.f + 0.5f * (NIGHT_FIRST_HIT_MULT - 1.f))),
          "dusk mercy is the linear midpoint");
    check(fMid < fNoon, "midnight bites sooner than noon (the night threat)");
    check(inRange(rNoon, ENEMY_ATTACK_CD) && inRange(rHalf, ENEMY_ATTACK_CD) &&
              inRange(rMid, ENEMY_ATTACK_CD),
          "repeat cadence stays ENEMY_ATTACK_CD at every darkness "
          "(bitOnce gate — only the FIRST hit shrinks)");

    // Safe-zone rest: same interval arithmetic, counted as frames-to-heal.
    const auto healTime = [&](float night) {
        Survival s;
        s.health = 5.f; // room to grow: heals only below MC_HP_MAX
        for (int i = 1; i <= 600; ++i) {
            applySafeHeal(s, kDt, night);
            if (s.health > 5.f)
                return static_cast<float>(i) * kDt;
        }
        return -1.f;
    };
    const float hNoon = healTime(0.f);
    const float hHalf = healTime(0.5f);
    const float hMid  = healTime(1.f);
    check(inRange(hNoon, SAFE_HEAL_INTERVAL),
          "noon safe-heal == SAFE_HEAL_INTERVAL");
    check(inRange(hMid, SAFE_HEAL_INTERVAL * NIGHT_SAFE_HEAL_MULT),
          "midnight safe-heal x NIGHT_SAFE_HEAL_MULT (shelter pays at night)");
    check(inRange(hHalf,
                  SAFE_HEAL_INTERVAL *
                      (1.f + 0.5f * (NIGHT_SAFE_HEAL_MULT - 1.f))),
          "dusk safe-heal is the linear midpoint");
    check(hMid < hNoon, "heals FASTER at night than at noon");

    // ── 5. Dusk-hint window: MC_DUSK_WARN_T .. MC_DUSK_WARN_END_T ──
    // Drives the SAME two sub-steps a real frame runs, in the SAME order
    // (updateClock advances the clock/latch, updateHudTimers ages the
    // toast) — no gameplay frame, no input. The hint may fire only INSIDE
    // 20:30..21:00, exactly once per night (the latch the v3 `warn` bit
    // exists to preserve across a load), and the midnight wrap re-arms it.
    // A re-pop is detected as an INCREASE of toastTimer_ after its first
    // decay: only a fresh toast can raise it back to DUSK_TOAST_SEC.
    {
        const float minute = 1.f / 1440.f; // one game minute in tod units
        const auto frame = [&](int n) {     // one updateGame tick, two sub-steps
            for (int i = 0; i < n; ++i) {
                updateClock(kDt);
                updateHudTimers(kDt);
            }
        };
        const auto resetAt = [&](float from) {
            nightWarned_ = false;
            toastTimer_ = 0.f;
            timeOfDay_ = from;
        };

        // Before the window: silent, latch untouched.
        resetAt(MC_DUSK_WARN_T - minute);
        frame(3);
        check(toastTimer_ <= 0.f && !nightWarned_, "no hint before 20:30");

        // Inside the window: fires (toast raised) and latches.
        resetAt(MC_DUSK_WARN_T + 1e-5f);
        frame(1);
        check(toastTimer_ > 0.f && nightWarned_,
              "hint fires inside the 20:30..21:00 window");

        // …and NEVER again this night: 300 frames (5 real s > the 2.5 s
        // toast) with monotonic decay — any re-pop would show as an increase.
        bool repopped = false;
        float prev = toastTimer_;
        for (int i = 0; i < 300; ++i) {
            updateClock(kDt);
            updateHudTimers(kDt);
            if (toastTimer_ > prev + 1e-4f)
                repopped = true;
            prev = toastTimer_;
        }
        check(!repopped && nightWarned_ && toastTimer_ <= 0.f,
              "exactly one hint per night (latch never re-pops in-window)");

        // At/after 21:00: silent forever — the night HAS begun, so
        // "夜幕将至" would be false; this is also what keeps a load deep in
        // the night (or an old v1/v2 save past 21:00) quiet.
        resetAt(MC_DUSK_WARN_END_T + 1e-5f);
        frame(3);
        check(toastTimer_ <= 0.f && !nightWarned_,
              "no hint at/after 21:00 (the night HAS begun, hint would lie)");

        // Midnight wrap re-arms the latch for the NEXT night, without
        // firing one on the way through (23:59 is far outside the window).
        timeOfDay_ = 1.f - 0.5f * minute; // ~30 frames from the wrap at 60 Hz
        nightWarned_ = true;
        toastTimer_ = 0.f;
        const int dayBefore = days_;
        frame(60); // crosses midnight: wrap, ++days_, latch cleared
        check(!nightWarned_ && days_ == dayBefore + 1 && toastTimer_ <= 0.f,
              "midnight wrap re-arms the latch (and fires nothing)");

        // The freshly armed day stays silent until the next 20:30.
        frame(600); // tod ≈ 00:00 → still far from dusk
        check(toastTimer_ <= 0.f,
              "no hint in the hours after midnight (window is dusk-only)");
    }

    // ── Danger escalation (days survived) ───────────────────────────────
    // The curve is pure, so it is pinned here: grace on the first nights,
    // a real rise after, a hard cap — and the cap must keep the escalated
    // chase under the player's sprint, or a long run stops being winnable.
    {
        check(nightDangerMul(1) == 1.f && nightDangerMul(2) == 1.f,
              "days 1-2 are the exact baseline (no escalation on the early game)");
        check(nightDangerMul(3) > 1.f, "day 3 actually raises the pressure");
        bool mono = true;
        for (int d = 1; d < 60; ++d)
            if (nightDangerMul(d + 1) < nightDangerMul(d)) mono = false;
        check(mono, "the curve never decreases with days");
        check(nightDangerMul(1000) == DANGER_MAX,
              "far-future days clamp to DANGER_MAX (bounded, not unbounded)");
        check(ENEMY_SPEED * NIGHT_ENEMY_SPEED_MULT * DANGER_MAX <
                  MOVE_SPEED * MC_SPRINT_FACTOR,
              "even at the cap a sprint out-runs the chase (escapable by design)");

          // Final-night transition: the clock is the single writer of `days_`,
          // so crossing midnight on the goal day must enter Won on that frame.
          // The paused case pins the state guard without invoking startRun(),
          // which would clear the user's save slots from inside a test.
          const float edge = 1.f - 0.25f * kDt / MC_DAY_CYCLE_SEC;
          state_ = GameState::Pause;
          days_ = WIN_DAYS - 1;
          timeOfDay_ = edge;
          updateClock(kDt);
          check(days_ == WIN_DAYS && state_ == GameState::Pause,
              "crossing the goal day while paused does not trigger victory");

          state_ = GameState::Game;
          days_ = WIN_DAYS - 1;
          timeOfDay_ = edge;
          toastTimer_ = 1.f;
          updateClock(kDt);
          check(days_ == WIN_DAYS && state_ == GameState::Won &&
                toastTimer_ == 0.f,
              "surviving the final midnight enters Won and clears the toast");
          onKeyPressed(sf::Keyboard::Key::Escape);
          check(state_ == GameState::Menu && state_ != GameState::Won,
              "Escape from victory returns to the title menu");

        // The WIRING (that Game::updateGame passes darkness() rather than
        // dropping the argument) is intentionally NOT asserted here: a unit
        // test driving updateEnemies directly cannot see what the call site
        // passed, which is precisely how the dead-night bug survived eleven
        // green gates. That class of defect is now unrepresentable — the
        // parameter has no default, so omitting it fails to compile. The
        // functions' own night behaviour is asserted above; the curve is
        // asserted here.
    }

    // A kill's corpse: swing a 1-hp zombie standing in front of the player
    // (point-blank, same room, the wall-free x=400 lane) and report what the
    // drop list is. It records a miss instead of printing inside the loop, so
    // a sweep that kills 256 corpses still says ONE thing about the swing.
    bool whiffed = false;
    const auto killDrop = [&](float night, unsigned id) {
        std::vector<Enemy> foes(1);
        foes[0].id = id;
        foes[0].x = kPX;
        foes[0].y = kPY - 10.f; // 10 px above -> in range, in front (Up)
        foes[0].hp = 1.f;       // dies on this swing
        foes[0].alive = true;
        std::vector<GroundItem> drops;
        const int hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH,
                                      night, PLAYER_ATTACK_DMG, ATTACK_RANGE);
        if (hits != 1 || foes[0].alive)
            whiffed = true;
        return drops;
    };
    const auto isMaterial = [](ItemType t) {
        return t == ItemType::Cloth || t == ItemType::Plank ||
               t == ItemType::MetalParts || t == ItemType::Alcohol ||
               t == ItemType::Herb;
    };
    const auto isFood = [](ItemType t) {
        return t == ItemType::Bread || t == ItemType::Water ||
               t == ItemType::CannedFood;
    };

    // ── 6. Night drops: the corpse pays for the risk ──
    // By day the table is untouched: 3-in-4 drops, and only bread / water /
    // canned food (the three this function has always picked). By night EVERY
    // corpse drops, and what it drops is a CRAFTING material — Cloth, Plank,
    // MetalParts, Alcohol, Herb — exactly the inputs the recipes consume
    // (Bandage = Cloth+Alcohol or Herb+Cloth, Torch = Plank+Cloth,
    // IronPipe = Plank+MetalParts, Knife = MetalParts+Cloth, Rope = Cloth,
    // Spear = Rope+Plank, Antiseptic = Alcohol+Herb). A night column of food
    // would feed nobody: the chests hand food out already, so "loot by day,
    // fight by night" has to pay in the OTHER currency or it pays nothing.
    {
        unsigned bareDay = 0;
        bool    foundBare = false;
        int     dayNonFood = 0, dayItems = 0;
        int     nightBare = 0, nightNonMaterial = 0, nightItems = 0;
        // 256 ids off one prefix: the 3-in-4 roll lands on 0 about 64 times,
        // so the bare half of the DAY table is certain to appear — a sweep
        // over fixed ids, not a bet on a probability.
        for (unsigned i = 0; i < 256u; ++i) {
            const unsigned id = 0xC0DE00u + i;

            const std::vector<GroundItem> byDay = killDrop(0.f, id);
            if (byDay.empty() && !foundBare) {
                bareDay = id; // remember ONE bare corpse for the pair below
                foundBare = true;
            }
            dayItems += static_cast<int>(byDay.size());
            for (const GroundItem& g : byDay)
                if (!isFood(g.type))
                    ++dayNonFood;

            const std::vector<GroundItem> byNight = killDrop(1.f, id);
            if (byNight.empty())
                ++nightBare;
            nightItems += static_cast<int>(byNight.size());
            for (const GroundItem& g : byNight)
                if (!isMaterial(g.type))
                    ++nightNonMaterial;
        }

        check(!whiffed, "every test swing connects (each 1-hp corpse dies)");
        check(foundBare, "day: the 3-in-4 roll still leaves corpses bare");
        check(dayItems > 0 && dayNonFood == 0,
              "day: corpses drop the original food table only");
        check(nightBare == 0 && nightItems > 0,
              "night: every corpse drops (no bare roll after dark)");
        check(nightNonMaterial == 0,
              "night: what drops is a craft material, never food");

        // THE PAIR — one corpse, both columns. The sweep picks an id the day
        // table skips ON PURPOSE (rather than hoping a sample lands on one),
        // then re-kills it at midnight: it must not skip there, and what it
        // leaves must feed a recipe. That is the whole rule stated as a
        // contrast, instead of as two unrelated odds that happen to agree.
        const std::vector<GroundItem> pairedDay = killDrop(0.f, bareDay);
        const std::vector<GroundItem> pairedNight = killDrop(1.f, bareDay);
        check(foundBare && pairedDay.empty(),
              "control: that corpse really is bare at noon");
        check(pairedNight.size() == 1 && isMaterial(pairedNight[0].type),
              "the same corpse at night pays a craft material");
    }

    // ── 6b. The body decides the night column ───────────────────────────
    // A runner carried a light kit, a brute dragged heavy scrap, and the
    // shambler keeps the original five-way table. The sweep runs real ids so
    // the assertion is about the whole table, not one lucky corpse, and each
    // id is killed twice to pin determinism.
    {
        const auto matIndex = [](ItemType t) {
            switch (t) {
                case ItemType::Cloth:      return 0;
                case ItemType::Plank:      return 1;
                case ItemType::MetalParts: return 2;
                case ItemType::Alcohol:    return 3;
                case ItemType::Herb:       return 4;
                default:                   return -1;
            }
        };
        int runners = 0, brutes = 0, shams = 0;
        bool runnerOk = true, bruteOk = true, detOk = true;
        bool shamSeen[5] = {false, false, false, false, false};
        for (unsigned i = 0; i < 512u; ++i) {
            const unsigned id = 0xBEEF00u + i;
            if (isEliteId(id))
                continue; // elites keep their own guaranteed bundle
            const std::vector<GroundItem> d1 = killDrop(1.f, id);
            const std::vector<GroundItem> d2 = killDrop(1.f, id);
            if (d1.size() != 1 || d2.size() != 1) {
                detOk = false;
                continue;
            }
            if (d1[0].type != d2[0].type)
                detOk = false;
            const ItemType t = d1[0].type;
            switch (enemyVariant(id)) {
                case EnemyVariant::Runner:
                    ++runners;
                    if (t != ItemType::Cloth && t != ItemType::Herb &&
                        t != ItemType::Alcohol)
                        runnerOk = false;
                    break;
                case EnemyVariant::Brute:
                    ++brutes;
                    if (t != ItemType::MetalParts && t != ItemType::Plank &&
                        t != ItemType::Alcohol)
                        bruteOk = false;
                    break;
                default: {
                    ++shams;
                    const int mi = matIndex(t);
                    if (mi >= 0)
                        shamSeen[mi] = true;
                    break;
                }
            }
        }
        check(runners > 0 && runnerOk,
              "runner corpses drop only the light kit (cloth/herb/alcohol)");
        check(brutes > 0 && bruteOk,
              "brute corpses drop only the heavy kit (metal/plank/alcohol)");
        check(shams > 0 && shamSeen[0] && shamSeen[1] && shamSeen[2] &&
                  shamSeen[3] && shamSeen[4],
              "shambler corpses still span all five original materials");
        check(detOk, "variant night loot is deterministic per corpse id");
    }

    // ── 7. The survival loop's own couplings (pure functions, no world) ──
    // Sprint has a real cost in the meters that GATE it, regeneration
    // never stacks its two paths, and starving alone cannot kill — the
    // three economy invariants everything else above leans on.
    {
        // Sprint cost: 1 m at MC speed = MC_EXHAUST_SPRINT exhaustion on
        // BOTH meters; hunger below the gate is what canSprint() reads.
        {
            Survival s{};
            s.hunger.level = MC_FOOD_MAX;
            s.thirst.level = MC_FOOD_MAX;
            const float hBefore = s.hunger.saturation, tBefore = s.thirst.saturation;
            updateSurvival(s, MC_EXHAUST_SPRINT > 0.f
                                  ? MC_EXHAUST_SPRINT : 1.f /*1 m*/, kDt);
            check(s.hunger.exhaustion > 0.f && s.thirst.exhaustion > 0.f,
                  "sprint pays exhaustion into BOTH meters (two-way economy)");
            check(s.hunger.level == MC_FOOD_MAX,
                  "…the LEVEL only drops when a 4.0 tick completes, not per metre");
            (void)hBefore; (void)tBefore;
        }
        // Regen paths never stack: at full hunger+saturation the FAST path
        // heals every MC_BOOST_INTERVAL, not faster, and drains saturation.
        {
            Survival s{};
            s.health = MC_HP_MAX - 1.f;
            s.hunger.level  = MC_FOOD_MAX;
            s.hunger.saturation = 6.f;
            s.thirst.level  = MC_FOOD_MAX;
            const float hp0 = s.health, sat0 = s.hunger.saturation,
                        tSat0 = s.thirst.saturation;
            updateSurvival(s, 0.f, MC_BOOST_INTERVAL);
            check(s.health > hp0, "fast regen: one boost interval heals >0 HP");
            check(s.hunger.saturation < sat0,
                  "…and the heal is PAID from saturation (never free)");
            check(s.thirst.saturation == tSat0,
                  "the fast path costs hunger only (else-if chain, no stacking)");
        }
        // Starvation floor: hunger 0 grinds HP down but STOPS at the floor —
        // starving alone never kills; the world has to do that.
        {
            Survival s{};
            s.hunger.level = 0.f;
            s.health = 10.f;
            for (int i = 0; i < 40; ++i) // 40 × 4 s ≫ time to reach the floor
                updateSurvival(s, 0.f, MC_STARVE_INTERVAL);
            check(s.health == MC_STARVE_FLOOR_HP,
                  "starving grinds to MC_STARVE_FLOOR_HP and STOPS (no death)");
            check(!s.dead(), "…s.dead() stays false while starving");
        }
        // Dehydration is the thirst meter's mirror of that rule: an empty
        // bar must COST HP, or the meter is decoration and Water is a pure
        // gain. Hunger is held mid-range so regen/starvation cannot mask it.
        {
            Survival s{};
            s.thirst.level = 0.f;
            s.hunger.level = 10.f; // no regen, no starvation: isolate thirst
            s.health = 10.f;
            for (int i = 0; i < 40; ++i) // 40 × 4 s ≫ time to reach the floor
                updateSurvival(s, 0.f, MC_DEHYDRATE_INTERVAL);
            check(s.health == MC_DEHYDRATE_FLOOR_HP,
                  "thirst 0 grinds to MC_DEHYDRATE_FLOOR_HP and STOPS");
            check(!s.dead(), "…dehydration alone never kills either");

            Survival ok{};
            ok.hunger.level = 10.f; // same isolation on the control
            ok.thirst.level = MC_SPRINT_FOOD_MIN; // low, but not empty
            ok.health = 10.f;
            for (int i = 0; i < 40; ++i)
                updateSurvival(ok, 0.f, MC_DEHYDRATE_INTERVAL);
            check(ok.health == 10.f,
                  "thirst > 0 never triggers dehydration damage");
        }
    }

    // ── 7b. Bleeding: the heavy bite's persistent wound ──────────────────
    // A brute opens one stack, an elite two, cap three. Each stack costs
    // HP on a timer toward the same 1-HP floor the starvation mirrors use,
    // so a wound alone never kills — it erases regen and leaves the next
    // bite lethal. Dressings clear it; the clinic cot does it for meters.
    {
        Survival s{};
        s.health = 20.f;
        addBleed(s, ENEMY_BRUTE_BLEED_STACKS);
        check(s.bleedStacks == 1 && s.bleedTimer == 0.f,
              "a brute bite opens one bleeding stack");
        addBleed(s, ENEMY_ELITE_BLEED_STACKS);
        check(s.bleedStacks == MC_BLEED_MAX_STACKS,
              "an elite bite adds two, capped at three");
        addBleed(s, 2);
        check(s.bleedStacks == MC_BLEED_MAX_STACKS,
              "more bites cannot push the wound past the cap");

        // Drain arithmetic, isolated from regen: hunger 10 + thirst 10 means
        // no regen path and no starvation path can touch health here.
        Survival d{};
        d.health = 20.f;
        d.hunger.level = 10.f;
        d.thirst.level = 10.f;
        addBleed(d, 2);
        updateSurvival(d, 0.f, MC_BLEED_TICK_SEC);
        check(d.health == 20.f - 2.f * MC_BLEED_HP_PER_TICK,
              "bleeding drains stack-count HP per tick");
        d.health = MC_BLEED_FLOOR_HP + 1.f;
        updateSurvival(d, 0.f, MC_BLEED_TICK_SEC);
        check(d.health == MC_BLEED_FLOOR_HP && !d.dead(),
              "bleeding stops at the floor and never kills on its own");

        Survival c{};
        c.health = 20.f;
        addBleed(c, 1);
        c.bleedTimer = 3.f;
        check(stopBleeding(c) && c.bleedStacks == 0 && c.bleedTimer == 0.f,
              "stopBleeding closes the wound and resets the clock");
        check(!stopBleeding(c), "stopBleeding reports a no-op on a closed wound");

        // Triage: exact price, exact heal, atomic refusals.
        Survival t{};
        t.health = 10.f;
        t.hunger.level = 20.f;
        t.thirst.level = 20.f;
        addBleed(t, 2);
        check(treatBleeding(t) == TriageResult::Ok &&
                  t.bleedStacks == 0 &&
                  t.health == 10.f + TRIAGE_HEAL &&
                  t.hunger.level == 20.f - TRIAGE_HUNGER_COST &&
                  t.thirst.level == 20.f - TRIAGE_THIRST_COST,
              "triage pays both meters, closes the wound and heals");

        Survival nb{};
        nb.health = 10.f;
        nb.hunger.level = 20.f;
        nb.thirst.level = 20.f;
        check(treatBleeding(nb) == TriageResult::NotBleeding &&
                  nb.health == 10.f && nb.hunger.level == 20.f &&
                  nb.thirst.level == 20.f,
              "triage refuses an unwounded body and spends nothing");

        Survival noH{};
        noH.health = 10.f;
        noH.hunger.level = TRIAGE_HUNGER_COST - 1.f;
        noH.thirst.level = 20.f;
        addBleed(noH, 1);
        check(treatBleeding(noH) == TriageResult::TooHungry &&
                  noH.bleedStacks == 1 && noH.health == 10.f &&
                  noH.thirst.level == 20.f,
              "too hungry: wound, thirst and HP all untouched");

        Survival noT{};
        noT.health = 10.f;
        noT.hunger.level = 20.f;
        noT.thirst.level = TRIAGE_THIRST_COST - 1.f;
        addBleed(noT, 1);
        check(treatBleeding(noT) == TriageResult::TooThirsty &&
                  noT.bleedStacks == 1 && noT.health == 10.f &&
                  noT.hunger.level == 20.f,
              "too thirsty: wound, hunger and HP all untouched");
    }

    // ── 8. Rest until dawn (R): the pacing valve ──────────────────────────
    // Sleep exists so a 30-day run does not require watching every night,
    // but it must be a TRADE, not a free skip: only a Safe district at
    // night, only while fed, and the skipped hours drain BOTH meters. It
    // heals slowly and, crossing the goal midnight, must win exactly like
    // staying awake.
    {
        state_      = GameState::Game;
        uiMode_     = UiModal::None;
        inBuilding_ = -1;
        lastBlockR_ = 2; // Shelter Center — the centre district is Safe
        lastBlockC_ = 2;
        days_ = 10;

        // Daytime: nothing to skip, so R is inert and the clock is untouched.
        timeOfDay_ = 0.5f; // noon
        check(!canRest(), "noon in a Safe district: no night to skip (R inert)");
        restUntilDawn();
        check(timeOfDay_ == 0.5f,
              "…and restUntilDawn() leaves the clock alone by day");

        // Night in a Normal district: unsafe, so no sleep.
        lastBlockR_ = 1; // Deadmall — Normal
        timeOfDay_  = 0.92f; // ~22:00
        check(!canRest(), "night in a Normal district: no bed");

        // …but a HOME or CLINIC interior has a real bed: those two
        // archetypes are shelters in ANY district. Shops and the other
        // non-bedroom kinds stay inert, so the perk is the building's.
        buildings_.clear();
        buildings_.push_back(Building{});
        inBuilding_ = 0;
        buildings_.back().kind = BK_SHOP;
        check(!canRest(), "night in a shop interior: no bed");
        buildings_.back().kind = BK_HOME;
        check(canRest(), "night in a home interior: bed works outside Safe");
        buildings_.back().kind = BK_CLINIC;
        check(canRest(), "night in a clinic interior: bed works outside Safe");
        inBuilding_ = -1;
        buildings_.clear();
        lastBlockR_ = 2;

        // Safe + night + fed: skip to 06:00, pay both meters, heal slowly.
        timeOfDay_ = 0.92f;
        survival_.hunger.level = 15.f;
        survival_.thirst.level = 15.f;
        survival_.hunger.exhaustion = survival_.thirst.exhaustion = 0.f;
        survival_.hunger.saturation = survival_.thirst.saturation = 0.f;
        survival_.health = 10.f;
        toastTimer_ = 0.f;
        check(canRest(), "Safe + night + fed: R is live");
        restUntilDawn();
        check(std::fabs(timeOfDay_ - MC_DAY_START_T) < 1e-5f,
              "sleep lands exactly on the 06:00 day-start fraction");
        check(days_ == 11, "sleeping through midnight ticks the day counter");
        check(survival_.hunger.level < 15.f && survival_.thirst.level < 15.f,
              "the skipped hours are paid by BOTH meters (no free skip)");
        check(survival_.health > 10.f, "a night's sleep heals (slowly)");
        check(toastTimer_ > 0.f, "waking up confirms with a toast");

        // The fed gate: a starving body cannot sleep, and nothing moves.
        timeOfDay_ = 0.92f;
        days_ = 11;
        survival_.hunger.level = MC_SLEEP_FOOD_MIN - 1.f;
        survival_.thirst.level = 15.f;
        const float hp0 = survival_.health;
        restUntilDawn();
        check(timeOfDay_ == 0.92f && days_ == 11 && survival_.health == hp0,
              "too hungry to sleep: refused, clock/health untouched");
    }


    // ── 9. Midnight horde: schedule, spawn contract, denial, loot ─────────
    // The horde is the arc's only scheduled spike, so every part of it is a
    // contract: WHICH nights (the goal day wins instead), HOW many (scaling), WHO
    // (one elite carrying the id bit), WHERE (the player's room, clamped
    // walkable), and the two counters that must never produce it (Safe
    // district, interior). The spawn arithmetic is pure, so this section
    // needs no frame loop — only the midnight wiring does.
    {
        // (a) Schedule is a pure function of the day.
        check(isHordeNight(10) && isHordeNight(20),
              "horde nights are the midnights into days 10/20");
        check(!isHordeNight(0) && !isHordeNight(9) && !isHordeNight(11) &&
                  !isHordeNight(WIN_DAYS) && !isHordeNight(40),
              "…and no other day — the goal day itself wins instead, "
              "and days past WIN_DAYS never happen");
        check(hordeCount(10) == HORDE_BASE_COUNT &&
                  hordeCount(20) == HORDE_BASE_COUNT + HORDE_COUNT_PER_STEP &&
                  hordeCount(40) == HORDE_BASE_COUNT + 3 * HORDE_COUNT_PER_STEP,
              "each later horde is strictly larger (4/6/8/10)");

        // (b) Elite identity rides the top id bit, and max HP derives from it
        //     — a wounded elite keeps its identity down to 1 HP.
        check(isEliteId(ELITE_ID_BIT | 1u) && !isEliteId(ELITE_ID_BIT - 1u),
              "elite bit is the top id bit and nothing else");
        check(enemyMaxHp(idSham) == ENEMY_HP &&
                  enemyMaxHp(idRun) == ENEMY_HP * ENEMY_RUNNER_HP_MULT &&
                  enemyMaxHp(idBrute) == ENEMY_HP * ENEMY_BRUTE_HP_MULT &&
                  enemyMaxHp(ELITE_ID_BIT | 1u) ==
                      ENEMY_HP * HORDE_ELITE_HP_MULT,
              "max HP derives from id: body type first, elite bit last");

        // World generation must NEVER hand out the elite bit by accident:
        // 400 deterministic ids, all 31-bit.
        {
            std::vector<Enemy> world;
            generateEnemies(world);
            bool anyElite = false;
            for (const Enemy& e : world)
                anyElite = anyElite || isEliteId(e.id);
            check(!world.empty() && !anyElite,
                  "generated world ids never carry the elite bit");
        }

        // (c) Spawn contract: size, one elite, all alerted, inside the room,
        //     and identical on a second call (determinism).
        std::vector<Enemy> a, b;
        spawnHorde(a, 400.f, 400.f, 10);
        spawnHorde(b, 400.f, 400.f, 10);
        check(static_cast<int>(a.size()) == hordeCount(10) + 1,
              "spawnHorde appends hordeCount(day) + exactly one elite");
        int elites = 0, awake = 0;
        bool inRoom = true, idsMatch = true, eliteHp = true;
        // Literal per-body expectations on purpose: deriving them from
        // enemyMaxHp() would let a broken enemyMaxHp() agree with a broken
        // spawn. The elite must roll out at the multiplied value itself.
        const auto expectedHp = [](const Enemy& e) {
            if (isEliteId(e.id))
                return ENEMY_HP * HORDE_ELITE_HP_MULT;
            switch (enemyVariant(e.id)) {
                case EnemyVariant::Runner:
                    return ENEMY_HP * ENEMY_RUNNER_HP_MULT;
                case EnemyVariant::Brute:
                    return ENEMY_HP * ENEMY_BRUTE_HP_MULT;
                default:
                    return ENEMY_HP;
            }
        };
        for (const Enemy& e : a) {
            if (isEliteId(e.id))
                ++elites;
            if (e.hp != expectedHp(e))
                eliteHp = false; // every body starts at its own max HP
            if (e.alive && e.alerted)
                ++awake;
            if (e.x < 100.f || e.x > 700.f || e.y < 100.f || e.y > 700.f)
                inRoom = false; // player stands in room (0,0)
        }
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
            idsMatch = idsMatch && a[i].id == b[i].id &&
                       a[i].x == b[i].x && a[i].y == b[i].y;
        check(elites == 1, "exactly one elite per horde");
        check(eliteHp, "elite and rank-and-file start at their own max HP");
        check(awake == static_cast<int>(a.size()),
              "every horde zombie is born alert (no waiting for a room change)");
        check(inRoom, "the ring is clamped into the player's room interior");
        check(a.size() == b.size() && idsMatch,
              "the same horde night is the same fight (deterministic)");

        // (d) Midnight wiring: day 10 arms the flag and spawns exactly once.
        state_      = GameState::Game;
        uiMode_     = UiModal::None;
        inBuilding_ = -1;
        player_.x = 400.f;
        player_.y = 400.f;
        lastBlockR_ = 0; // block (0,0) is Hazard, never Safe
        lastBlockC_ = 0;
        enemies_.clear();
        days_ = 9;
        timeOfDay_ = 1.f - 0.001f; // just before the wrap
        hordePending_ = false;
        updateClock(1.f); // crosses midnight
        check(days_ == 10 && hordePending_,
              "crossing into day 10 arms the horde");
        updateHorde();
        check(static_cast<int>(enemies_.size()) == hordeCount(10) + 1,
              "the armed horde spawns into the live enemy list");
        check(!hordePending_, "the request is one-shot");
        const std::size_t spawned = enemies_.size();
        updateHorde();
        check(enemies_.size() == spawned, "a second call spawns nothing");

        // (e) Shelter and interiors are the counter-play: both DENY, and a
        //     denied horde is spent, never queued for later.
        enemies_.clear();
        days_ = 19;
        timeOfDay_ = 1.f - 0.001f;
        hordePending_ = false;
        lastBlockR_ = 2; // Shelter Center — Safe
        lastBlockC_ = 2;
        updateClock(1.f);
        check(days_ == 20 && hordePending_, "day 20 arms like every horde night");
        updateHorde();
        check(enemies_.empty() && !hordePending_ && toastTimer_ > 0.f,
              "a Safe district denies the horde (toast, no spawn)");

        enemies_.clear();
        days_ = 9;
        timeOfDay_ = 1.f - 0.001f;
        hordePending_ = false;
        lastBlockR_ = 0;
        lastBlockC_ = 0;
        inBuilding_ = 0; // anywhere indoors
        updateClock(1.f);
        check(days_ == 10 && hordePending_,
              "day 10 arms indoors as well (the goal day is no horde night)");
        updateHorde();
        check(enemies_.empty() && !hordePending_ && toastTimer_ > 0.f,
              "an interior denies the horde too (toast, no spawn)");
        inBuilding_ = -1;

        // (f) The dusk telegraph uses the existing once-per-night lane and
        //     says the horde is coming only on the night before one.
        days_ = 9;
        nightWarned_ = false;
        toastTimer_ = 0.f;
        timeOfDay_ = MC_DUSK_WARN_T + 0.001f;
        updateClock(0.f);
        check(nightWarned_ && toastTimer_ == HORDE_TOAST_SEC,
              "dusk before day 10 telegraphs the horde (long toast)");
        days_ = 8;
        nightWarned_ = false;
        toastTimer_ = 0.f;
        timeOfDay_ = MC_DUSK_WARN_T + 0.001f;
        updateClock(0.f);
        check(nightWarned_ && toastTimer_ == DUSK_TOAST_SEC,
              "an ordinary dusk keeps the ordinary warning");

        // (g) The elite corpse pays the fight: 2 materials + 1 medkit.
        std::vector<Enemy> one(1);
        one[0].id = ELITE_ID_BIT | 1u;
        one[0].x = 400.f;
        one[0].y = 400.f;
        one[0].hp = 1.f;
        one[0].alive = true;
        one[0].alerted = true;
        std::vector<GroundItem> drops;
        const int hits =
            playerAttack(one, drops, 400.f, 400.f, Dir::Down, drawH, 0.f,
                         ENEMY_HP, ATTACK_RANGE);
        check(hits == 1 && !one[0].alive, "one swing finishes a 1 HP elite");
        int medkits = 0, mats = 0;
        for (const GroundItem& d : drops) {
            if (d.type == ItemType::Medkit)
                ++medkits;
            else if (d.type == ItemType::Cloth || d.type == ItemType::Plank ||
                     d.type == ItemType::MetalParts ||
                     d.type == ItemType::Alcohol || d.type == ItemType::Herb)
                ++mats;
        }
        check(drops.size() == 3 && medkits == 1 && mats == 2,
              "elite corpse: guaranteed 2 materials + 1 medkit, nothing else");
    }

    // ── 9. Bear traps: geometry, damage, hold, expiry ───────────────────
    // The trap is pure (trapSnaps), so nothing here needs a Game frame. A
    // seated trap is ITEM_BOX wide, the body is halfW/drawH — the overlap
    // case places the trap exactly under the body's centre.
    {
        const auto makeTrap = [&](float dx, ItemType t = ItemType::BearTrap) {
            Enemy e;
            e.id = 7;
            e.x = 400.f;
            e.y = 400.f;
            e.hp = enemyMaxHp(7);
            e.alive = true;
            GroundItem g{t,
                         e.x + dx - ITEM_BOX * 0.5f,
                         e.y + drawH * 0.5f - ITEM_BOX * 0.5f,
                         0};
            return std::pair<Enemy, GroundItem>(e, g);
        };

        {
            auto [e, g] = makeTrap(0.f, ItemType::Bread);
            const float before = e.hp;
            check(!trapSnaps(g, e, halfW, drawH) && e.hp == before &&
                      e.stunTimer == 0.f,
                  "a non-trap ground item never snaps");
        }
        {
            auto [e, g] = makeTrap(1000.f);
            const float before = e.hp;
            check(!trapSnaps(g, e, halfW, drawH) && e.hp == before &&
                      e.stunTimer == 0.f,
                  "a trap out of reach leaves the body untouched");
        }
        {
            auto [e, g] = makeTrap(0.f);
            const float before = e.hp;
            check(trapSnaps(g, e, halfW, drawH) &&
                      e.hp == before - TRAP_DAMAGE &&
                      e.stunTimer == TRAP_STUN_SEC && e.hitFlash > 0.f,
                  "an overlapping trap wounds, flash-marks and pins the body");
        }
        {
            // The elite is tougher, not trap-immune: the same snap applies.
            auto [e, g] = makeTrap(0.f);
            e.id = ELITE_ID_BIT | 1u;
            e.hp = enemyMaxHp(e.id);
            const float before = e.hp;
            check(trapSnaps(g, e, halfW, drawH) &&
                      e.hp == before - TRAP_DAMAGE &&
                      e.stunTimer == TRAP_STUN_SEC,
                  "the elite is pinned and wounded by a trap like any body");
        }
        {
            auto [e, g] = makeTrap(0.f);
            e.hp = 1.f;
            check(trapSnaps(g, e, halfW, drawH) && e.hp <= 0.f,
                  "a wounded body can die on the jaws (damage is not capped)");
        }

        // ── Stun gate: while pinned the body neither moves nor bites, and
        //    the timer counts down; once it expires the body resumes. The
        //    enemy is placed ON the player with attackCd 0, so the ONLY thing
        //    that can keep the first bite away is the stun gate itself.
        {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = 7;
            e.x = kPX;
            e.y = kPY - drawH * 0.5f;
            e.hp = enemyMaxHp(7);
            e.alive = true;
            e.alerted = true;
            e.attackCd = 0.f;
            e.stunTimer = TRAP_STUN_SEC;
            const float startY = e.y;
            float heldDmg = 0.f;
            for (int i = 0; i < 10; ++i)
                heldDmg += updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                         false, 0, 0, 0.f, 1.f, false, kNoFire);
            check(heldDmg == 0.f && e.y == startY &&
                      e.stunTimer < TRAP_STUN_SEC && e.stunTimer > 0.f &&
                      !e.moving && e.frame == Frame::Idle,
                  "a pinned body idles: no chase, no bite, timer draining");
            float resumed = 0.f;
            for (int i = 0; i < 180 && resumed == 0.f; ++i)
                resumed += updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                         false, 0, 0, 0.f, 1.f, false, kNoFire);
            check(e.stunTimer == 0.f && resumed > 0.f,
                  "the hold expires and the body bites again");
        }
    }

    // ── 9. Fire-fearing bodies: the light bodies walk AROUND a burning
    //    patch, the heavy bodies march through it, and a body already in
    //    fire is never caged. One scene, one patch, four probes. The patch
    //    sits squarely in the shambler's lane from x=100 to the player, so
    //    "avoid" and "walk round it" are both forced rather than lucky. ──
    {
        GroundItem patch;
        patch.type = ItemType::Molotov;
        patch.x = 200.f; // centre (213,413), radius 60 — right across the
        patch.y = 400.f; // hazard lane of room (0,0), not Safe, not walled
        patch.durability = MOLOTOV_START_DUR;
        const std::vector<GroundItem> fire{patch};
        const float fcx = patch.x + ITEM_BOX * 0.5f;
        const float fcy = patch.y + ITEM_BOX * 0.5f;
        const float frad = MOLOTOV_PATCH_RADIUS;
        const auto touches = [&](const Enemy& e) {
            return boxTouchesCircle(e.x - halfW, e.y, e.x + halfW,
                                    e.y + drawH, fcx, fcy, frad);
        };
        // A fresh chaser in that lane: noon, no torch, danger 1 — the
        // baseline step, so every number below is about FIRE and nothing
        // else. roomChanged is false: `alerted` is set by hand and the
        // release-then-alert block must not touch it.
        const auto makeChaser = [&](unsigned id) {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = id;
            e.x = 100.f;
            e.y = 400.f;
            e.hp = enemyMaxHp(id);
            e.alive = true;
            e.alerted = true;
            e.attackCd = ENEMY_FIRST_HIT_DELAY;
            e.rng = id | 1u;
            return foes;
        };
        const auto step = [&](std::vector<Enemy>& foes) {
            updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                          /*roomChanged=*/false, 0, 0, 0.f, 1.f, false, fire);
        };

        // (a) Who fears it. The two light bodies shy away; the two HEAVY
        //     ones do not — that asymmetry is the molotov's whole point:
        //     the body you most want to stop is the one that keeps coming.
        check(enemyFearsFire(idSham), "shambler fears fire");
        check(enemyFearsFire(idRun), "runner fears fire");
        check(!enemyFearsFire(idBrute), "brute does NOT fear fire");
        check(!enemyFearsFire(idSham | ELITE_ID_BIT),
              "elite does NOT fear fire (elite check comes first)");

        // (b) A shambler never sets foot in the patch — and does not stall
        //     at the edge either: the sidestep takes it round the far side.
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            bool everIn = false, round = false;
            for (int i = 0; i < 600 && !everIn; ++i) {
                step(foes);
                if (touches(foes[0]))
                    everIn = true;
                if (foes[0].x > fcx + frad)
                    round = true;
            }
            check(!everIn,
                  "a fire-shy chaser NEVER steps into the burning circle");
            check(round,
                  "…and it walks round it instead of stalling at the edge");
        }

        // (c) A brute ignores the list entirely: straight through, paying
        //     the burn it would take in the real loop (updateFirePatches).
        {
            std::vector<Enemy> foes = makeChaser(idBrute);
            bool everIn = false, past = false;
            for (int i = 0; i < 600 && !past; ++i) {
                step(foes);
                if (touches(foes[0]))
                    everIn = true;
                if (foes[0].x > fcx + frad)
                    past = true;
            }
            check(everIn, "a brute walks straight INTO the burning circle");
            check(past, "…and out the other side (fire stops nothing heavy)");
        }

        // (d) Already inside is free: a body standing in fire is never
        //     caged by it — it walks out the far side. Same rule as the
        //     player-body gate (backing off is always allowed).
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            foes[0].x = fcx; // box centred on the patch: fully inside
            foes[0].y = fcy - drawH * 0.5f;
            check(touches(foes[0]), "fixture: the body starts inside the fire");
            bool out = false;
            for (int i = 0; i < 600 && !out; ++i) {
                step(foes);
                if (!touches(foes[0]) && foes[0].x > fcx)
                    out = true;
            }
            check(out,
                  "a body already in fire walks out — fire never cages its victim");
        }

        // (e) A wanderer whose HELD roll points into the fire stands still
        //     until the roll rerolls (0.6..2.6 s), rather than stepping in.
        //     wanderC/wanderR/wanderTimer are the held-roll state, so the
        //     direction is pinned instead of left to the RNG.
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            Enemy& e = foes[0];
            e.alerted = false; // wander, not chase
            // One pixel outside the circle (box edge at radius + 1), so the
            // very first 2.5 px step would cross it. Both coordinates come
            // from halfW/drawH rather than a magic number, so a re-sized
            // sprite can't silently move the fixture out of the danger.
            e.x = fcx - frad - halfW - 1.f;
            e.y = fcy - drawH * 0.5f;
            e.wanderC = 1;     // held direction: straight right, into it
            e.wanderR = 0;
            e.wanderTimer = 2.5f; // outlasts this whole probe: no reroll
            const float startX = e.x;
            for (int i = 0; i < 60; ++i)
                step(foes);
            check(e.x == startX && !touches(e),
                  "a wanderer whose held roll points into fire simply stands");
        }
    }

    // ── 10. Rattles: while the can rings, the RINGING POINT is where an
    //    alerted LIGHT body walks, it deals no contact damage, and it
    //    resumes the chase on expiry — while a heavy body reads straight
    //    past the stamp and the fire-shy walk still applies to the diverted
    //    step. Game::throwRattle (the writer, room/alert/partition rules)
    //    is the items gate's job; this gate owns the AI half, so the stamp
    //    is set by hand. Every fixture sits on the proven y=400 lane of
    //    room (0,0) — Hazard, not Safe, so contact damage is real. ──
    {
        const auto makeChaser = [&](unsigned id) {
            std::vector<Enemy> foes(1);
            Enemy& e = foes[0];
            e.id = id;
            e.x = 100.f;
            e.y = 400.f;
            e.hp = enemyMaxHp(id);
            e.alive = true;
            e.alerted = true;
            e.attackCd = ENEMY_FIRST_HIT_DELAY;
            e.rng = id | 1u;
            return foes;
        };
        const auto step = [&](std::vector<Enemy>& foes,
                              const std::vector<GroundItem>& fire) {
            return updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                 /*roomChanged=*/false, 0, 0, 0.f, 1.f, false,
                                 fire);
        };

        // (a) Who falls for it. The same partition as fire, behind ONE rule
        //     (enemyIsHeavyBody) — so "the heavy bodies shrug off what you
        //     throw" can never hold for one tool and not the other.
        check(enemyFearsFire(idSham) && enemyFearsFire(idRun) &&
                  !enemyFearsFire(idBrute) &&
                  !enemyFearsFire(idSham | ELITE_ID_BIT),
              "fire split: the two light bodies fear it, the two heavy ones "
              "don't (unchanged)");
        check(enemyFallsForRattle(idSham) && enemyFallsForRattle(idRun) &&
                  !enemyFallsForRattle(idBrute) &&
                  !enemyFallsForRattle(idSham | ELITE_ID_BIT),
              "rattle split: the two light bodies fall for it, the two heavy "
              "ones don't");
        check(enemyFearsFire(idSham) == enemyFallsForRattle(idSham) &&
                  enemyFearsFire(idBrute) == enemyFallsForRattle(idBrute) &&
                  enemyFearsFire(idSham | ELITE_ID_BIT) ==
                      enemyFallsForRattle(idSham | ELITE_ID_BIT),
              "both field tricks read the ONE heavy-body partition");

        // (b) A diverted chaser walks to the NOISE and STANDS on it, with
        //     the player far behind it: a chase would have turned it round
        //     instead. The noise is placed DUE WEST at this body's own
        //     centre height, so the whole walk is the proven y=400 lane.
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            Enemy& e = foes[0];
            e.x = 350.f; // east of the noise, west of the player
            e.divertTimer = 60.f;
            e.divertX = 110.f;
            e.divertY = e.y + drawH * 0.5f; // due west, no vertical move
            for (int i = 0; i < 600 && e.divertTimer > 0.f; ++i)
                step(foes, kNoFire);
            check(e.x > 110.f && e.x <= 110.f + RATTLE_ARRIVE_PX,
                  "a diverted chaser walks all the way to the ringing point");
            check(e.y == 400.f,
                  "…along its own lane (only the target changed, not the "
                  "wall rules)");
            check(e.x < kPX - 200.f,
                  "…and stops nowhere near the player — a chase would have "
                  "turned it round");
            check(!e.moving && e.divertTimer > 0.f,
                  "STANDING on the point while the countdown keeps running");
        }

        // (c) No bite while the ring is up, bite back the moment it stops —
        //     A/B/A on ONE body in contact, so the refusal can only come
        //     from the diversion (the first probe is the fixture proof: with
        //     no stamp this same frame IS a bite).
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            Enemy& e = foes[0];
            e.x = kPX; // boxes coincide: touching, no wall between centres
            e.y = kPY;
            e.divertX = e.x; // noise under its own feet: it stands there
            e.divertY = e.y + drawH * 0.5f;
            e.divertTimer = 0.f;
            e.attackCd = 0.f;
            check(step(foes, kNoFire) > 0.f,
                  "fixture: in contact with no stamp, the bite lands");
            e.divertTimer = 60.f;
            e.attackCd = 0.f;
            check(step(foes, kNoFire) == 0.f,
                  "with the ring up the SAME contact deals no damage");
            e.divertTimer = 0.f;
            e.attackCd = 0.f;
            check(step(foes, kNoFire) > 0.f,
                  "…and the frame the ring stops, it bites again");
        }

        // (d) The countdown is decremented every frame and the chase
        //     resumes on the very frame it reaches 0 (the stamp stands on
        //     its own spot meanwhile, so nothing else moves during the
        //     countdown and the turn-around is unambiguous).
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            Enemy& e = foes[0];
            e.divertTimer = 3.f * kDt;
            e.divertX = e.x;
            e.divertY = e.y + drawH * 0.5f;
            int frames = 0;
            while (e.divertTimer > 0.f && frames < 600) {
                step(foes, kNoFire);
                ++frames;
            }
            check(frames < 600 && e.divertTimer == 0.f,
                  "the ringing countdown runs down to exactly 0");
            const float x0 = e.x;
            step(foes, kNoFire);
            check(e.x > x0,
                  "…and the body chases the PLAYER again on the next frame");
        }

        // (e) The heavy bodies read straight past the stamp: a brute walks
        //     at the player with the ring blaring and still bites — the
        //     immunity lives at the READ site, so it cannot be lost by a
        //     caller that forgets to filter.
        {
            std::vector<Enemy> foes = makeChaser(idBrute);
            Enemy& e = foes[0];
            e.divertTimer = 60.f;
            e.divertX = 30.f; // the noise is BEHIND it, the player ahead
            e.divertY = e.y + drawH * 0.5f;
            const float x0 = e.x;
            for (int i = 0; i < 30; ++i)
                step(foes, kNoFire);
            check(e.x > x0 && e.divertTimer > 0.f,
                  "a brute with a stamp still walks at the PLAYER");
            e.x = kPX;
            e.y = kPY;
            e.attackCd = 0.f;
            check(step(foes, kNoFire) > 0.f,
                  "…and a brute still bites while the ring is up");
        }

        // (f) The stamp only redirects a CHASE: a wanderer whose held roll
        //     says "stand" stands, even with a ringing point on the far side
        //     of the room (the diversion is applied inside the `chasing`
        //     branch only).
        {
            std::vector<Enemy> foes = makeChaser(idSham);
            Enemy& e = foes[0];
            e.alerted = false;  // wander, not chase
            e.wanderC = 0;      // held roll: stand still
            e.wanderR = 0;
            e.wanderTimer = 60.f; // no reroll during this probe
            e.divertTimer = 60.f;
            e.divertX = 350.f; // a real distance away: it WOULD have to move
            e.divertY = e.y + drawH * 0.5f;
            const float x0 = e.x, y0 = e.y;
            for (int i = 0; i < 60; ++i)
                step(foes, kNoFire);
            check(e.x == x0 && e.y == y0,
                  "the stamp never moves a wanderer (only a chase is "
                  "redirected)");
        }

        // (g) Fire-shy still applies to the DIVERTED step: the patch sits
        //     squarely between this body and its ringing point, so "walk to
        //     the noise" and "never enter the fire" can only both hold by
        //     going round it — and the noise is 290 px from the player, so
        //     the finish line proves the target was the noise at all.
        {
            GroundItem patch;
            patch.type = ItemType::Molotov;
            patch.x = 200.f; // centre (213,430), radius 60 — right across
            patch.y = 400.f; // the lane between x=350 and the noise
            patch.durability = MOLOTOV_START_DUR;
            const std::vector<GroundItem> fire{patch};
            const float fcx = patch.x + ITEM_BOX * 0.5f;
            const float fcy = patch.y + ITEM_BOX * 0.5f;
            const float frad = MOLOTOV_PATCH_RADIUS;
            std::vector<Enemy> foes = makeChaser(idSham);
            Enemy& e = foes[0];
            e.x = 350.f;
            e.divertTimer = 120.f; // outlasts the whole probe
            e.divertX = 110.f;
            e.divertY = e.y + drawH * 0.5f;
            bool everIn = false;
            for (int i = 0; i < 600 && !everIn; ++i) {
                step(foes, fire);
                if (boxTouchesCircle(e.x - halfW, e.y, e.x + halfW,
                                     e.y + drawH, fcx, fcy, frad))
                    everIn = true;
            }
            check(!everIn,
                  "a diverted fire-shy body NEVER steps into the burning "
                  "circle");
            check(e.x > 110.f && e.x <= 110.f + RATTLE_ARRIVE_PX,
                  "…and still reaches the ringing point the other side of it");
            check(boxTouchesCircle(e.x - halfW, e.y, e.x + halfW, e.y + drawH,
                                   fcx, fcy, frad) == false &&
                      e.x + halfW < fcx - frad,
                  "…by walking ROUND it, not through");
        }
    }

    if (fails == 0)
        std::printf("[night] PASS (speed/alert-invariance/mercy/cadence/"
                    "safe-heal/dusk-hint-window/night-drops/"
                    "survival-economy+dehydration/rest-until-dawn/"
                    "midnight-horde/bear-trap/campfire-unmarked/"
                    "fire-avoidance/rattle-diversion "
                    "asserted at noon, dusk and midnight)\n");
    else
        std::printf("[night] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
