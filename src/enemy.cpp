#include "enemy.hpp"

#include "district.hpp"
#include "world.hpp"

#include <SFML/System/Vector2.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

constexpr float SIM_RANGE = 2400.f; // ~3 rooms: chase/attack window

// Would a step of (sx, sy) put this body's box into a burning patch it does
// NOT already touch? "Already inside" is free in BOTH directions: a body
// standing in fire may back out, walk deeper or cross it — fire never traps
// the victim it already holds (the same rule as the player-body gate). Only
// NEW entry is refused, so a patch you are inside never becomes a cage.
// `l/t/r/b` is the box BEFORE the step. On a hit the centre of the patch
// that blocked is written to hitCx/hitCy (the sidestep uses it to pick the
// way AROUND); they are untouched on a miss. Pure geometry over the caller's
// already-filtered patch list — no RNG, so the harness can pin it directly.
static bool entersFire(const std::vector<GroundItem>& patches,
                       float l, float t, float r, float b,
                       float sx, float sy, float& hitCx, float& hitCy) {
    const float nl = l + sx, nr = r + sx;
    const float nt = t + sy, nb = b + sy;
    for (const GroundItem& g : patches) {
        float cx, cy, rad;
        if (!firePatchCircle(g, cx, cy, rad))
            continue;
        const bool was = boxTouchesCircle(l, t, r, b, cx, cy, rad);
        const bool now = boxTouchesCircle(nl, nt, nr, nb, cx, cy, rad);
        if (now && !was) {
            hitCx = cx;
            hitCy = cy;
            return true; // the step would step INTO fire it wasn't in
        }
    }
    return false;
}

std::uint32_t hash32(std::uint32_t x) {
    x += 0x9E3779B9u;
    x = (x ^ (x >> 16)) * 0x85EBCA6Bu;
    x = (x ^ (x >> 13)) * 0xC2B2AE35u;
    return x ^ (x >> 16);
}

unsigned nextRng(unsigned& s) { // xorshift32 — deterministic per enemy id
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

sf::Vector2f faceVec(Dir d) {
    switch (d) {
        case Dir::Up:    return {0.f, -1.f};
        case Dir::Left:  return {-1.f, 0.f};
        case Dir::Right: return {1.f, 0.f};
        default:         return {0.f, 1.f}; // Down
    }
}

DistrictTag districtAtPx(float x, float y) {
    const int r = std::clamp(static_cast<int>(y / ROOM_PX), 0, ROOMS_N - 1) / 5;
    const int c = std::clamp(static_cast<int>(x / ROOM_PX), 0, ROOMS_N - 1) / 5;
    return district(r, c).tag;
}

} // namespace

void generateEnemies(std::vector<Enemy>& out) {
    out.clear();
    out.reserve(512);
    for (int r = 0; r < ROOMS_N; ++r) {
        for (int c = 0; c < ROOMS_N; ++c) {
            if (r == 12 && c == 12)
                continue; // spawn room: always quiet (starter kit only)
            const DistrictTag tag = district(r / 5, c / 5).tag;
            if (tag == DistrictTag::Safe)
                continue; // havens hold no zombies — rest is guaranteed

            const std::uint32_t h = hash32(static_cast<std::uint32_t>(r * 131 + c + 0xB0B5));
            int n = static_cast<int>((h >> 5) % 2u); // 0..1 normal
            if (tag == DistrictTag::Hazard)
                n += 1; // 1..2 — hazard rooms have teeth, like their loot

            for (int i = 0; i < n; ++i) {
                const std::uint32_t h1 = hash32(h + static_cast<std::uint32_t>(i) * 7919u);
                const std::uint32_t h2 = hash32(h1);
                Enemy e;
                // 31 bits on purpose: the top bit is the ELITE marker
                // (isEliteId), so a generated id must never set it.
                e.id = (h1 ^ (h2 >> 7)) & 0x7FFFFFFFu;
                // Same walkable-interior rule as loot: [100, 700) in the room.
                e.x = static_cast<float>(c) * ROOM_PX + 100.f + static_cast<float>(h1 % 600u);
                e.y = static_cast<float>(r) * ROOM_PX + 100.f + static_cast<float>(h2 % 600u);
                e.hp = enemyMaxHp(e.id); // body type's full health at birth
                e.alive = true;
                e.attackCd = ENEMY_FIRST_HIT_DELAY; // brief mercy on contact
                e.rng = e.id | 1u;
                e.wanderTimer = 0.4f + static_cast<float>(nextRng(e.rng) % 160u) / 100.f;
                out.push_back(e);
            }
        }
    }
}

