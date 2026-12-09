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

// ── Game: construction, run() main loop, startRun ───────────────────────────

// ── Framebuffer size (the single biggest "why is it blurry" lever) ──────
// The game draws through an 800×800 LOGICAL view, but that is a coordinate
// system, not a resolution: the actual pixels are whatever framebuffer the
// window gets. It used to be hard-wired to 800×800, so on any modern (or
// HiDPI-scaled) display the game was either a small square, or one the
// compositor upscaled for us — literally mosaic. No filtering choice in the
// renderer can win that back, because the detail was never rendered.
//
// The default is UNCHANGED (800×800): the A/B screenshot harness (shoot.sh +
// png_diff.py) pins byte-identical captures, so moving the default would
// silently invalidate every stored baseline. Opting in is explicit:
//   APOC_WIN_SCALE=2   → 1600×1600 framebuffer (2 device px per logical px)
//   APOC_FULLSCREEN=1  → fill the desktop; fitView letterboxes the 800² view
// Both keep the logical view, so every gameplay coordinate, HUD layout and
// collision box stays exactly where it was.
sf::VideoMode Game::pickVideoMode() {
    const sf::VideoMode desktop = sf::VideoMode::getDesktopMode();

    if (const char* v = std::getenv("APOC_FULLSCREEN"); v && *v && *v != '0') {
        fullscreen_ = true;
        if (desktop.size.x > 0 && desktop.size.y > 0)
            return desktop;
        return sf::VideoMode({WIN_W, WIN_H}); // no usable desktop: stay windowed
    }

    float s = 1.f;
    if (const char* v = std::getenv("APOC_WIN_SCALE"); v && *v) {
        const float parsed = std::strtof(v, nullptr);
        if (parsed >= 1.f) s = parsed;
    }
    if (s == 1.f)
        return sf::VideoMode({WIN_W, WIN_H});

    const auto scaled = [s](unsigned base) {
        return std::max(1u, static_cast<unsigned>(std::lround(float(base) * s)));
    };
    const sf::Vector2u want(scaled(WIN_W), scaled(WIN_H));
    // Never ask for a window bigger than the display: the WM would shrink it
    // and re-introduce a non-integer scale.
    if (desktop.size.x > 0 && desktop.size.y > 0 &&
        (want.x > desktop.size.x || want.y > desktop.size.y))
        return desktop;
    return sf::VideoMode(want);
}

Game::Game(const char* argv0)
    : window_(pickVideoMode(), "Apocalypse - Zelda I Style",
              fullscreen_ ? sf::State::Fullscreen : sf::State::Windowed)
    , baseView_(sf::FloatRect({0.f, 0.f},
                              {static_cast<float>(WIN_W),
                               static_cast<float>(WIN_H)})) {
    window_.setFramerateLimit(60);
    // FIX: SFML 3's KeyPressed event has no `repeat` flag, so auto-repeat can
    // only be suppressed here. Without it, holding Esc toggles pause every
    // repeat tick (flicker) and holding a key walks the "press any key"
    // surfaces — narration and dialogue — one line per repeat tick, skipping
    // text the player is still reading. (Holding Up/Down used to sprint
    // through the menus; that went with the keyboard cursor in 9975a80.)
    window_.setKeyRepeatEnabled(false);

    // Fixed 800x800 logical view with aspect-preserving letterbox viewport.
    // Without this, window resize / fullscreen stretches content non-uniformly.
    fitView(window_.getSize());

    // ── Resolve resource paths ──
    modelsRoot_ = findResourceRoot(argv0);
    playerDir_ = modelsRoot_ / "player_movement" / "player";
    std::cout << "[Apocalypse] Resource root: " << modelsRoot_ << std::endl;

    sprites_.load(playerDir_);

    // ── Asset art moved out of this constructor for file layout ONLY:
    //    same statements, same order, same comments — just fewer lines here.
    loadItemArt(); // item icons + Water's background strip (game_assets.cpp)
    loadWorldArt(); // NPC + chest sprites (models/npc, models/chests)
    loadFxTextures(); // slash/impact/spark art (game_fx.cpp)

    // ── Autosave test hook (established APOC_* env pattern): read ONCE at
    //    init; APOC_AUTOSAVE_SEC > 0 overrides AUTO_SAVE_SEC (validation
    //    only — the shipped default stays 30 s). ──
    if (const char* v = std::getenv("APOC_AUTOSAVE_SEC"); v && *v) {
        const float sec = std::strtof(v, nullptr);
        if (sec > 0.f)
            autoSaveSec_ = sec;
    }

    // ── Shared UI font (menu + HUD labels) ── Noto Sans CJK SC (SIL OFL),
    //    bundled as standalone OTF — SFML loads .ttc collections only
    //    unreliably, so the system .ttc stays a plain fallback candidate.
    const std::filesystem::path fontCandidates[] = {
        modelsRoot_.parent_path() / "fonts" / "NotoSansCJKsc-Regular.otf",
        std::filesystem::path("fonts") / "NotoSansCJKsc-Regular.otf",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc",
        "/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc",
    };
    const auto fontT0 = std::chrono::steady_clock::now();
    std::filesystem::path fontPath;
    for (const auto& p : fontCandidates)
        if (uiFont_.openFromFile(p)) { uiFontOk_ = true; fontPath = p; break; }
    if (uiFontOk_) {
        // Atlas filter: smooth ON.
        //
        // At the native 1:1 800×800 view with the integer anchors placeText()
        // enforces, smooth on/off render BYTE-IDENTICAL glyphs (measured: 0
        // differing pixels), so this choice cannot change the default-path
        // determinism the A/B screenshot harness relies on. That measurement
        // is exactly why the old `setSmooth(false)` looked harmless — and why
        // it was wrong: the window is RESIZABLE (Resized → fitView), and the
        // moment the framebuffer is not 800×800 the glyph atlas is magnified.
        // Nearest then reproduces every atlas texel as a hard square block —
        // the "mosaic/马赛克" text. Linear keeps those edges clean at any
        // scale, and the raster-scale path in text_cache.hpp removes the
        // magnification altogether when the framebuffer is larger.
        uiFont_.setSmooth(true);
        std::cout << "[font] " << fontPath.stem().string() << " ok" << std::endl;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - fontT0).count();
        // FIX: log WHICH font loaded — a subsetted font with missing glyphs
        // once rendered tofu boxes and this log was the only way to tell
        // which file was actually picked.
        std::cerr << "[Apocalypse] uiFontOk=1 (" << ms << " ms) font=" << fontPath
                  << std::endl;
    } else {
        std::cerr << "[Apocalypse] UI font not found, text disabled" << std::endl;
    }

    // Camera starts locked on the player's room (no initial sweep).
    updateCameraTarget(camera_, player_);
    camera_.cx = camera_.tx;
    camera_.cy = camera_.ty;

    floorRect_.setSize({ROOM_PX, ROOM_PX});

    // ── Scene post-processing: shaders/ sits next to fonts/ and sounds/
    //    (copied beside the executable by copy_assets). Same graceful
    //    pattern as uiFontOk_/itemTexOk_: candidates are tried in order and
    //    a total failure just leaves post_.ok false — the game then renders
    //    exactly as it did before any of this existed. ──
    const std::filesystem::path shaderCandidates[] = {
        modelsRoot_.parent_path() / "shaders",
        std::filesystem::path("shaders"),
    };
    for (const auto& d : shaderCandidates)
        if (post_.init(d))
            break;
    // Startup evidence for the validation harness (APOC_NO_SHADER=1 forces
    // program=off and must still boot).
    std::cout << "[shader] available=" << (sf::Shader::isAvailable() ? 1 : 0)
              << " program=" << post_.status << std::endl;
}

