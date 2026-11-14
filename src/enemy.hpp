#pragma once

#include "config.hpp"    // Dir, Frame, combat constants
#include "items.hpp"     // GroundItem (kill drops), ItemType
#include "survival.hpp"  // (pulled in via items) — damage is returned raw

#include <vector>

// ── Enemies: shambling infected ───────────────────────────────────────
// Deterministically strewn across the world at generation time (same map
// every run). Safe districts hold none at all, normal rooms 0..1, hazard
// rooms 1..2 — so danger and loot now tell the same story.
//
// AI (updateEnemies):
//   • ROOM-ENTRY ALERT: the instant the player's room index changes (a door
//     crossing), every ALIVE zombie physically located in the newly-entered
//     room is alerted and chases. This is the ONLY attraction event — there
//     is no per-frame sight check any more;
//   • on every room change ALL alerted zombies are released first, then the
//     new room's zombies are alerted — one code path, which automatically
//     covers "leave the room" and "enter Safe district" releases (Safe
//     districts spawn no zombies, so that alert set is empty);
//   • while the player stays in the same room, nothing new is attracted
//     (standing or moving alike); an alerted zombie keeps chasing the
//     player's live position along the dominant axis, colliding with walls
//     exactly like the player does, until the next room change;
//   • ROOM-LOCKED: a zombie can never enter another room — its whole
//     collision box is kept inside the room it currently occupies (anchor
//     room), so chasing AND wandering both stop flush at the threshold,
//     doorways included (zombies 无法去其他房间);
//   • NEVER steps into a Safe district (havens are literal safe havens),
//     and a player standing in a Safe district takes no contact damage —
//     the doorway is not a loophole;
//   • contact → ENEMY_DAMAGE every ENEMY_ATTACK_CD s regardless of the
//     alert state (a wandering zombie that bumps into you still bites; the
//     cooldown/mercy-window logic is unchanged), but only when no wall sits
//     between the two centres (no sniping through the door rim);
//   • PENETRATION CAP: a step may not deepen this-axis box overlap into the
//     player past ENEMY_PLAYER_MAX_OVERLAP — a zombie stops at the body's
//     edge (and keeps biting there, `touching` still fires), while a step
//     that reduces an already-larger overlap (player walked in) is always
//     allowed, so neither side can ever trap the other inside it;
//   • otherwise wanders idly (deterministic per-enemy RNG).
//
// `alerted` derives purely from player movement + room geometry — no time
// decay, no random rolls — so the bit-identical-simulation promise holds.
// It is NOT serialized: save slots stay byte-for-byte identical.
//
// NIGHT (darkness() > 0, passed as `night` to updateEnemies): the chased
// step is × NIGHT_ENEMY_SPEED_MULT and the FIRST-contact mercy window is ×
// NIGHT_FIRST_HIT_MULT (bitOnce tracks whether this zombie has bitten once,
// so the 0.6 s repeat cadence never scales). Both lerp on darkness() — the
// alert/room-lock rules above are day-night INVARIANT: entering a room still
// wakes exactly that room's zombies and nothing else, alert never decays
// while the player stays, and every box stays locked to its anchor room.
//
// Animation reuses the player's 4-dir × 3-frame walk set — see
// drawEntities() (game_render.cpp) for the green tint that makes them read as infected.
struct Enemy {
    unsigned id = 0;          // deterministic seed (spawn + drops)
    float    x = 0.f, y = 0.f; // sprite anchor: box [x±halfW] × [y, y+drawH]
    float    hp = 0.f;
    bool     alive = false;

    // Room-entry alert (runtime-only, never written to disk): set exclusively
    // by the release-then-alert block at the top of updateEnemies().
    bool     alerted = false;