// The horde is a DETERMINISTIC pack: positions come from hash32(day, i), the
// ring is around the ROOM CENTRE (not the player — the player may be hugging
// a wall, and spawning into a wall is a stuck zombie), and every spawn is
// clamped into the room's walkable interior and pushed to the centre if it
// landed on a wall/prop. All arrivals are alerted from birth: the room-entry
// rule exists to keep the world quiet, and a horde night is the opposite of
// quiet — that contrast is the event.
void spawnHorde(std::vector<Enemy>& out, float playerX, float playerY,
                int day) {
    const int roomR = std::clamp(static_cast<int>(playerY / ROOM_PX), 0, ROOMS_N - 1);
    const int roomC = std::clamp(static_cast<int>(playerX / ROOM_PX), 0, ROOMS_N - 1);
    const float cx = static_cast<float>(roomC) * ROOM_PX + ROOM_PX * 0.5f;
    const float cy = static_cast<float>(roomR) * ROOM_PX + ROOM_PX * 0.5f;

    const int n = hordeCount(day);
    out.reserve(out.size() + static_cast<std::size_t>(n) + 1u);
    for (int i = 0; i < n; ++i) {
        // Even angles + hash jitter: a ring that reads as a pack, not a
        // perfect circle, and identical on every run.
        const std::uint32_t h =
            hash32(static_cast<std::uint32_t>(day * 977 + i * 31 + 0x5EED));
        const float base = 6.28318530718f * static_cast<float>(i) /
                           static_cast<float>(n);
        const float ang = base + (static_cast<float>(h % 1000u) / 1000.f - 0.5f) * 0.45f;
        const float rad = HORDE_SPAWN_RADIUS * (0.82f + static_cast<float>((h >> 10) % 100u) / 278.f);
        Enemy e;
        e.id = (hash32(h ^ 0xABCDu) & 0x7FFFFFFFu) | (i + 1u); // never 0, never elite
        e.x = std::clamp(cx + std::cos(ang) * rad,
                         static_cast<float>(roomC) * ROOM_PX + 100.f,
                         static_cast<float>(roomC) * ROOM_PX + 700.f);
        e.y = std::clamp(cy + std::sin(ang) * rad,
                         static_cast<float>(roomR) * ROOM_PX + 100.f,
                         static_cast<float>(roomR) * ROOM_PX + 700.f);
        if (isWallAt(e.x, e.y + SPRITE_PX * 0.5f)) { // a prop, not the player's room rim
            e.x = cx;
            e.y = cy;
        }
        e.hp = enemyMaxHp(e.id); // horde rank-and-file are mixed body types too
        e.alive = true;
        e.alerted = true; // the pack already knows where you are
        e.attackCd = ENEMY_FIRST_HIT_DELAY;
        e.rng = e.id | 1u;
        e.wanderTimer = 0.4f;
        out.push_back(e);
    }

    // The elite: one per horde, spawned opposite the player's position in the
    // room so it wades through its pack. Its id carries ELITE_ID_BIT, so hp
    // (× HORDE_ELITE_HP_MULT), draw scale and loot all derive from it.
    Enemy boss;
    boss.id = (hash32(static_cast<std::uint32_t>(day * 7919 + 0xB055)) &
               0x7FFFFFFFu) | ELITE_ID_BIT;
    const float dx = playerX - cx, dy = playerY - cy;
    const float dlen = std::sqrt(dx * dx + dy * dy);
    const float ox = (dlen > 1.f) ? -dx / dlen : 0.f;
    const float oy = (dlen > 1.f) ? -dy / dlen : -1.f;
    boss.x = std::clamp(cx + ox * 190.f,
                        static_cast<float>(roomC) * ROOM_PX + 100.f,
                        static_cast<float>(roomC) * ROOM_PX + 700.f);
    boss.y = std::clamp(cy + oy * 190.f,
                        static_cast<float>(roomR) * ROOM_PX + 100.f,
                        static_cast<float>(roomR) * ROOM_PX + 700.f);
    if (isWallAt(boss.x, boss.y + SPRITE_PX * 0.5f)) {
        boss.x = cx;
        boss.y = cy;
    }
    boss.hp = enemyMaxHp(boss.id);
    boss.alive = true;
    boss.alerted = true;
    boss.attackCd = ENEMY_FIRST_HIT_DELAY * 2.f; // a moment to see it coming
    boss.rng = boss.id | 1u;
    boss.wanderTimer = 0.4f;
    out.push_back(boss);
}

// ── Airdrop guards ────────────────────────────────────────────────────────
// The contract lives in enemy.hpp (haven rule, exact-id identity, born alert);
// this is the mechanics: three pure pieces over the DAY alone — no Game state,
// no latch, no saved flag — which is exactly what lets a fresh run, a second
// visit and a load all post the same pack without anything to disagree about.

bool airdropGuarded(int day) {
    if (day <= 0)
        return false; // no crate, no guard duty
    const sf::Vector2f p = airdropPos(day);
    const int r = std::clamp(static_cast<int>(p.y / ROOM_PX), 0, ROOMS_N - 1);
    const int c = std::clamp(static_cast<int>(p.x / ROOM_PX), 0, ROOMS_N - 1);
    // The SAME predicate generateEnemies uses to keep havens empty: a crate
    // landing in a Safe district must not smuggle bodies into a district that
    // has already promised the player none. Those days are the free drops —
    // that is what a haven MEANS, and rule 2 forbids inventing a new cost
    // where the world promises safety.
    return district(r / 5, c / 5).tag != DistrictTag::Safe;
}

unsigned airdropGuardId(int day, int i) {
    // 31 bits on purpose: the top bit is the ELITE marker, so a sentry must
    // never set it. | 1 keeps the id non-zero (an all-default Enemy has id 0).
    unsigned s = (hash32(static_cast<std::uint32_t>(day) * 7919u +
                         static_cast<std::uint32_t>(i) * 131u + 0xA1D0u) &
                  0x7FFFFFFFu) | 1u;
    // Re-roll until the id reads Brute. enemyVariant is an avalanche over the
    // id, so the body cannot be COMPUTED — but it can be searched for, and
    // the search is pure uint32 arithmetic, so it terminates on the same id
    // on every platform and build. One id in ten lands in the Brute band, so
    // 512 tries makes a miss negligible; the content gate walks every day of
    // the run and fails the moment one exists.
    for (int k = 0; k < 512 && enemyVariant(s) != EnemyVariant::Brute; ++k)
        s = (hash32(s) & 0x7FFFFFFFu) | 1u;
    return s;
}