// ── Teardown order, on purpose ───────────────────────────────────────────
// The destructor BODY runs before any member is destroyed, which is the
// only window in which clearing the static sf::Text cache is safe: the
// cached texts hold a raw pointer to uiFont_ plus a harfbuzz shaper built
// on its FT_Face, and exit() would otherwise destroy the cache AFTER
// uiFont_ (static vs. main()'s local Game) — a use-after-free that
// segfaults at exit on the CI runner's freetype 2.13.2 / harfbuzz 8.3.0.
// Every self-test already returned by here, so clearing costs nothing.
Game::~Game() { clearTextCache(); }

void Game::fitView(sf::Vector2u winSize) {
    if (winSize.x == 0 || winSize.y == 0) return;
    const float sx = static_cast<float>(winSize.x) / static_cast<float>(WIN_W);
    const float sy = static_cast<float>(winSize.y) / static_cast<float>(WIN_H);
    const float scale = std::min(sx, sy);
    // Normalized viewport (0..1 of the window), centered.
    const float vw = (static_cast<float>(WIN_W) * scale) / static_cast<float>(winSize.x);
    const float vh = (static_cast<float>(WIN_H) * scale) / static_cast<float>(winSize.y);
    baseView_.setViewport({{(1.f - vw) * 0.5f, (1.f - vh) * 0.5f}, {vw, vh}});
    baseView_.setSize({static_cast<float>(WIN_W), static_cast<float>(WIN_H)});
    baseView_.setCenter({static_cast<float>(WIN_W) * 0.5f,
                         static_cast<float>(WIN_H) * 0.5f});
    window_.setView(baseView_);

    // ── Glyph raster density (see text_cache.hpp) ──
    // `scale` IS intrinsically the logical→device ratio this view just
    // established, so glyphs are rasterized at the density they will actually
    // occupy. At the default 800×800 window scale == 1 and this is an exact
    // no-op (density 1 → one atlas texel per pixel, byte-identical output for
    // the A/B harness). APOC_TEXT_DENSITY pins it when a capture must not
    // depend on the window size.
    float density = scale;
    if (const char* v = std::getenv("APOC_TEXT_DENSITY"); v && *v) {
        const float forced = std::strtof(v, nullptr);
        if (forced > 0.f) density = forced;
    }
    textRasterDensity() = density;
}

void Game::startRun() {
    // Fresh run: reset everything the run owns, then enter Game.
    player_ = Player{};
    lastStepToggle_ = player_.stepToggle; // no phantom footstep on spawn
    survival_.reset();
    inv_ = Inventory{};
    held_ = ItemStack{}; // a stack on the cursor is session UI, never a run
    // The world's loot lives in CHESTS now (generated below); ground items
    // remain only for what ENEMIES drop during a run, so the floor starts
    // empty and every pickup was either opened or dropped on purpose.
    groundItems_.clear(); // no armed trap / lit fire from the previous run
    generateChests(chests_);           // deterministic containers + contents
    generateNPCs(npcs_);               // deterministic NPCs in safe rooms
    generateBuildings(buildings_, chests_, npcs_); // after loot/NPCs (no overlap)
    inBuilding_  = -1;                 // a fresh run starts outside
    buildingIdx_ = -1;
    interiorWalls_.clear();
    generateEnemies(enemies_);         // same zombie map every run
    // Room-entry alert bookkeeping: seed the mirror at the SPAWN room so
    // frame 1 can't fire a phantom alert, and clear every alert flag (fresh
    // generation already starts them idle — this is belt and braces, and it
    // keeps the invariant true after any future generator change).
    lastRoomR_ = std::clamp(static_cast<int>(player_.y / ROOM_PX), 0, ROOMS_N - 1);
    lastRoomC_ = std::clamp(static_cast<int>(player_.x / ROOM_PX), 0, ROOMS_N - 1);
    for (Enemy& e : enemies_)
        e.alerted = false;
    attackCd_ = attackFlash_ = hurtFlash_ = 0.f;
    hitStop_ = 0.f;
    shakeTime_ = shakeDur_ = shakeMag_ = 0.f;
    shakeOffX_ = shakeOffY_ = shakePhase_ = 0.f;
    attackNow_ = false;
    pickupIdx_ = -1;
    talkNpcIdx_ = -1; // no survivor under the fresh spawn
    chestIdx_ = -1;   // no chest under the fresh spawn
    campfireBurnCd_ = 0.f; // fuel accumulators reset with the run (v18)
    fireBurnCd_     = 0.f; // …the molotov patch clock too (v19)
    pickupTimer_ = 0;
    toastTimer_ = 0.f;
    autoSaveTimer_ = 0.f; // periodic autosave restarts with each run
    bannerTimer_ = 0.f;
    hudAlpha_ = 255.f; // last run may have faded it while over the HUD box
    lastBlockR_ = -1; // re-show the banner for the start district
    lastBlockC_ = -1;
    timeOfDay_ = MC_DAY_START_T; // fresh run opens at 06:00, in daylight
    days_      = 1;
    nightWarned_ = false; // no dusk seen yet — tonight's hint is still owed
    hordePending_ = false; // a fresh run inherits no horde request
    // Day 1's supply crate lands with the run: the clock is already at the
    // dawn it belongs to, so syncAirdrop only has to place it (announce off —
    // the spawn toast and the opening narration own the first seconds).
    airdropDay_ = 0;
    syncAirdrop(false);
    updateCameraTarget(camera_, player_);
    camera_.cx = camera_.tx;
    camera_.cy = camera_.ty;
    state_ = GameState::Game;
    // Screenshot bookkeeping: the spawn checkpoint must never reuse the
    // PREVIOUS run's scene frame — captureSlotShot falls back to a fresh
    // temp render until this run has actually been drawn once.
    sceneRendered_ = false;
    // New game overwrites, slot-store edition: clear EVERY slot (the old
    // single-slot save.dat was replaced wholesale by the spawn checkpoint,
    // so nothing old may survive), then write the spawn checkpoint as the
    // first slot of the fresh store (last thing, so it reflects the new run).
    clearAllSaves();
    writeNewSlot();
}