    // Has this zombie landed its first bite? (runtime-only, NOT serialized
    // — same policy as `alerted`, the erec line is untouched). Gates the
    // NIGHT first-contact mercy shrink: a load hands every zombie a fresh
    // "unbitten" flag, i.e. the next approach gets the mercy window exactly
    // like a freshly spawned one — never affects the 0.6 s repeat cadence.
    bool     bitOnce = false;

    Dir      dir   = Dir::Down;   // same animation state model as Player
    Frame    frame = Frame::Idle;
    float    animTimer = 0.f;
    bool     stepToggle = false;
    bool     moving = false;

    float    attackCd = 0.f;  // countdown to the next hit on the player
    float    hitFlash = 0.f;   // red flash while damaged (seconds left)
    float    wanderTimer = 0.f;
    int      wanderC = 0;       // idle direction held between rng rolls
    int      wanderR = 0;       //   (roll sets both, timer keeps them stable)
    unsigned rng = 1;           // xorshift state, seeded from id
};

// Fill `out` with this run's enemies (cleared first). Deterministic.
void generateEnemies(std::vector<Enemy>& out);

// ── Midnight horde ──────────────────────────────────────────────────
// A horde night is the midnight INTO days 10/20/30/40 — day 50 is the
// victory instead, so a winning run meets exactly four. Pure, so the
// night harness pins the schedule without a window.
inline bool isHordeNight(int day) {
    return day > 0 && day < WIN_DAYS && day % HORDE_EVERY_DAYS == 0;
}

// How many rank-and-file infected arrive (the elite is always +1).
inline int hordeCount(int day) {
    const int step = day / HORDE_EVERY_DAYS - 1; // day 10 → 0
    return HORDE_BASE_COUNT + HORDE_COUNT_PER_STEP * (step < 0 ? 0 : step);
}

// The elite marker rides the enemy ID's top bit, NOT a new field: ids are
// already serialized, so an elite survives save/load with no format bump,
// and every normal id is masked to 31 bits at generation (below) so the
// bit can never appear by chance. maxHp is derived, so a wounded elite
// keeps its identity down to 1 HP.
constexpr unsigned ELITE_ID_BIT = 0x80000000u;
inline bool isEliteId(unsigned id) { return (id & ELITE_ID_BIT) != 0; }
inline float enemyMaxHp(unsigned id) {
    return isEliteId(id) ? ENEMY_HP * HORDE_ELITE_HP_MULT : ENEMY_HP;
}

// Spawn the horde for `day` around the player: rank-and-file on a ring in
// the player's room (clamped into its walkable interior) plus one elite,
// ALL alerted from birth so the pack converges instead of waiting for a
// room change. Deterministic in (day, room, player position in that room)
// — the ring depends only on the former, the elite's bearing on the
// latter — so the same horde night at the same spot is the same fight on
// every run. Appends; caller passes the live enemy list.
// Not called in Safe districts or indoors: those two states DENY the
// event (the caller says so).
void spawnHorde(std::vector<Enemy>& out, float playerX, float playerY,
                int day);