void spawnAirdropGuards(std::vector<Enemy>& out, int day) {
    if (!airdropGuarded(day))
        return; // haven day: no bodies in a Safe district, crate or not

    const sf::Vector2f crate = airdropPos(day);
    const int roomR =
        std::clamp(static_cast<int>(crate.y / ROOM_PX), 0, ROOMS_N - 1);
    const int roomC =
        std::clamp(static_cast<int>(crate.x / ROOM_PX), 0, ROOMS_N - 1);
    const float baseX = static_cast<float>(roomC) * ROOM_PX;
    const float baseY = static_cast<float>(roomR) * ROOM_PX;

    // Post 0 stands on the crate's own doorstep; every later post is a fixed
    // step further into the room FROM THE PREVIOUS ONE, jittered by at most a
    // quarter of that step. Deriving them chain-wise (instead of giving each
    // its own polar coordinates) is what makes "the pair never stacks"
    // arithmetic rather than luck: 120×50 px of offset with ±25/±20 of jitter
    // leaves ≥ 95 px on the x component alone, whatever the day hashes to.
    constexpr float DEG = 3.14159265358979323846f / 180.f;
    float px = 0.f, py = 0.f;
    for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i) {
        const std::uint32_t h =
            hash32(static_cast<std::uint32_t>(day) * 7919u +
                   static_cast<std::uint32_t>(i) * 131u + 0x5EEDu);
        float x, y;
        if (i == 0) {
            // Down-LEFT into the room (screen y grows downward): the crate
            // owns the top-right corner, so the sentries face the way you
            // come in rather than the wall behind them.
            const float ang = (110.f + static_cast<float>(h % 16u) - 7.f) * DEG;
            const float rad = 110.f + static_cast<float>((h >> 5) % 31u);
            x = crate.x + std::cos(ang) * rad;
            y = crate.y + std::sin(ang) * rad;
        } else {
            x = px - 120.f + static_cast<float>((h >> 3) % 51u) - 25.f;
            y = py - 50.f + static_cast<float>((h >> 9) % 41u) - 20.f;
        }
        // The same walkable band every generator clamps into: it keeps the
        // body off the rim AND — because the crate sits at local x 752 —
        // clear of the crate's own box, since a post never reaches x > 700
        // while the box starts at 752.
        px = std::clamp(x, baseX + 100.f, baseX + 700.f);
        py = std::clamp(y, baseY + 100.f, baseY + 700.f);

        // Identity first: a sentry already in the list is NEVER posted twice,
        // and a KILLED one is still in the list (corpses are not erased), so
        // "once posted, that pack exists for the rest of the day" falls out
        // of the id check with no latch and no save field.
        const unsigned id = airdropGuardId(day, i);
        bool posted = false;
        for (const Enemy& e : out)
            if (e.id == id) {
                posted = true;
                break;
            }
        if (posted)
            continue;

        Enemy e;
        e.id = id;
        e.x = px;
        e.y = py;
        e.hp = enemyMaxHp(e.id); // the Brute table's health, at birth
        e.alive = true;
        e.alerted = true; // a sentry you must wake up is not guarding
        e.attackCd = ENEMY_FIRST_HIT_DELAY;
        e.rng = e.id | 1u;
        e.wanderTimer = 0.4f + static_cast<float>(nextRng(e.rng) % 160u) / 100.f;
        out.push_back(e);
    }
}

int airdropGuardsLeft(const std::vector<Enemy>& enemies, int day) {
    // The schedule first: no crate, or a crate that dropped into a haven,
    // posts nobody — so neither can ever read as "guarded", even if a body
    // from some other day happened to carry the id (the defensive half of
    // the contract: this function is the ONLY thing the UI trusts).
    if (day <= 0 || !airdropGuarded(day))
        return 0;

    // The ids once, outside the loop: a frame walks the whole enemy list
    // (both surfaces call this), so hashing per body would re-run the
    // Brute re-roll a few hundred times for nothing.
    unsigned ids[AIRDROP_GUARD_COUNT];
    for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i)
        ids[i] = airdropGuardId(day, i);

    // Counted, not latched: the pack's state IS the enemy list — alive
    // bodies mean a standing fight, corpses (same ids, alive == false) mean
    // it was cleared, no bodies at all means the reveal has not happened
    // yet. That last case reads 0 on purpose: the surfaces show what the
    // world holds, they do not pre-announce a room nobody has walked into
    // (the same reveal-not-simulate rule the spawn itself follows).
    int left = 0;
    for (const Enemy& e : enemies) {
        if (!e.alive)
            continue; // a corpse keeps its id but not its watch
        for (int i = 0; i < AIRDROP_GUARD_COUNT; ++i)
            if (e.id == ids[i]) {
                ++left;
                break;
            }
    }
    return left;
}

