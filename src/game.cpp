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

Game::Game(const char* argv0)
    : window_(sf::VideoMode({WIN_W, WIN_H}), "Apocalypse - Zelda I Style")
    , baseView_(sf::FloatRect({0.f, 0.f},
                              {static_cast<float>(WIN_W),
                               static_cast<float>(WIN_H)})) {
    window_.setFramerateLimit(60);
    // FIX: SFML 3's KeyPressed event has no `repeat` flag, so auto-repeat can
    // only be suppressed here. Without it, holding Esc toggles pause every
    // repeat tick (flicker) and holding Up/Down sprints through menu items.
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
        if (uiFont_.openFromFile(p.string())) { uiFontOk_ = true; fontPath = p; break; }
    if (uiFontOk_) {
        // Atlas filter: at this game's 1:1 800×800 view with the integer
        // anchors placeText() enforces, smooth on/off render BYTE-IDENTICAL
        // glyphs (measured: 0 differing pixels) — the filter was never the
        // blur; fractional anchors were (−27% edge gradient under linear).
        // Nearest is chosen so the atlas can never interpolate at all.
        uiFont_.setSmooth(false);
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
}

void Game::startRun() {
    // Fresh run: reset everything the run owns, then enter Game.
    player_ = Player{};
    lastStepToggle_ = player_.stepToggle; // no phantom footstep on spawn
    survival_.reset();
    inv_ = Inventory{};
    generateGroundItems(groundItems_); // deterministic: same world each run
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
    attackNow_ = false;
    pickupIdx_ = -1;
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
    updateClock(dt);
    updateTorchBurn(dt); // Task 4: this frame's darkness decides the burn
    const auto [dirR, dirC] = updateInput();
    const auto [rr, rc, roomChanged] = updateDistrictAndRoom(dt);
    const auto [before, sprint] = updateSprint(dirR, dirC, dt);
    updateCombat(dt);
    updateSurvivalStep(dt, before, sprint);
    if (!updateEnemiesStep(dt, roomChanged, rr, rc))
        return; // no camera/banner work on the death frame
    updatePickup();
    updateHudTimers(dt);
    updateCamera(dt);

    // (district resolution + banner timer moved to the top of this
    //  function — see the "District: resolve FIRST" block.)
}
int Game::run() {
    // Audio FIRST — before every env-var branch, so each harness below runs
    // with the sound system in its real state (spec order).
    audio_.init(modelsRoot_.parent_path() / "sounds");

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

    // Offscreen pixel assertions (APOC_SELFTEST=1): render each frame into a
    // RenderTexture with the game's own code path and check aspect/anchors.
    int exitCode = 0;
    if (runSpriteSelfTest(window_, sprites_, playerDir_, exitCode))
        return exitCode;

    // Save round-trip (APOC_SAVE_TEST=1): mutate → save → scramble → load
    // → assert, then exit — the window loop never runs.
    if (const char* st = std::getenv("APOC_SAVE_TEST"); st && *st && *st != '0')
        return saveSelfTest();

    // Sound effects (APOC_AUDIO_TEST=1): buffers, device, playback and mute
    // gating — then exit without entering the main loop.
    if (const char* at = std::getenv("APOC_AUDIO_TEST"); at && *at && *at != '0')
        return audioSelfTest();

    // Contact/penetration regression (APOC_COLLISION_TEST=1): a fixed
    // mini-scene drives updateEnemies/playerAttack directly — the zombie
    // must stop at the penetration cap yet keep biting, and a zombie
    // centred in the player's body must be hittable from any facing.
    if (const char* ct = std::getenv("APOC_COLLISION_TEST"); ct && *ct && *ct != '0')
        return collisionSelfTest();

    // Night gameplay couplings (APOC_NIGHT_TEST=1): chase speed, first-contact
    // mercy (and its non-scaling repeat cadence) and the Safe-zone rest
    // interval, each asserted at noon / dusk / midnight by driving the free
    // functions with an explicit darkness() — no gameplay frame runs.
    if (const char* nt = std::getenv("APOC_NIGHT_TEST"); nt && *nt && *nt != '0')
        return nightSelfTest();

    // Torch pool (task 3e, APOC_TORCH_TEST=1): the two pure radius helpers
    // + the selector — runs BEFORE the window loop like every APOC_* harness.
    if (const char* tt = std::getenv("APOC_TORCH_TEST"); tt && *tt && *tt != '0')
        return torchSelfTest();

    // Item/loot contracts (APOC_ITEMS_TEST=1): material drop placement by
    // district flavour (determinism + legacy Safe/General rules), the
    // non-consumable E gate, and a save-format-v4 round-trip.
    if (const char* it = std::getenv("APOC_ITEMS_TEST"); it && *it && *it != '0')
        // Two halves under ONE env var (contentSelfTest split off when the
        // content batch pushed part 1 past 600 lines): OR the results so
        // either half failing fails the test — an assertion counts wherever
        // it runs, the split moved text, not coverage.
        return itemsSelfTest() | contentSelfTest();

    // Rolling slot store (APOC_SLOTS_TEST=1): legacy migration, the
    // 8-slot prune, full round-trip, corrupt-slot removal and clearAll —
    // then exit without entering the main loop.
    if (const char* sT = std::getenv("APOC_SLOTS_TEST"); sT && *sT && *sT != '0')
        return slotsSelfTest();

    // ── Cross-build save round-trip (APOC_LOAD_TEST=<slot.apoc>): parse the
    //    given slot (parse-only half), apply it to the run, re-snapshot and
    //    write a NEW slot, print its path and exit. Two builds fed the SAME
    //    input file must produce byte-equal payloads — the READ half of save
    //    compatibility across a refactor (the WRITE half is the deterministic
    //    spawn checkpoint: two runs of the same binary yield byte-equal
    //    payloads too, filenames aside). Isolated harness: uses the normal
    //    slot store beside the executable, one slot in → exactly one out.
    //    Validation only, established APOC_* pattern; without the env var
    //    not one line of this runs.
    if (const char* lt = std::getenv("APOC_LOAD_TEST"); lt && *lt) {
        if (!loadSlot(lt)) {
            std::printf("[loadtest] FAIL: could not load %s\n", lt);
            return 1;
        }
        clearAllSaves();
        const std::filesystem::path out = slots::write(savesDir(), makeSaveState());
        if (out.empty()) {
            std::printf("[loadtest] FAIL: could not re-write slot\n");
            return 1;
        }
        std::printf("[loadtest] OK %s\n", out.generic_string().c_str());
        return 0;
    }

    // APOC_AUTOSTART=1: skip the menu (perf profiling wants the GAME state,
    // where update/draw/pickup all run — menu state measures almost nothing).
    if (std::getenv("APOC_AUTOSTART"))
        startRun();

    // APOC_TORCH: hand the run a torch and SELECT it before frame 0 — MUST
    // sit AFTER the AUTOSTART startRun() above, or the fresh-run reset wipes
    // the torch before the first frame., so the
    // pool target is the torch radius from the FIRST render (lightROut_ is
    // still -1 there → it snaps to the settled value, no boot sweep). The
    // smoothing itself is asserted in APOC_TORCH_TEST; this only arms the
    // A/B screenshot (torch vs bare hands at the same APOC_TOD).
    if (const char* th = std::getenv("APOC_TORCH"); th && *th && *th != '0') {
        if (state_ != GameState::Game)
            startRun(); // works with or without APOC_AUTOSTART
        if (inv_.add(ItemType::Torch))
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

    // APOC_UI=browser|confirm|load: drive the save-system UI a few frames
    // before the dump (same shotN-3 timing as APOC_SWING, or frame 60 with
    // no dump) so the screenshot catches it in a REAL state instead of a
    // faked one — `browser` opens the slot list from wherever we are,
    // `confirm` parks on the pause list with the return-to-title dialog up,
    // and `load` additionally takes the Enter path 30 frames later (open →
    // loadSlot → Game). Validation only: without the env var no line of
    // this runs.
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

        // APOC_UI: arm the save-system UI once, before this frame's update.
        // state_ decides where it lands (menu → over the menu, autostart →
        // over the pause list), so both surfaces can be photographed.
        if (uiEnv && frameIdx == uiN && uiMode_ == UiModal::None) {
            if (std::strcmp(uiEnv, "browser") == 0) {
                if (state_ != GameState::Menu) {
                    state_   = GameState::Pause;
                    pauseSel_ = PAUSE_LOAD;
                }
                openBrowser();
            } else if (std::strcmp(uiEnv, "load") == 0) {
                // Same as `browser`, then (below) Enter on the selected row
                // 30 frames later — the ONE path that actually loads a slot,
                // exercised end-to-end instead of reasoned about.
                if (state_ != GameState::Menu) {
                    state_   = GameState::Pause;
                    pauseSel_ = PAUSE_LOAD;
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
                inv_.add(ItemType::Cloth);
                inv_.add(ItemType::Cloth);
                inv_.add(ItemType::Alcohol);
                openCraftModal();
                std::cout << "[ui] craft panel armed (visible recipes: "
                          << recipeVisibleCount(inv_) << ")" << std::endl;
            } else if (std::strcmp(uiEnv, "confirm") == 0) {
                state_      = GameState::Pause;
                pauseSel_   = PAUSE_MAIN_MENU;
                uiMode_     = UiModal::Confirm;
                uiFromPause_ = true;
                confirmSel_ = 0;
                std::cout << "[ui] confirm dialog armed" << std::endl;
            }
        }
        if (uiEnv && std::strcmp(uiEnv, "load") == 0 &&
            frameIdx == uiN + 30 && uiMode_ == UiModal::Browser)
            loadBrowserSlot(); // Enter-equivalent on the selected row

        // APOC_TOD per-frame re-pin: BEFORE updateGame (which advances the
        // clock), while the variable is set — validation-only, zero effect
        // on a normal run.
        if (todPin >= 0.f)
            timeOfDay_ = todPin;

        if (state_ == GameState::Game)
            updateGame(dt);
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
                          << (cap.copyToImage().saveToFile(file.string())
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
