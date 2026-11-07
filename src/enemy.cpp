#include "enemy.hpp"

#include "district.hpp"
#include "world.hpp"

#include <SFML/System/Vector2.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

constexpr float SIM_RANGE = 2400.f; // ~3 rooms: chase/attack window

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
                e.id = h1 ^ (h2 >> 7);
                // Same walkable-interior rule as loot: [100, 700) in the room.
                e.x = static_cast<float>(c) * ROOM_PX + 100.f + static_cast<float>(h1 % 600u);
                e.y = static_cast<float>(r) * ROOM_PX + 100.f + static_cast<float>(h2 % 600u);
                e.hp = ENEMY_HP;
                e.alive = true;
                e.attackCd = ENEMY_FIRST_HIT_DELAY; // brief mercy on contact
                e.rng = e.id | 1u;
                e.wanderTimer = 0.4f + static_cast<float>(nextRng(e.rng) % 160u) / 100.f;
                out.push_back(e);
            }
        }
    }
}

float updateEnemies(std::vector<Enemy>& enemies,
                    float playerX, float playerY,
                    float halfW, float drawH, float dt,
                    bool roomChanged, int roomR, int roomC,
                    float night, float danger, bool lit) {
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
    static_assert(ENEMY_SPEED * NIGHT_ENEMY_SPEED_MULT * DANGER_MAX *
                          TORCH_NIGHT_SPEED_MULT <
                      MOVE_SPEED * MC_SPRINT_FACTOR,
                  "escalated chase speed must stay below the player's sprint, "
                  "or a long run becomes unwinnable instead of hard");
    // lit multiplies only through `night`, so at night = 0 it is exactly 1.0
    // (IEEE ×1.0 is a no-op) and daylight steps are bit-identical regardless.
    const float litMul = lit ? (1.f + night * (TORCH_NIGHT_SPEED_MULT - 1.f))
                              : 1.f;
    const float speedMul =
        (1.f + night * (NIGHT_ENEMY_SPEED_MULT - 1.f)) * danger * litMul;
    const float step = (ENEMY_SPEED * speedMul) * dt;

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

        // ── Decide movement: ALERTED zombies chase, everyone else wanders ──
        //    (the old per-frame sight check is gone — `alerted` is set only
        //    by the room-change block at the top of this function).
        //    Wander rolls a direction every 0.6..2.6 s and HOLDS it until
        //    the timer runs out (all state lives in wanderC/wanderR, so
        //    any two identical simulations stay bit-identical).
        int dc = 0, dr = 0;
        const bool chasing = e.alerted;
        if (chasing) {
            if (std::fabs(dx) > std::fabs(dy))
                dc = dx > 0.f ? 1 : -1; // dominant axis, like the player
            else
                dr = dy > 0.f ? 1 : -1;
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
                                        std::max(pl, nx - halfW);
                    const bool capOk = ovNew <= ENEMY_PLAYER_MAX_OVERLAP ||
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
                    const bool capOk = ovNew <= ENEMY_PLAYER_MAX_OVERLAP ||
                                       ovNew <= ovNow; // backing off is free
                    if (inRoom && capOk &&
                        !isWallAt(e.x - halfW, ty) && !isWallAt(e.x + halfW, ty))
                        e.y = ny;
                }
            }
        }
        e.x = std::clamp(e.x, 0.f, WORLD_PX - 0.01f);
        e.y = std::clamp(e.y, 0.f, WORLD_PX - 0.01f);

        // ── Walk cycle: identical cadence to the player ──
        if (e.moving) {
            e.animTimer += dt;
            if (e.animTimer >= FRAME_DURATION) {
                e.animTimer -= FRAME_DURATION;
                e.stepToggle = !e.stepToggle;
                e.frame = e.stepToggle ? Frame::StepLeft : Frame::StepRight;
            }
        } else {
            e.frame = Frame::Idle;
            e.animTimer = 0.f;
        }

        e.hitFlash = std::max(0.f, e.hitFlash - dt);

        // ── Attack: contact + no wall between centres + cooldown ready ──
        //    (pl/pr/pt/pb are hoisted above the enemy loop — same values.)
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
        if (!playerSafe && e.attackCd <= 0.f && touching &&
            !isWallAt((pcx + ecx) * 0.5f, (pcy + ecy) * 0.5f)) {
            damage += ENEMY_DAMAGE;
            e.attackCd = ENEMY_ATTACK_CD;
            e.bitOnce = true; // mercy window is spent — cadence from here
        }
    }
    return damage;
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
        if (e.hp <= 0.f) {
            e.alive = false;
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
            if (night > TORCH_BURN_DARK_MIN) { // past dusk's floor: night
                static const ItemType kNightMat[] = {
                    ItemType::Cloth, ItemType::Plank, ItemType::MetalParts,
                    ItemType::Alcohol, ItemType::Herb};
                t = kNightMat[hash32(e.id ^ 0x41C7u) % 5u];
            } else if (roll != 0) {
                t = roll == 1 ? ItemType::Bread
                             : roll == 2 ? ItemType::Water
                                         : ItemType::CannedFood;
            } else {
                continue; // day roll came up empty — bare corpse, as always
            }
            drops.push_back({t, e.x - ITEM_BOX * 0.5f,
                             e.y + drawH * 0.5f - ITEM_BOX * 0.5f});
        }
    }
    return hits;
}