float updateEnemies(std::vector<Enemy>& enemies,
                    float playerX, float playerY,
                    float halfW, float drawH, float dt,
                    bool roomChanged, int roomR, int roomC,
                    float night, float danger, bool lit,
                    const std::vector<GroundItem>& firePatches) {
    // Runtime bite marks last exactly one frame. Clear EVERY enemy before
    // the SIM_RANGE skip: a body that walked out of range must not keep last
    // frame's mark alive and re-open the same wound every frame.
    for (Enemy& e : enemies)
        e.bitThisFrame = false;
    // ── Room-entry alerting — runs FIRST, before the per-enemy SIM_RANGE
    //    skip below, so the release reaches EVERY zombie (an alerted zombie
    //    is always in the player's room ≈ ≤1131 px away and never hits that
    //    skip, but a release must not depend on that). One code path: on a
    //    room change, release ALL, then alert the alive zombies physically
    //    located in the newly-entered room (进格惊动本格僵尸). This single
    //    branch also implements the "leave the room" and "enter Safe
    //    district" releases — a Safe district spawns no zombies, so the
    //    re-alert set there is empty. Frames without a room change touch
    //    nothing: standing or moving inside one room attracts nobody new.
    //    NIGHT-INVARIANT: `night` never touches this block — the room-entry
    //    wake set and the never-decays-while-staying rule are identical at
    //    noon and at midnight. ──
    if (roomChanged) {
        for (Enemy& e : enemies)
            e.alerted = false; // release first — leaving the room lets go
        for (Enemy& e : enemies) {
            if (!e.alive)
                continue;
            const int er =
                std::clamp(static_cast<int>(e.y / ROOM_PX), 0, ROOMS_N - 1);
            const int ec =
                std::clamp(static_cast<int>(e.x / ROOM_PX), 0, ROOMS_N - 1);
            if (er == roomR && ec == roomC)
                e.alerted = true; // …then alert the entered room's zombies
        }
    }

    const float pcx = playerX;
    const float pcy = playerY + drawH * 0.5f;
    // Safe-zone inviolability: standing in a haven means no contact damage
    // at all — zombies massing at the doorway can snarl but not bite.
    const bool playerSafe = districtAtPx(playerX, playerY) == DistrictTag::Safe;
    // The player's box — x is the CENTRE, y the TOP (player_sprites.hpp
    // anchor: [x±halfW] × [y, y+drawH]). One definition, shared by the
    // contact test below and the penetration cap in the step block, so the
    // two can never drift apart.
    const float pl = playerX - halfW, pr = playerX + halfW;
    const float pt = playerY, pb = playerY + drawH;
    // Night buff (darkness()-lerped): step × NIGHT_ENEMY_SPEED_MULT at
    // midnight — 150 → 195 px/s, still below the player's 312 sprint so a
    // chase can always be broken off. night = 0 multiplies by exactly 1.0,
    // so daylight steps ENEMY_SPEED * dt bit-identically to before.
    // The cap is what keeps a long run HARD rather than impossible: even at
    // DANGER_MAX with the torch held, the chased step stays under MOVE_SPEED ×
    // MC_SPRINT_FACTOR, so a sprint always breaks the chase (static_assert
    // below). `lit` is the ONLY new pressure and it is the player's own
    // choice: shut the torch (switch slots, or let it burn out) and the step
    // is the one it was before. It multiplies EVERY moving zombie below —
    // wanderers too, not just chasers — because the whole point is that the
    // light is seen from across the room.
    // The worst SHAMBLER can build must stay UNDER the cap, so adding the
    // variant layer leaves the established chase bit-identical; the cap must
    // however BIND the runner at that same worst case (otherwise it is dead
    // code); and the cap itself must stay under the sprint, or a long run
    // becomes unwinnable instead of hard.
    static_assert(ENEMY_SPEED * NIGHT_ENEMY_SPEED_MULT * DANGER_MAX *
                          TORCH_NIGHT_SPEED_MULT <=
                      ENEMY_CHASE_SPEED_CAP,
                  "the baseline worst case must not be capped");
    static_assert(ENEMY_SPEED * NIGHT_ENEMY_SPEED_MULT * DANGER_MAX *
                          TORCH_NIGHT_SPEED_MULT * ENEMY_RUNNER_SPEED_MULT >
                      ENEMY_CHASE_SPEED_CAP,
                  "the cap must actually bind a runner at the worst case");
    static_assert(ENEMY_CHASE_SPEED_CAP < MOVE_SPEED * MC_SPRINT_FACTOR,
                  "the chase cap must stay below the player's sprint");
    // lit multiplies only through `night`, so at night = 0 it is exactly 1.0
    // (IEEE ×1.0 is a no-op) and daylight steps are bit-identical regardless.
    const float litMul = lit ? (1.f + night * (TORCH_NIGHT_SPEED_MULT - 1.f))
                              : 1.f;
    const float baseSpeedMul =
        (1.f + night * (NIGHT_ENEMY_SPEED_MULT - 1.f)) * danger * litMul;

    float damage = 0.f;
    for (Enemy& e : enemies) {
        if (!e.alive)
            continue;
        const float ecx = e.x;
        const float ecy = e.y + drawH * 0.5f;
        const float dx = pcx - ecx;
        const float dy = pcy - ecy;
        const float d2 = dx * dx + dy * dy;
        if (d2 > SIM_RANGE * SIM_RANGE)
            continue; // frozen far away: one squared-distance check, done

        // ── Bear-trap hold. A snapped body neither chases nor bites while
        //    the jaws are closed; it idles on the trap and takes hits. The
        //    hold is runtime-only (stunTimer is never serialized), so a load
        //    frees the body exactly like a fresh spawn. Decrementing BEFORE
        //    the early-out means the frame the timer reaches 0 still idles —
        //    the body resumes on the NEXT frame, which keeps the pinned
        //    duration deterministic instead of dt-dependent. ──
        if (e.stunTimer > 0.f) {
            e.stunTimer = std::max(0.f, e.stunTimer - dt);
            e.moving = false;
            e.frame = Frame::Idle;
            e.animTimer = 0.f;
            e.hitFlash = std::max(0.f, e.hitFlash - dt);
            continue;
        }

        // ── Rattle diversion: while the can rings, the RINGING POINT is
        //    where this body is going and it does not bite (see the attack
        //    gate below). The countdown is decremented BEFORE the movement
        //    decision — same ordering as stunTimer above — so the frame that
        //    hits 0 already resumes the chase and the pinned duration stays
        //    deterministic instead of dt-dependent. The body-type gate is
        //    read HERE as well as at the throw: the stamp only says "the
        //    noise is over there", and a heavy body does not care, so the
        //    immunity never depends on the single caller that writes the
        //    field. Fire avoidance below reads the same dc/dr, so a
        //    diverted fire-shy body still walks the noise AROUND a patch. ──
        if (e.divertTimer > 0.f)
            e.divertTimer = std::max(0.f, e.divertTimer - dt);
        const bool diverted =
            e.divertTimer > 0.f && enemyFallsForRattle(e.id);

        // Per-body step. The cap is >= the shambler's unscaled worst case,
        // so for a shambler this is exactly the pre-variant expression; it
        // only starts biting for runners at night/danger/torch extremes.
        const float chaseSpeed =
            std::min(ENEMY_SPEED * baseSpeedMul * enemySpeedMul(e.id),
                     ENEMY_CHASE_SPEED_CAP);
        const float step = chaseSpeed * dt;

        // ── Decide movement: ALERTED zombies chase, everyone else wanders ──
        //    (the old per-frame sight check is gone — `alerted` is set only
        //    by the room-change block at the top of this function).
        //    Wander rolls a direction every 0.6..2.6 s and HOLDS it until
        //    the timer runs out (all state lives in wanderC/wanderR, so
        //    any two identical simulations stay bit-identical).
        int dc = 0, dr = 0;
        const bool chasing = e.alerted;
        // Where a chaser walks THIS frame: the ringing point while the
        // rattle lasts, the player's live position otherwise — the
        // undiverted expression is literally the old dx/dy again, so a
        // chase nobody interrupted stays bit-for-bit unchanged.
        const float tx = diverted ? e.divertX : pcx;
        const float ty = diverted ? e.divertY : pcy;
        if (chasing) {
            const float tdx = tx - ecx;
            const float tdy = ty - ecy;
            // Arrived at the noise: STAND on it. Targeting by the sign of
            // the offset alone would flip every frame a step overshoots and
            // shuffle the body across the point forever — the exact jitter
            // trap the fire sidestep documents — so the arrival radius is
            // explicit (RATTLE_ARRIVE_PX > one frame's step).
            const bool arrived =
                diverted && tdx * tdx + tdy * tdy <=
                               RATTLE_ARRIVE_PX * RATTLE_ARRIVE_PX;
            if (!arrived) {
                if (std::fabs(tdx) > std::fabs(tdy))
                    dc = tdx > 0.f ? 1 : -1; // dominant axis, like the player
                else
                    dr = tdy > 0.f ? 1 : -1;
            }
        } else {
            e.wanderTimer -= dt;
            if (e.wanderTimer <= 0.f) {
                const unsigned roll = nextRng(e.rng) % 5u; // 4 = stand still
                dc = (roll == 0) ? -1 : (roll == 1) ? 1 : 0;
                dr = (roll == 2) ? -1 : (roll == 3) ? 1 : 0;
                e.wanderC = dc;
                e.wanderR = dr;
                e.wanderTimer = 0.6f + static_cast<float>(nextRng(e.rng) % 200u) / 100.f;
            } else {
                dc = e.wanderC;
                dr = e.wanderR;
            }
        }

        // ── Fire avoidance: a fire-FEARING body refuses a step whose result
        //    would ENTER a burning patch it is not already in. Only new
        //    entry is blocked — already-inside bodies move freely, so a
        //    patch never cages whoever is standing in it. A refused CHASER
        //    flips to the perpendicular axis, choosing the side that takes
        //    it AROUND the patch (away from the patch's centre — the
        //    shortest way round). The side is derived from the GEOMETRY,
        //    never from the player's offset: following `dy` would re-pick
        //    the side every frame and jitter the body on the spot instead
        //    of walking it round the corner. If both sides are refused it
        //    stands. A refused WANDERER simply stands (its roll rerolls
        //    within 0.6..2.6 s). Heavy bodies (brute/elite) never get here —
        //    they march through and pay the burn. Geometry is the ONE shared
        //    boxTouchesCircle, so the avoided circle is the drawn and the
        //    damaging circle. ──
        if ((dc != 0 || dr != 0) && !firePatches.empty() &&
            enemyFearsFire(e.id)) {
            const float bl = e.x - halfW, br = e.x + halfW;
            const float bt = e.y, bb = e.y + drawH;
            const float bcx = (bl + br) * 0.5f, bcy = (bt + bb) * 0.5f;
            float hitCx = 0.f, hitCy = 0.f;
            const auto blocked = [&](float sx, float sy) {
                return entersFire(firePatches, bl, bt, br, bb, sx, sy,
                                  hitCx, hitCy);
            };
            // Sidestep: step across on the axis that was refused, on the
            // side of the blocking patch furthest from this body's centre.
            // If THAT side is refused too, try the other one; if both are,
            // stand (dc/dr both 0).
            const auto stepAcrossX = [&] {
                dc = bcx > hitCx ? 1 : -1;
                if (blocked(static_cast<float>(dc) * step, 0.f))
                    dc = -dc;
                if (blocked(static_cast<float>(dc) * step, 0.f))
                    dc = 0;
            };
            const auto stepAcrossY = [&] {
                dr = bcy > hitCy ? 1 : -1;
                if (blocked(0.f, static_cast<float>(dr) * step))
                    dr = -dr;
                if (blocked(0.f, static_cast<float>(dr) * step))
                    dr = 0;
            };
            if (dc != 0 && blocked(static_cast<float>(dc) * step, 0.f)) {
                dc = 0;
                if (chasing)
                    stepAcrossY();
            }
            if (dr != 0 && blocked(0.f, static_cast<float>(dr) * step)) {
                dr = 0;
                if (chasing)
                    stepAcrossX();
            }
        }

        e.moving = (dc != 0 || dr != 0);
        if (e.moving) {
            if (dc != 0)      e.dir = dc > 0 ? Dir::Right : Dir::Left;
            else if (dr != 0) e.dir = dr > 0 ? Dir::Down : Dir::Up;
        }

        // ── Step with the player's wall rules; havens are off-limits, and
        //    the zombie's ENTIRE box stays inside its own room — no door,
        //    no gap (zombies can never enter another room). The box-lock is
        //    what stops them creeping through doorways (walls already block
        //    the rest); at a gap the box stops flush with the threshold,
        //    never poking into the neighbouring room. The player's body is
        //    a gate too: a step may not deepen this-axis box overlap past
        //    ENEMY_PLAYER_MAX_OVERLAP, but a step that REDUCES the current
        //    overlap always passes — a player who walks into a zombie must
        //    never trap it, and the zombie can always back out. Only one
        //    axis moves per frame (chase = dominant axis, wander = a single
        //    roll), so each axis can be gated by its own checks. ──
        if (e.moving) {
            const float nx = e.x + static_cast<float>(dc) * step;
            const float ny = e.y + static_cast<float>(dr) * step;
            const int er = static_cast<int>(e.y / ROOM_PX);
            const int ec = static_cast<int>(e.x / ROOM_PX);
            const float rLeft = static_cast<float>(ec) * ROOM_PX;
            const float rRight = rLeft + ROOM_PX;
            const float rTop = static_cast<float>(er) * ROOM_PX;
            const float rBottom = rTop + ROOM_PX;
            if (districtAtPx(nx, ny) != DistrictTag::Safe) {
                if (dc != 0) {
                    const float tx = dc > 0 ? nx + halfW : nx - halfW;
                    const bool inRoom = dc > 0 ? nx + halfW <= rRight
                                               : nx - halfW >= rLeft;
                    // Player-box overlap on the moved axis, before/after.
                    const float ovNow = std::min(pr, e.x + halfW) -
                                        std::max(pl, e.x - halfW);
                    const float ovNew = std::min(pr, nx + halfW) -
                                        std::max(pl, nx + halfW - (dc * step));
                    // Contact needs BOTH axes to overlap, so a widening
                    // projection on THIS axis only matters while the OTHER
                    // axis (here: y) still overlaps the player — two boxes
                    // a room apart in y are not touching, and the cap used
                    // to freeze a body that had walked AROUND something and
                    // merely shared the player's height band (the rattle's
                    // divert-to-an-anywhere-noise exposes exactly this).
                    const bool crossing =
                        std::min(pb, e.y + drawH) > std::max(pt, e.y);
                    const bool capOk = !crossing ||
                                       ovNew <= ENEMY_PLAYER_MAX_OVERLAP ||
                                       ovNew <= ovNow; // backing off is free
                    if (inRoom && capOk &&
                        !isWallAt(tx, e.y) && !isWallAt(tx, e.y + drawH))
                        e.x = nx;
                }
                if (dr != 0) {
                    const float ty = dr > 0 ? ny + drawH : ny;
                    const bool inRoom = dr > 0 ? ny + drawH <= rBottom
                                               : ny >= rTop;
                    const float ovNow = std::min(pb, e.y + drawH) -
                                        std::max(pt, e.y);
                    const float ovNew = std::min(pb, ny + drawH) -
                                        std::max(pt, ny);
                    // Same crossing rule on the y axis: while the boxes are
                    // apart in x (walking the noise around a fire, say) no
                    // y step can deepen a contact that does not exist.
                    const bool crossing =
                        std::min(pr, e.x + halfW) > std::max(pl, e.x - halfW);
                    const bool capOk = !crossing ||
                                       ovNew <= ENEMY_PLAYER_MAX_OVERLAP ||
                                       ovNew <= ovNow; // backing off is free
                    if (inRoom && capOk &&
                        !isWallAt(e.x - halfW, ty) && !isWallAt(e.x + halfW, ty))
                        e.y = ny;
                }
            }
        }
        e.x = std::clamp(e.x, 0.f, WORLD_PX - 0.01f);
        e.y = std::clamp(e.y, 0.f, WORLD_PX - 0.01f);

        // ── Walk cycle: identical cadence to the player, scaled by the
        //    body's gait. FRAME_DURATION / 1.0 is the old expression for a
        //    shambler (and for the elite), so their animation is unchanged;
        //    a runner flips frames sooner, a brute later. This is the ONLY
        //    place gait is applied — the chase step above is untouched. ──
        if (e.moving) {
            const float frameDur = FRAME_DURATION / enemyGaitMul(e.id);
            e.animTimer += dt;
            if (e.animTimer >= frameDur) {
                e.animTimer -= frameDur;
                e.stepToggle = !e.stepToggle;
                e.frame = e.stepToggle ? Frame::StepLeft : Frame::StepRight;
            }
        } else {
            e.frame = Frame::Idle;
            e.animTimer = 0.f;
        }

        e.hitFlash = std::max(0.f, e.hitFlash - dt);

        // ── Attack: contact + not diverted + no wall between centres +
        //    cooldown ready (pl/pr/pt/pb are hoisted above the enemy loop —
        //    same values). A diverted body is staring at the noise, so it
        //    deals no damage even with your box inside its own: that
        //    refusal IS the rattle's payoff (the crossing), and it ends on
        //    the same frame the countdown does. ──
        const float el = e.x - halfW, er = e.x + halfW;
        const float et = e.y, eb = e.y + drawH;
        const bool touching = pl < er && pr > el && pt < eb && pb > et;
        // Gate: cooldown (incl. the first-hit mercy window) ticks only while
        // actually in contact, so the approach can't drain ENEMY_FIRST_HIT_DELAY.
        if (touching)
            e.attackCd -= dt;
        // ── NIGHT: shorten the FIRST-contact mercy window only (×
        //    NIGHT_FIRST_HIT_MULT at midnight → 0.35 s → 0.175 s), and only
        //    until this zombie has drawn first blood. attackCd doubles as
        //    the 0.6 s repeat cadence after a bite (bitOnce), and that
        //    cadence must NOT scale — the clamp would otherwise shave the
        //    refilled 0.6 down to 0.175 every cycle. Clamping (instead of
        //    pre-subtracting) keeps non-contact frames and daylight
        //    untouched; a load re-arms the window (bitOnce is not
        //    serialized), same grace a freshly spawned zombie gets. ──
        if (night > 0.f && !e.bitOnce) {
            const float mercy = ENEMY_FIRST_HIT_DELAY *
                (1.f + night * (NIGHT_FIRST_HIT_MULT - 1.f));
            e.attackCd = std::min(e.attackCd, mercy);
        }
        if (!playerSafe && !diverted && e.attackCd <= 0.f && touching &&
            !isWallAt((pcx + ecx) * 0.5f, (pcy + ecy) * 0.5f)) {
            damage += ENEMY_DAMAGE * enemyDamageMul(e.id);
            e.attackCd = ENEMY_ATTACK_CD;
            e.bitOnce = true; // mercy window is spent — cadence from here
            e.bitThisFrame = true; // Game turns this into a bleeding wound
        }
    }
    return damage;
}