// One frame of AI for every enemy within SIM_RANGE of the player (far ones
// freeze — they cost a distance check and nothing else). `roomChanged` is
// true on the frame the player's room index changed; `roomR`/`roomC` is the
// room entered (clamped room indices, same convention as districtAtPx).
// The room-change block runs BEFORE the range skip, so a release reaches
// every zombie. Returns the TOTAL damage the player took this frame; the
// caller subtracts it from Survival and drives the hurt flash.
// Safe-district players always yield 0.
// `night` = Game::darkness() ∈ [0,1]: scales the step by
// NIGHT_ENEMY_SPEED_MULT and the unbitten first-contact mercy by
// NIGHT_FIRST_HIT_MULT (1 + dark × (mult − 1) — day path bit-identical).
// There is NO default: a daylight caller passes `0.f` and says so.
// `danger` = nightDangerMul(days survived): a bounded, days-driven multiplier
// on the same chased step.
// `lit` = the lantern is UP this frame — the same burnGate(darkness,
// torchHeld) predicate the light pool and the fuel bar read, so the three can
// never disagree about "is it lit". While it is up EVERY moving zombie is
// faster (TORCH_NIGHT_SPEED_MULT), chasers and wanderers alike: the light
// used to be pure upside — a wider view for a fuel bar that cost nothing to hold — so this is the reason you
// sometimes shut it. Scaled by `night`, so dusk's edge is free and midnight
// costs the whole 1.10; at night = 0 the factor is exactly 1.0 like every
// other knob here, and no product frame can light a torch in daylight
// (burnGate already requires darkness past the floor).
//
// NONE OF THE THREE HAS A DEFAULT, ON PURPOSE. The first two used to, and the
// only PRODUCT call site simply never passed `night` — so the whole night buff
// (speed ×1.3, first-hit mercy ×0.5) was dead in the shipped game while every
// harness passed it explicitly and stayed green. A default turned a missing
// argument into a silent behaviour change. Now forgetting one is a compile
// error: a daylight caller must write `0.f, 1.f, false` and mean it.
float updateEnemies(std::vector<Enemy>& enemies,
                    float playerX, float playerY,
                    float halfW, float drawH, float dt,
                    bool roomChanged, int roomR, int roomC,
                    float night, float danger, bool lit);

// ── Danger escalation (pure, bounded) ───────────────────────────────────
// How much harder the chase gets for a run that has SURVIVED `days` days.
// Day 1..DANGER_GRACE_DAYS returns exactly 1.0 (the early game is untouched,
// bit-for-bit); after that it climbs DANGER_STEP_PER_DAY per day, capped at
// DANGER_MAX so a long run stays hard instead of becoming impossible.
//
// The cap keeps ENEMY_SPEED × NIGHT_ENEMY_SPEED_MULT × DANGER_MAX below the
// player's sprint, i.e. breaking off a chase always works (enemy.cpp holds
// the static_assert). Pure, so nightSelfTest pins the curve without a window.
inline float nightDangerMul(int days) {
    if (days <= DANGER_GRACE_DAYS)
        return 1.f;
    const float m = 1.f + DANGER_STEP_PER_DAY *
                              static_cast<float>(days - DANGER_GRACE_DAYS);
    return m > DANGER_MAX ? DANGER_MAX : m;
}

// Player melee (Space, cooldown owned by Game): enemies within
// ATTACK_RANGE in the facing half-plane take PLAYER_ATTACK_DMG — except at
// POINT BLANK (centre distance ≤ PLAYER_ATTACK_POINT_BLANK, i.e. the
// zombie is inside the player's body), where the facing gate is skipped:
// the boxes coincide so deeply that any facing counts as "in front".
// Kills (hp ≤ 0) become corpses and may drop loot at their position
// (deterministic per enemy id). Returns the number of enemies hit this swing.
// Step C: `dmg`/`range` are the EQUIPPED weapon's stats (the hotbar slot the
// cursor is on when it holds a Weapon) — pass PLAYER_ATTACK_DMG /
// ATTACK_RANGE for the empty hand.
//
// `night` = Game::darkness() ∈ [0,1]: the corpse table is the ONE thing in
// this game that pays differently after dark. By day a corpse drops food 3
// times in 4; at night it ALWAYS drops, and what it drops is a CRAFTING
// material (the five that feed every recipe), so "fight at night" is the way
// to stock the bandage/torch/spear lines and "loot by day" stays the way to
// eat. **NO DEFAULT ON PURPOSE** — a defaulted night hid behind the same
// exact defect as updateEnemies'(now deleted) default: the product call site
// omitted it, every harness passed it explicitly, eleven gates stayed green,
// and the shipped game never saw it. Here omission fails to compile.
int playerAttack(std::vector<Enemy>& enemies, std::vector<GroundItem>& drops,
                 float playerX, float playerY, Dir facing,
                 float drawH, float night,
                 float dmg, float range);