void Game::updateGame(float dt) {
    updateAutosave(dt);
    // Guards pace BEFORE the clock ticks: a fresh phase syncs to the
    // pre-tick timeOfDay_, then both advance by the same dt — so an
    // unheld patrolT is BIT-IDENTICAL to the clock all day (a save/load
    // and a test can compare the two directly).
    updateNPCPatrol(dt);
    updateClock(dt);
    updateTorchBurn(dt);    // Task 4: this frame's darkness decides the burn
    updateCampfireBurn(dt); // v18: placed fires spend fuel past dusk as well
    const auto [dirR, dirC] = updateInput();
    const auto [rr, rc, roomChanged] = updateDistrictAndRoom(dt);
    updateHorde(); // AFTER the district resolve: the denial reads this room
    syncAirdropGuards(); // …and so do the crate's sentries (world coords)
    const auto [before, sprint] = updateSprint(dirR, dirC, dt);
    updateCombat(dt);
    updateSurvivalStep(dt, before, sprint);
    if (!updateEnemiesStep(dt, roomChanged, rr, rc))
        return; // no camera/banner work on the death frame
    updatePickup();
    updateNPCTalk(); // recompute NPC under player every frame
    updateChestTarget(); // recompute chest under player every frame
    updateWorkbenchTarget(); // …and the workshop bench (inside only)
    updateShopTarget();      // …and the shop barter counter (inside only)
    updateSalvageTarget();   // …and the warehouse salvage press (inside only)
    updateVigilTarget();     // …and the chapel vigil altar (inside only)
    updateTriageTarget();    // …and the clinic triage cot (inside only)
    updateBuildingTarget(); // …and the door under the player (outside only)
    updateHudTimers(dt);
    updateCamera(dt);

    // (district resolution + banner timer moved to the top of this
    //  function — see the "District: resolve FIRST" block.)
}
int Game::run() {
    // Audio FIRST — before every env-var branch, so each harness below runs
    // with the sound system in its real state (spec order).
    audio_.init(modelsRoot_.parent_path() / "sounds");

    // ── Player options: read BEFORE every env pin and every harness, so a
    //    stored preference is the boot state and APOC_LANG / APOC_TOD (and
    //    any validation run) still override it — a test must never be
    //    steered by whatever a previous interactive session left in the
    //    file. Missing/corrupt file ⇒ defaults, never a failed boot. ──
    opts_ = loadOptions(optionsPath());
    lang_ = opts_.lang; // the persisted menu language wins over the ZH default
    applyOptions();     // volume faders reach Audio before the first sound
    // Validation runs never inherit an interactive session's preferences: an
    // APOC_SHOTS capture must frame the SHIPPED behaviour (a leftover
    // options.txt could otherwise flip the menu to English, silence the
    // shake the frame is there to photograph or stop the player walking over
    // loot), and APOC_AUTOSTART/APOC_PERF measure it. Defaults only — the
    // file is NOT rewritten here, a player's settings survive the run.
    // harnessDispatch() applies the same rule to every APOC_*_TEST gate.
    if (std::getenv("APOC_SHOTS") || std::getenv("APOC_AUTOSTART") ||
        std::getenv("APOC_PERF")) {
        opts_ = Options{};
        lang_ = opts_.lang;
        applyOptions();
    }

    // ── Legacy single-slot migration: a pre-slots save.dat (same payload
    //    format, no version bump) MOVES into saves/ as the first slot and
    //    the old file is removed — before every harness dispatch and
    //    before the menu draws, so Continue only ever sees slots. A later
    //    startRun clears the store anyway: "new game overwrites" semantics
    //    are unchanged from the single-slot era. ──
    if (const auto migrated = slots::migrateLegacy(legacySavePath(), savesDir());
        !migrated.empty())
        std::cout << "[slots] migrated legacy save.dat → "
                  << migrated.generic_string() << std::endl;

    // Harness dispatch (its own member — game_selftest.cpp is the harness
    // home, all APOC_* wiring in one TU): >=0 = exit with that code, -1 =
    // no env var matched and boot continues below.
    if (const int rc = harnessDispatch(); rc >= 0)
        return rc;

    // APOC_AUTOSTART=1: skip the menu (perf profiling wants the GAME state,
    // where update/draw/pickup all run — menu state measures almost nothing).
    if (std::getenv("APOC_AUTOSTART"))
        startRun();

    // APOC_TORCH: hand the run a torch and SELECT it before frame 0 — MUST
    // sit AFTER the AUTOSTART startRun() above, or the fresh-run reset wipes
    // the torch before the first frame. Armed AFTER startRun so the light
    // pool target is the torch radius from the FIRST render (lightROut_ is
    // still -1 there → it snaps to the settled value, no boot sweep). The
    // smoothing itself is asserted in APOC_TORCH_TEST; this only arms the
    // A/B screenshot (torch vs bare hands at the same APOC_TOD).
    if (const char* th = std::getenv("APOC_TORCH"); th && *th && *th != '0') {
        if (state_ != GameState::Game)
            startRun(); // works with or without APOC_AUTOSTART
        if (inv_.add(ItemType::Torch, -1))
            for (int i = 0; i < HOTBAR_SLOTS; ++i)
                if (inv_.slots[i].count > 0 &&
                    inv_.slots[i].type == ItemType::Torch) {
                    inv_.selected = i; // selecting IS holding (step C rule)
                    break;
                }
        std::cout << "[torch] equipped, selected slot " << inv_.selected
                  << ", lightROut_ settles to the torch radius at frame 0"
                  << std::endl;
    }


    // APOC_PERF=1: per-stage frame timing, averaged over 300 frames, printed
    // to stderr. Splits CPU cost into events/update/render/display so the
    // stutter source is a number, not a guess.
    const bool perf = std::getenv("APOC_PERF") != nullptr;
    unsigned   perfN = 0;
    double     pEvt = 0, pUpd = 0, pRen = 0, pDis = 0, pFrame = 0, pFrameMax = 0;
    double     pWorld = 0, pGround = 0, pEnemy = 0, pPost = 0, pSpr = 0, pBars = 0, pHotbar = 0, pToast = 0;
    const auto tick = std::chrono::steady_clock::now;
    const auto us = [](auto a, auto b) {
        return std::chrono::duration_cast<std::chrono::duration<double, std::micro>>(b - a).count();
    };

    // ── Validation hooks (established APOC_* pattern, validation only) ──
    // APOC_TOD=<0..1> pins the day/night clock so a dump can capture a
    // specific moment (0.95 = 22:48, deep night). Parsed ONCE here, then
    // RE-APPLIED every frame inside the loop (below) while the variable is
    // set: timeOfDay_ otherwise advances on wall-clock dt, so one-once
    // pinning still drifted by frame 90 — and at night, where darkness() >
    // 0, that drift moved pixels (two same-env runs of a midnight shot
    // differed). With the per-frame pin, tod is a constant of the run, the
    // night grade reproduces exactly, and the hook's own promise ("pins …
    // so a dump can capture a specific moment") finally holds. The day
    // frames never showed it because dark ≡ 0 collapses the grade there.
    float todPin = -1.f;
    if (const char* tv = std::getenv("APOC_TOD"); tv && *tv) {
        const float t = std::strtof(tv, nullptr);
        if (t >= 0.f && t < 1.f) {
            todPin   = t;
            timeOfDay_ = t; // also effective outside Game (menu shots)
        }
    }
    // APOC_LANG=en|zh: start in the other language so the localized UI can
    // be photographed — the 语言 row is interactive and there is no input
    // injection available to a validation run. Like every APOC_* hook it
    // does nothing when the variable is absent.
    if (const char* lv = std::getenv("APOC_LANG"); lv && *lv)
        lang_ = (lv[0] == 'e' || lv[0] == 'E') ? Lang::EN : Lang::ZH;
    // APOC_SHOTS=<dir> (frame APOC_SHOTS_N, default 90) captures the window
    // framebuffer from INSIDE the loop — in-process capture is the only
    // reliable one under a session lock (grim/import grab the wrong
    // surface). APOC_HURT=1 forces one hurt pulse on the frame before the
    // dump so the red edge vignette can be photographed.
    const char* shotDir = std::getenv("APOC_SHOTS");
    // Screenshot runs are read-only for the player: the WM gives the window
    // focus when a shoot starts, so anything typed during the ~6 s run would
    // otherwise steer the character (measured: a stray "S" moved the player
    // 43 px and broke a baseline that was otherwise byte-stable). Validation
    // only — no gameplay run sets APOC_SHOTS (see inputMuted_).
    inputMuted_ = shotDir != nullptr;
    unsigned    shotN   = 90;
    if (const char* v = std::getenv("APOC_SHOTS_N"); v && *v) {
        // Validate before the cast: atoi("junk")→0 makes `frameIdx+1 ==
        // shotN` true at frame −1…i.e. never for unsigned BUT a literal
        // "0" makes the dump arm at frame 0 (−1 wrap), and "-5" becomes a
        // ~4-billion-frame wait that can never fire. Out-of-range → default.
        const long n = std::strtol(v, nullptr, 10);
        shotN = (n >= 1 && n <= 1000000) ? static_cast<unsigned>(n) : 90u;
    }
    unsigned frameIdx = 0;

    // APOC_SWING=1: force exactly ONE real swing a few frames before the
    // dump (frame 60 when no dump is requested) and drop a live target in
    // the player's facing lane, so the arc, the connect burst, the sparks
    // and the Swing → Hit(/Kill) audio path are photographed for real
    // instead of faked. APOC_SWING=kill gives that target 1 hp, so the
    // Sfx::Kill branch (and the big impact variant) is exercised for real
    // instead of reasoned about. Validation only: without the env var NOT ONE line
    // of this runs and the VFX system stays at fxLive_ == 0 (idle frames
    // cost one integer compare in updateAttackFx, nothing in the draw).
    const char*    swingEnv  = std::getenv("APOC_SWING");
    const bool     swingFx   = swingEnv != nullptr;
    // APOC_SWING=kill → the dummy has 1 hp, so the forced swing takes it down
    // and the Sfx::Kill branch (and the big impact variant) can be captured
    // for real instead of reasoned about.
    const bool     swingKill = swingEnv && swingEnv[0] == 'k';
    const unsigned swingN    = (shotDir && shotN >= 3) ? shotN - 3 : 60u;

    // APOC_UI=browser|confirm|load|craft|debug|bag|help|settings|map|dialogue:
    // drive that surface a few frames before the dump (same shotN-3 timing
    // as APOC_SWING, or frame 60 with no dump) so the screenshot catches it
    // in a REAL state instead of a faked one — `browser` opens the slot list
    // from wherever we are, `confirm` parks on the pause list with the
    // return-to-title dialog up, and `load` additionally takes the Enter
    // path 30 frames later (open → loadSlot → Game). Validation only:
    // without the env var no line of this runs.
    const char* uiEnv = std::getenv("APOC_UI");
    const unsigned uiN = (shotDir && shotN >= 3) ? shotN - 3 : 60u;

    sf::Clock clock;
    while (window_.isOpen()) {
        const auto t0 = tick();
        handleEvents();
        const auto t1 = tick();

        // FIX: clamp dt so a long stall (e.g. texture load hitch) can't
        // teleport the player.
        const float dt = std::min(clock.restart().asSeconds(), 1.f / 30.f);

        // APOC_SWING: arm the swing BEFORE this frame's updateGame, so the
        // arc is born here and is 3 frames old (= FX_SLASH_LIFE × 0.3) by
        // the time the dump reads the framebuffer — open, still bright,
        // sparks already spread.
        if (swingFx && frameIdx == swingN && state_ == GameState::Game) {
            // Target along the CURRENT facing: the half-plane gate passes
            // by construction. 74 px out = inside ATTACK_RANGE (110),
            // outside the 28 px point-blank radius, and 2 px clear of the
            // body boxes so the dummy cannot bite during the window.
            const sf::Vector2f f = facingVec(player_.dir);
            Enemy t{};
            t.id  = 0xEFEC7u;
            t.x   = player_.x + f.x * 74.f;
            t.y   = player_.y + f.y * 74.f; // same box convention: centre-x,
                                            // top-y, same height as player
            t.hp      = swingKill ? 1.f : ENEMY_HP;
            t.alive   = true;
            t.alerted = false; // stands its ground for the 3-frame window
            t.dir     = (f.x > 0.f) ? Dir::Left : (f.x < 0.f) ? Dir::Right
                        : (f.y < 0.f) ? Dir::Down : Dir::Up; // faces player
            t.rng     = t.id | 1u;
            enemies_.push_back(t);
            attackCd_  = 0.f;  // bypass PLAYER_ATTACK_CD
            attackNow_ = true; // consumed by updateGame below → real swing
            std::cout << "[swing-hook] frame " << frameIdx
                      << " forced swing, target at (" << t.x << ", " << t.y
                      << "), facing "
                      << static_cast<int>(player_.dir)
                      << (swingKill ? ", hp=1 (kill mode)" : "")
                      << std::endl;
        }

        // APOC_AIRDROP_GUARDS=1: walk the run to the ONE condition the guard
        // surfaces advertise — outdoors, in the crate's own room, off the
        // crate's box — so the REAL syncAirdropGuards() dispatch posts the
        // REAL pack on the next updateGame. Nothing is faked: no count is
        // written, no enemy is injected, no surface is bypassed; a player
        // who walked there sees exactly this. Fired 45 frames (0.75 s at
        // 60 fps) BEFORE uiN on purpose: the camera has to catch up with
        // the walk before the dump, AND APOC_UI's modal freezes the state —
        // a paused frame never runs updateGame (so it would never post).
        if (const char* ag = std::getenv("APOC_AIRDROP_GUARDS");
            ag && *ag && *ag != '0' && uiN >= 45 && frameIdx + 45 == uiN &&
            uiMode_ == UiModal::None) {
            if (state_ != GameState::Game)
                startRun();
            const sf::Vector2f ap = airdropPos(airdropDay_);
            inBuilding_ = -1;
            player_.x = ap.x - 120.f; // room-local (632,160): inside the
            player_.y = ap.y + 120.f; // walkable band, off the crate's box
            std::cout << "[airdrop] guards hook: walked to the crate's room"
                      << std::endl;
        }

        // APOC_AIRDROP_EMPTY=1: empty today's crate the way looting does —
        // every slot cleared — so the surfaces can be PHOTOGRAPHED on the
        // other half of their shared gate: the chip leaves the corner AND
        // the map drops its amber square (with the watch ring, and with
        // the pack still standing if APOC_AIRDROP_GUARDS walked there too:
        // an emptied box posts nobody, and syncAirdropGuards' early return
        // never touches a pack already on post). Fires 20 frames before
        // uiN — 25 AFTER the guards hook's walk — so the real updateGame
        // has already posted the pack on a FULL crate, and the emptied box
        // below meets sentries that are ALREADY standing. Nothing is faked:
        // the crate's own slots are the only state a player emptying it
        // changes.
        if (const char* ae = std::getenv("APOC_AIRDROP_EMPTY");
            ae && *ae && *ae != '0' && uiN >= 20 && frameIdx + 20 == uiN &&
            uiMode_ == UiModal::None) {
            if (state_ != GameState::Game)
                startRun();
            const sf::Vector2f ap = airdropPos(airdropDay_);
            for (Chest& c : chests_)
                if (c.x == ap.x && c.y == ap.y)
                    for (ItemStack& st : c.slots)
                        st = ItemStack{};
            std::cout << "[airdrop] empty hook: today's crate emptied"
                      << std::endl;
        }

        // APOC_CLEAR_BUILDING=1: empty ONE real building the way a run does
        // — enter (which generates the interior), strip every chest, let the
        // SAME refreshBuildingCleared the container screen calls latch the
        // flag, walk out — so the map can be PHOTOGRAPHED with its new
        // two-tone dots: one dim "spent" footprint among the bright ones
        // (rule 1: the photograph shows the state a player reaches, never a
        // faked flag). Picks the first building off the crate's cell (its
        // amber box is drawn OVER any dot there, exactly the content gate's
        // rule). Fires 20 frames before uiN — same cadence as the empty
        // hook — so APOC_UI=map opens AFTER the room was stripped.
        if (const char* cb = std::getenv("APOC_CLEAR_BUILDING");
            cb && *cb && *cb != '0' && uiN >= 20 && frameIdx + 20 == uiN &&
            uiMode_ == UiModal::None) {
            if (state_ != GameState::Game)
                startRun();
            if (inBuilding_ >= 0)
                exitBuilding(); // never record interior coords as "outside"
            const sf::Vector2f ap = airdropPos(airdropDay_);
            const int cc =
                std::min(ROOMS_N - 1, static_cast<int>(ap.x / ROOM_PX));
            const int rr =
                std::min(ROOMS_N - 1, static_cast<int>(ap.y / ROOM_PX));
            int pick = -1;
            for (int i = 0; i < static_cast<int>(buildings_.size()); ++i) {
                const Building& b = buildings_[static_cast<std::size_t>(i)];
                const int c = std::min(ROOMS_N - 1,
                                       static_cast<int>(b.x / ROOM_PX));
                const int r = std::min(ROOMS_N - 1,
                                       static_cast<int>(b.y / ROOM_PX));
                if (c != cc || r != rr) {
                    pick = i;
                    break;
                }
            }
            if (pick >= 0) {
                enterBuilding(pick);
                Building& b = buildings_[static_cast<std::size_t>(pick)];
                for (Chest& c : b.chests)
                    for (ItemStack& st : c.slots)
                        st = ItemStack{};
                refreshBuildingCleared();
                exitBuilding();
                toastTimer_ = 0.f; // the building-exit toast would paint
                                   // over the map (toasts draw ABOVE open
                                   // modals)
                std::cout << "[map] clear hook: building " << pick
                          << " stripped, cleared=" << (b.cleared ? 1 : 0)
                          << std::endl;
            }
        }

        // APOC_TALK_NPC=trader|librarian|guard|medic: walk the run ONTO that NPC
        // so the real updateNPCTalk() posts talkNpcIdx_ every frame and
        // APOC_UI's dialogue arm can press the REAL E door (startTalk)
        // through the real proximity scan. Nothing is faked: no talkNpcIdx_
        // is written and no uiMode_ is poked — a player who walked there
        // sees exactly this. 45 frames before uiN, same camera-catch-up
        // cadence as the guards hook, because APOC_UI's modal freezes
        // updateGame at uiN. Renamed from APOC_TALK_TRADER in batch 10: the
        // librarian's row needs the same walk, so the TARGET is a value;
        // batch 11 added the guard (walking onto a guard also HOLDS his
        // lane — updateNPCPatrol's freeze — so the dialogue cannot open on
        // a body that then paces away mid-sentence). Batch 12 added the
        // medic: his line one is the wound-care ad rule 1 audited, so his
        // shot has to photograph THAT line (an unknown value used to fall
        // through to the trader — medic would silently walk to the wrong
        // survivor).
        if (const char* tt = std::getenv("APOC_TALK_NPC");
            tt && *tt && *tt != '0' && uiN >= 45 && frameIdx + 45 == uiN &&
            uiMode_ == UiModal::None) {
            if (state_ != GameState::Game)
                startRun();
            const bool wantLibrarian =
                std::strcmp(tt, "librarian") == 0;
            const bool wantGuard = std::strcmp(tt, "guard") == 0;
            const bool wantMedic = std::strcmp(tt, "medic") == 0;
            const int want = wantLibrarian ? NPC_LIBRARIAN
                                           : wantGuard  ? NPC_GUARD
                                                       : wantMedic ? NPC_MEDIC
                                                                   : NPC_TRADER;
            int pick = -1;
            for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
                if (npcs_[static_cast<std::size_t>(i)].id == want) {
                    pick = i;
                    break;
                }
            if (pick >= 0) {
                const NPC& n = npcs_[static_cast<std::size_t>(pick)];
                inBuilding_ = -1; // survivors stand outdoors
                // Centre the player's reach square ON their box — the exact
                // overlap updateNPCTalk() looks for.
                player_.x = n.x + ITEM_BOX * 0.5f;
                player_.y =
                    n.y + ITEM_BOX * 0.5f - sprites_.drawHeight() * 0.5f;
                std::cout << "[dialogue] talk hook: walked to NPC " << pick
                          << " (id " << want << ")" << std::endl;
            } else {
                std::cout << "[dialogue] talk hook: no NPC of id " << want
                          << " in this world" << std::endl;
            }
        }

        // APOC_WATCH_NPC=guard|trader|librarian|medic|settler: stand in the
        // SAME room as that survivor but at the far corner — always outside
        // the talk overlap, so a guard keeps PACING while the shot is taken
        // (that is the whole point: APOC_TALK_NPC freezes him, this one
        // photographs the patrol). The corner is picked as the room point
        // farthest from his box, which keeps the player inside the walls
        // and the body on screen. 45 frames of camera catch-up, same
        // cadence as every other walk hook.
        if (const char* wn = std::getenv("APOC_WATCH_NPC");
            wn && *wn && *wn != '0' && uiN >= 45 && frameIdx + 45 == uiN &&
            uiMode_ == UiModal::None) {
            if (state_ != GameState::Game)
                startRun();
            int want = NPC_TRADER; // "trader" — and any typo defaults, as tt does
            if (std::strcmp(wn, "librarian") == 0)
                want = NPC_LIBRARIAN;
            else if (std::strcmp(wn, "guard") == 0)
                want = NPC_GUARD;
            else if (std::strcmp(wn, "medic") == 0)
                want = NPC_MEDIC;
            else if (std::strcmp(wn, "settler") == 0)
                want = NPC_SETTLER;
            int pick = -1;
            for (int i = 0; i < static_cast<int>(npcs_.size()); ++i)
                if (npcs_[static_cast<std::size_t>(i)].id == want) {
                    pick = i;
                    break;
                }
            if (pick >= 0) {
                const NPC& n = npcs_[static_cast<std::size_t>(pick)];
                inBuilding_ = -1; // survivors stand outdoors
                const float phw = sprites_.halfWidth();
                const float pdh = sprites_.drawHeight();
                const float roomX =
                    static_cast<float>(static_cast<int>(n.x / ROOM_PX)) * ROOM_PX;
                const float roomY =
                    static_cast<float>(static_cast<int>(n.y / ROOM_PX)) * ROOM_PX;
                // Four legal stands (inside the wall rim), keep the one
                // farthest from his box: distance is what guarantees the
                // talk overlap never fires, so he never halts for us.
                const float cand[4][2] = {
                    {roomX + WALL_THICK + phw + 40.f,
                     roomY + WALL_THICK + pdh + 40.f},
                    {roomX + ROOM_PX - WALL_THICK - phw - 40.f,
                     roomY + WALL_THICK + pdh + 40.f},
                    {roomX + WALL_THICK + phw + 40.f,
                     roomY + ROOM_PX - WALL_THICK - pdh - 40.f},
                    {roomX + ROOM_PX - WALL_THICK - phw - 40.f,
                     roomY + ROOM_PX - WALL_THICK - pdh - 40.f},
                };
                float best = -1.f;
                for (const auto& c : cand) {
                    const float dx = c[0] - (n.x + ITEM_BOX * 0.5f);
                    const float dy = c[1] - (n.y + ITEM_BOX * 0.5f);
                    const float d2 = dx * dx + dy * dy;
                    if (d2 > best) {
                        best = d2;
                        player_.x = c[0];
                        player_.y = c[1];
                    }
                }
                std::cout << "[watch] watch hook: NPC " << pick << " (id "
                          << want << ") at (" << n.x << ", " << n.y
                          << "), player at (" << player_.x << ", "
                          << player_.y << ")" << std::endl;
            } else {
                std::cout << "[watch] watch hook: no NPC of id " << want
                          << " in this world" << std::endl;
            }
        }

        // APOC_UI: arm the save-system UI once, before this frame's update.
        // state_ decides where it lands (menu → over the menu, autostart →
        // over the pause list), so both surfaces can be photographed.
        if (uiEnv && frameIdx == uiN && uiMode_ == UiModal::None) {
            if (std::strcmp(uiEnv, "browser") == 0) {
                if (state_ != GameState::Menu) {
                    state_ = GameState::Pause;
                }
                openBrowser();
            } else if (std::strcmp(uiEnv, "load") == 0) {
                // Same as `browser`, then (below) Enter on the selected row
                // 30 frames later — the ONE path that actually loads a slot,
                // exercised end-to-end instead of reasoned about.
                if (state_ != GameState::Menu) {
                    state_ = GameState::Pause;
                }
                openBrowser();
            } else if (std::strcmp(uiEnv, "craft") == 0) {
                // Craft panel over the live run: stock ONE recipe's
                // materials so the screenshot shows ROWS (not the
                // empty-state line) — arm → shot is 3 frames of updateGame,
                // exactly the browser/confirm cadence. startRun ONLY when
                // something else didn't already open one (APOC_AUTOSTART
                // above), or the fresh-run reset would wipe THIS hook's
                // stocked materials too — the hook-eats-hook race the
                // TORCH hook was bitten by first.
                if (state_ != GameState::Game)
                    startRun();
                inv_.add(ItemType::Cloth, -1);
                inv_.add(ItemType::Cloth, -1);
                inv_.add(ItemType::Alcohol, -1);
                openCraftModal();
                std::cout << "[ui] craft panel armed (visible recipes: "
                          << recipeVisibleCount(inv_) << ")" << std::endl;
            } else if (std::strcmp(uiEnv, "debug") == 0) {
                // Debug panel over a fresh run — the MENU ROW's exact path
                // (flag → startRun → panel). No clock forcing: the shot at
                // uiN is simply the spawn state under the panel.
                debugMode_ = true;
                if (state_ != GameState::Game)
                    startRun();
                openDebugModal();
                std::cout << "[ui] debug panel armed (rows: " << DEBUG_UI_COUNT
                          << ", sel " << debugSel_ << ")" << std::endl;
            } else if (std::strcmp(uiEnv, "bag") == 0) {
                // Bag panel over a stocked run: two scattered stacks so the
                // shot shows real content, not the empty-state line. Same
                // 3-frame arm→shot cadence as `craft`. Validation only.
                if (state_ != GameState::Game)
                    startRun();
                inv_.add(ItemType::Bread, -1);
                inv_.add(ItemType::Bread, -1);
                inv_.add(ItemType::Water, -1);
                uiMode_ = UiModal::Inventory;
                state_  = GameState::Pause;
                invCursor_ = inv_.selected;
                std::cout << "[ui] bag armed (cells: "
                          << (inv_.slots[0].count > 0 ? 1 : 0) + (inv_.slots[1].count > 0 ? 1 : 0)
                          << ")" << std::endl;
            } else if (std::strcmp(uiEnv, "pause") == 0) {
                // The pause list BARE (nothing on top of it): the surface
                // the Controls and Settings rows live in, photographed
                // without a modal covering it. Needs a run to pause, so it
                // starts one the way the craft/debug/map arms do.
                if (state_ != GameState::Game)
                    startRun();
                state_ = GameState::Pause;
                std::cout << "[ui] pause list armed" << std::endl;
            } else if (std::strcmp(uiEnv, "settings") == 0) {
                // Settings through the SAME row a click takes (main menu
                // over the title, the pause row once a run exists), so the
                // shot can only ever show a state a player reaches: the
                // modal, its seven rows and the pointer/keyboard highlight
                // rule all come from that path. Screenshot runs read no
                // pointer, so the frame shows the keyboard cursor's row —
                // exactly what a mouse-off-rows player sees.
                if (state_ == GameState::Menu) {
                    activateMainMenuEntry(MENU_SETTINGS);
                } else {
                    state_ = GameState::Pause;
                    activatePauseEntry(PAUSE_SETTINGS);
                }
                std::cout << "[ui] settings armed (rows: " << SET_ROWS
                          << ", cursor " << setRow_ << ")" << std::endl;
            } else if (std::strcmp(uiEnv, "confirm") == 0) {
                state_      = GameState::Pause;
                uiMode_     = UiModal::Confirm;
                uiFromPause_ = true;
                std::cout << "[ui] confirm dialog armed" << std::endl;
            } else if (std::strcmp(uiEnv, "help") == 0) {
                // Controls page over the pause list (the same modal either
                // menu row opens). state_ stays whatever it was: with
                // APOC_AUTOSTART the shot shows the page over the run.
                uiMode_ = UiModal::Help;
                std::cout << "[ui] help page armed" << std::endl;
            } else if (std::strcmp(uiEnv, "map") == 0) {
                // Tab map over a live run, through the SAME openMapModal()
                // the key uses — freeze, focus trap and read-only panel all
                // come from that path, so the shot can only ever show a
                // state a player can reach (never a faked uiMode_ poke).
                if (state_ != GameState::Game)
                    startRun();
                openMapModal();
                std::cout << "[ui] world map armed (day " << days_
                          << ", crate room from airdropPos(" << airdropDay_
                          << "))" << std::endl;
            } else if (std::strcmp(uiEnv, "dialogue") == 0) {
                // The trader's dialogue over the live run, opened by the
                // REAL talk door (the E branch extracted as startTalk) after
                // APOC_TALK_NPC walked us onto them — so the shot can only
                // show a state a player reaches: proximity scan → E → box.
                // Stock BOTH barter currencies (the four materials the
                // trader table takes + the librarian's book — which deal
                // applies depends on WHO we walked to) so the T press below
                // executes a real trade and the shot carries the receipt
                // toast over the gold offer row.
                if (state_ != GameState::Game)
                    startRun();
                for (int i = 0; i < 5; ++i) {
                    inv_.add(ItemType::Herb, -1);
                    inv_.add(ItemType::Alcohol, -1);
                    inv_.add(ItemType::Plank, -1);
                    inv_.add(ItemType::Cloth, -1);
                }
                inv_.add(ItemType::Book, -1);
                // Only knock when the REAL preconditions hold (the same
                // ones game_input's E chain reads): loot underfoot would
                // swallow the press, so pressing blind would photograph a
                // lie either way.
                if (talkNpcIdx_ >= 0 && pickupIdx_ < 0 && chestIdx_ < 0)
                    onKeyPressed(sf::Keyboard::Key::E);
                std::cout << "[ui] dialogue armed (talk target: "
                          << talkNpcIdx_ << ", mode: "
                          << static_cast<int>(uiMode_) << ")" << std::endl;
            }
        }
        if (uiEnv && std::strcmp(uiEnv, "load") == 0 &&
            frameIdx == uiN + 30 && uiMode_ == UiModal::Browser)
            loadBrowserSlot(); // Enter-equivalent on the selected row

        // APOC_UI=dialogue, two frames before the shot: press T — the offer
        // row's OWN key, through handleModalKey's real dispatch — so the
        // frame carries both halves of the feature: the gold offer row and
        // the receipt toast it promised. A failed trade would photograph
        // its refusal toast instead, which is also the truth. Only where an
        // offer actually exists (the SAME predicate handleModalKey's T arm
        // reads, so press and paint cannot drift): on anyone else T is just
        // a key under the any-key contract, so a blind press would ADVANCE
        // the line and photograph page two of that survivor's dialogue —
        // batch 12 needs the medic's line ONE.
        if (uiEnv && std::strcmp(uiEnv, "dialogue") == 0 &&
            frameIdx == uiN + 1 && uiMode_ == UiModal::Dialogue &&
            talkNpcIdx_ >= 0 &&
            talkNpcIdx_ < static_cast<int>(npcs_.size()) &&
            (npcTradeOffer(npcs_[static_cast<std::size_t>(talkNpcIdx_)])
                 .valid ||
             librarianTradeOffer(
                 npcs_[static_cast<std::size_t>(talkNpcIdx_)])
                 .valid))
            handleModalKey(sf::Keyboard::Key::T);

        // APOC_TOD per-frame re-pin: BEFORE updateGame (which advances the
        // clock), while the variable is set — validation-only, zero effect
        // on a normal run.
        if (todPin >= 0.f)
            timeOfDay_ = todPin;

        if (state_ == GameState::Game) {
            // Hit-stop: a connect freezes the simulation for a blink. Nothing
            // else in the frame is skipped — render still runs — so the
            // freeze reads as impact, not as a dropped frame.
            if (hitStop_ > 0.f)
                hitStop_ = std::max(0.f, hitStop_ - dt);
            else
                updateGame(dt);
        }
        const auto t2 = tick();

        if (shotDir && frameIdx + 1 == shotN && std::getenv("APOC_HURT"))
            hurtFlash_ = PLAYER_HURT_FLASH;

        if (state_ == GameState::Menu)
            renderMenu(dt);
        else
            renderGameAndPause(dt);
        const auto t3 = tick();

        if (shotDir && frameIdx == shotN) {
            std::filesystem::path dir(shotDir);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const auto capture = [&](const char* tag) {
                sf::Texture cap(window_.getSize());
                cap.update(window_);
                const std::filesystem::path file = dir /
                    ("frame_" + std::to_string(frameIdx) + tag + ".png");
                std::cout << "[shots] "
                          << (cap.copyToImage().saveToFile(file)
                                  ? file.generic_string()
                                  : "FAILED " + file.generic_string())
                          << std::endl;
            };
            capture("_on");
            // Same frame, plain path: the world is re-rendered from the
            // EXACT same state (no update in between), so the A/B pair
            // differs only by the shader — HUD/text included.
            // Menus are drawn straight to the window and never pass through
            // the composite, so there is no shader path to A/B there — and
            // re-rendering with renderGameAndPause() from Menu state would
            // paint a GAME frame over the menu shot. Skip the _off twin.
            if (post_.ok && state_ != GameState::Menu) {
                const bool fxWas = post_.ok;
                const float hudWas = hudAlpha_;
                post_.ok = false;
                renderGameAndPause(dt);
                post_.ok = fxWas;
                hudAlpha_ = hudWas;
                capture("_off");
            }
        }

        window_.display();
        const auto t4 = tick();

        if (perf) {
            const double fUs = us(t0, t4);
            pEvt += us(t0, t1); pUpd += us(t1, t2);
            pRen += us(t2, t3); pDis += us(t3, t4);
            pFrame += fUs;
            if (fUs > pFrameMax) pFrameMax = fUs;
            // lastStage_/hud* are only written by renderGameAndPause — on menu
            // frames they'd re-add the last game frame's times, corrupting the split.
            if (state_ != GameState::Menu) {
                pWorld += lastStage_.world; pGround += lastStage_.ground;
                pEnemy += lastStage_.enemy; pPost += lastStage_.post;
                pSpr   += hudSprite_; pBars += hudBars_; pHotbar += hudHot_;
                pToast += lastStage_.toast;
            }
            if (++perfN >= 300) {
                std::fprintf(stderr,
                    "[Apocalypse] perf/300f: frame %.2f ms (max %.2f) | "
                    "events %.3f | update %.3f | render %.2f | display %.2f ms\n"
                    "  render-split: world %.3f | ground %.3f | entities %.3f | "
                    "post %.3f | hudalpha %.3f | bars %.3f | hotbar %.3f | toast %.3f ms\n",
                    pFrame / perfN / 1000.0, pFrameMax / 1000.0,
                    pEvt / perfN / 1000.0, pUpd / perfN / 1000.0,
                    pRen / perfN / 1000.0, pDis / perfN / 1000.0,
                    pWorld / perfN / 1000.0, pGround / perfN / 1000.0,
                    pEnemy / perfN / 1000.0, pPost / perfN / 1000.0,
                    pSpr / perfN / 1000.0, pBars / perfN / 1000.0,
                    pHotbar / perfN / 1000.0, pToast / perfN / 1000.0);
                perfN = 0; pEvt = pUpd = pRen = pDis = pFrame = pFrameMax = 0;
                pWorld = pGround = pEnemy = pPost = pSpr = pBars = pHotbar = pToast = 0;
            }
        }
        ++frameIdx;
    }
    return 0;
}