// ── The one corpse-loot rule ────────────────────────────────────────────
// Extracted from playerAttack so a bear-trap kill produces exactly the same
// drops as a swing kill: the night material table, the body-type column and
// the elite bundle cannot drift between the two damage sources. Caller has
// already set e.alive = false.
void spawnCorpseLoot(const Enemy& e, std::vector<GroundItem>& drops,
                     float night, float drawH) {
    // ── Corpse loot ──
    // Day keeps the original table byte-for-byte: 3 in 4 drop, from
    // bread/water/can only — run this at night=0 and the roll and the
    // three types are the ones this function always had.
    //
    // Night pays for the risk: it ALWAYS drops (no bare corpse — the
    // empty roll is exactly what makes night combat a bad trade) and
    // it drops a CRAFTING material from the five the recipes actually
    // consume, so the loop closes: loot by day to eat, fight by night
    // to stock Bandage/Torch/Rope/Spear/Antiseptic.
    //
    // The clock picks WHICH column, and inside a column the item is
    // still a pure function of the enemy id — so a given corpse dies
    // the same way twice and every run sees the same corpse loot.
    // Determinism rule 1 (world GENERATION never reads the clock: a
    // map is the same map at any hour) is untouched: this is the
    // swing, not the placement, and a swing that happened at night
    // already paid for the hour in blood.
    const std::uint32_t roll = hash32(e.id ^ 0xD3A7u) % 4u;
    ItemType t;
    if (isEliteId(e.id)) {
        // ── Elite corpse: the horde's payoff ──
        // Two night materials PLUS a medkit, so the fight is the best
        // supply run in the game and still asks for it: elites only
        // exist on days 10/20/30/40, and only in the room you were
        // standing in at midnight. Materials come from the same five
        // the recipes consume; the medkit is the bundle's anchor
        // (world chests roll it only on the General table's 10% tail,
        // and Safe districts swap it for Water), so one guaranteed
        // kit is a real reason to fight rather than shelter.
        static const ItemType kNightMat[] = {
            ItemType::Cloth, ItemType::Plank, ItemType::MetalParts,
            ItemType::Alcohol, ItemType::Herb};
        const ItemType m1 = kNightMat[hash32(e.id ^ 0x41C7u) % 5u];
        const ItemType m2 = kNightMat[hash32(e.id ^ 0x77E1u) % 5u];
        drops.push_back({m1, e.x - ITEM_BOX * 0.5f,
                         e.y + drawH * 0.5f - ITEM_BOX * 0.5f});
        drops.push_back({m2, e.x - ITEM_BOX * 0.5f + 30.f,
                         e.y + drawH * 0.5f - ITEM_BOX * 0.5f});
        drops.push_back({ItemType::Medkit, e.x - ITEM_BOX * 0.5f - 30.f,
                         e.y + drawH * 0.5f - ITEM_BOX * 0.5f});
        return;
    }
    if (night > TORCH_BURN_DARK_MIN) { // past dusk's floor: night
        // The body decides the column. A runner carried a light kit
        // (cloth, herb, alcohol — what a fast courier grabs); a brute
        // dragged heavy scrap (metal, planks, more alcohol). The
        // shambler keeps the ORIGINAL five-way table bit-for-bit
        // (same hash, same modulus), so the baseline corpse loot is
        // untouched by the variant pass. Still pure in the enemy id:
        // the same corpse dies the same way twice.
        static const ItemType kNightMat[] = {
            ItemType::Cloth, ItemType::Plank, ItemType::MetalParts,
            ItemType::Alcohol, ItemType::Herb};
        switch (enemyVariant(e.id)) {
            case EnemyVariant::Runner: {
                static const ItemType kRunnerMat[] = {
                    ItemType::Cloth, ItemType::Herb,
                    ItemType::Alcohol};
                t = kRunnerMat[hash32(e.id ^ 0x41C7u) % 3u];
                break;
            }
            case EnemyVariant::Brute: {
                static const ItemType kBruteMat[] = {
                    ItemType::MetalParts, ItemType::Plank,
                    ItemType::Alcohol};
                t = kBruteMat[hash32(e.id ^ 0x41C7u) % 3u];
                break;
            }
            default:
                t = kNightMat[hash32(e.id ^ 0x41C7u) % 5u];
                break;
        }
    } else if (roll != 0) {
        t = roll == 1 ? ItemType::Bread
                     : roll == 2 ? ItemType::Water
                                 : ItemType::CannedFood;
    } else {
        return; // day roll came up empty — bare corpse, as always
    }
    drops.push_back({t, e.x - ITEM_BOX * 0.5f,
                     e.y + drawH * 0.5f - ITEM_BOX * 0.5f});
}

bool trapSnaps(const GroundItem& trap, Enemy& e, float halfW, float drawH) {
    if (trap.type != ItemType::BearTrap || !e.alive)
        return false;
    const float tl = trap.x, tt = trap.y;
    const float tr = trap.x + ITEM_BOX, tb = trap.y + ITEM_BOX;
    const float el = e.x - halfW, er = e.x + halfW;
    const float et = e.y, eb = e.y + drawH;
    if (!(tl < er && tr > el && tt < eb && tb > et))
        return false;
    e.hp -= TRAP_DAMAGE;
    e.hitFlash = ENEMY_HIT_FLASH;
    e.stunTimer = TRAP_STUN_SEC;
    return true;
}

int playerAttack(std::vector<Enemy>& enemies, std::vector<GroundItem>& drops,
                 float playerX, float playerY, Dir facing,
                 float drawH, float night,
                 float dmg, float range) {
    const float pcx = playerX;
    const float pcy = playerY + drawH * 0.5f;
    const sf::Vector2f f = faceVec(facing);
    const float range2 = range * range;
    int hits = 0;

    for (Enemy& e : enemies) {
        if (!e.alive)
            continue;
        const float dx = e.x - pcx;
        const float dy = (e.y + drawH * 0.5f) - pcy;
        const float d2 = dx * dx + dy * dy;
        if (d2 > range2)
            continue;                                  // out of reach
        // Point blank: past PLAYER_ATTACK_POINT_BLANK (~39% of the body
        // height) the facing half-plane decides as always — but nearer, the
        // two centres nearly coincide, the dot reads 0 ≤ 0 and EVERY swing
        // was rejected as "behind you": the closer the zombie got, the less
        // hittable it became (the reported "can't hit back" bug). Inside
        // the radius the zombie is in your body, strikable from any facing
        // — so skip ONLY this gate; range (above) and wall (below) stand.
        if (d2 > PLAYER_ATTACK_POINT_BLANK * PLAYER_ATTACK_POINT_BLANK &&
            dx * f.x + dy * f.y <= 0.f)
            continue;                                  // behind you
        if (isWallAt((pcx + e.x) * 0.5f, (pcy + e.y + drawH * 0.5f) * 0.5f))
            continue;                                  // no hitting through walls

        e.hp -= dmg;
        e.hitFlash = ENEMY_HIT_FLASH;
        ++hits;
        // ── Knockback: a connect shoves the victim away from the player,
        //    not through a wall or out of its anchor room. The distance is
        //    the body's own weight (enemyKnockbackMul): a runner is thrown
        //    further, a brute and the elite barely budge. Pure position
        //    nudge — no extra damage, no RNG — so the simulation stays
        //    deterministic and the room-lock invariant holds. ──
        {
            const float ecy = e.y + drawH * 0.5f;
            const float kdx = e.x - pcx;
            const float kdy = ecy - pcy;
            const float klen = std::sqrt(kdx * kdx + kdy * kdy);
            const float kb = ENEMY_KNOCKBACK * enemyKnockbackMul(e.id);
            const float kx = (klen > 0.001f) ? kdx / klen * kb : 0.f;
            const float ky = (klen > 0.001f) ? kdy / klen * kb
                                             : -kb; // degenerate: shove up
            const int er = std::clamp(
                static_cast<int>(e.y / ROOM_PX), 0, ROOMS_N - 1);
            const int ec = std::clamp(
                static_cast<int>(e.x / ROOM_PX), 0, ROOMS_N - 1);
            const float rl = static_cast<float>(ec) * ROOM_PX + WALL_THICK;
            const float rr =
                static_cast<float>(ec + 1) * ROOM_PX - WALL_THICK;
            const float rt = static_cast<float>(er) * ROOM_PX + WALL_THICK;
            const float rb =
                static_cast<float>(er + 1) * ROOM_PX - WALL_THICK;
            const float nx = e.x + kx;
            const float ny = e.y + ky;
            // No clamping INWARD: a clamp near a wall could teleport the
            // victim toward the player. Out-of-band or walled nudges are
            // simply dropped; staying put is the safe failure.
            if (nx >= rl && nx <= rr && ny >= rt && ny <= rb &&
                !isWallAt(nx, ny) && !isWallAt(nx, ny + drawH)) {
                e.x = nx;
                e.y = ny;
            }
        }
        if (e.hp <= 0.f) {
            e.alive = false;
            spawnCorpseLoot(e, drops, night, drawH);
        }
    }
    return hits;
}
