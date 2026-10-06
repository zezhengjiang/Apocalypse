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

// Shorthand for the SFX hook call sites below (Audio::Sfx is a nested enum).
using Sfx = Audio::Sfx;

// ── Water.png load-time background strip ──────────────────────────────
// Water.png's exporter can only write an opaque WHITE background, so the
// icon would otherwise draw as a white 26×26 block. The SOURCE FILE IS NEVER
// MODIFIED — the strip runs once, here, on the sf::Image between
// loadFromFile() and tex.loadFromImage().
//
// A global white colour-key is FORBIDDEN: the bottle's own highlights and
// label are white too and sit INSIDE the object, so a plain
// "every pixel with r,g,b >= 245 → transparent" pass would punch holes in the
// artwork. What separates background from object is CONNECTIVITY: only the
// background white is 4-connected to the image border. Hence an EDGE-SEEDED
// flood fill — border pixels are the seeds, expansion walks only to
// qualifying 4-neighbours, and only pixels actually reached are cleared.
// Iterative (explicit stack): 344×415 ≈ 142k pixels, no recursion.
namespace {

// May this pixel be part of the BACKGROUND? alpha == 0 (already transparent)
// or all of r,g,b >= 245 (near-white within compression/AA tolerance).
// NOTE: this test alone does NOT clear anything — it only gates which pixels
// the edge flood may consume, which is what shields the interior white.
bool isStripBackground(const sf::Color& c) {
    return c.a == 0 || (c.r >= 245 && c.g >= 245 && c.b >= 245);
}

// Edge-seeded, 4-connected, iterative flood. Consumed pixels get alpha = 0
// and NOTHING else is touched (RGB preserved, so the AA fringe under the
// bottle keeps its colour). Returns the number of pixels stripped.
std::size_t stripBackgroundFlood(sf::Image& img) {
    const sf::Vector2u sz = img.getSize();
    const unsigned w = sz.x;
    const unsigned h = sz.y;
    if (w == 0 || h == 0) return 0;

    const std::size_t n = static_cast<std::size_t>(w) * h;
    std::vector<std::uint8_t> seen(n, 0);
    // Explicit LIFO stack of pixel indices. seen[] is set at PUSH time, so
    // no pixel is ever queued twice and the stack stays bounded by the
    // frontier, not by the image area.
    std::vector<std::uint32_t> stack;
    stack.reserve(1024);

    const auto idx = [w](unsigned x, unsigned y) {
        return static_cast<std::size_t>(y) * w + x;
    };
    // Queue a pixel only if it qualifies as background and isn't queued yet.
    const auto trySeed = [&](unsigned x, unsigned y) {
        const std::size_t i = idx(x, y);
        if (seen[i]) return;
        if (!isStripBackground(img.getPixel({x, y}))) return;
        seen[i] = 1;
        stack.push_back(static_cast<std::uint32_t>(i));
    };

    // Seeds: EVERY qualifying pixel on the image border (all four edges).
    for (unsigned x = 0; x < w; ++x) {
        trySeed(x, 0);
        trySeed(x, h - 1);
    }
    for (unsigned y = 0; y < h; ++y) {
        trySeed(0, y);
        trySeed(w - 1, y);
    }

    std::size_t stripped = 0;
    while (!stack.empty()) {
        const std::uint32_t i = stack.back();
        stack.pop_back();
        const unsigned x = i % w;
        const unsigned y = i / w;
        const sf::Color c = img.getPixel({x, y});
        img.setPixel({x, y}, sf::Color(c.r, c.g, c.b, 0)); // alpha only
        ++stripped;
        // 4-connectivity (no diagonals): expand to qualifying neighbours.
        if (x > 0)     trySeed(x - 1, y);
        if (x + 1 < w) trySeed(x + 1, y);
        if (y > 0)     trySeed(x, y - 1);
        if (y + 1 < h) trySeed(x, y + 1);
    }
    return stripped;
}

// Post-condition 1: every corner pixel is transparent — the flood really did
// start from (and clear) the border, not from somewhere inside the object.
bool cornersTransparent(const sf::Image& img) {
    const sf::Vector2u sz = img.getSize();
    if (sz.x == 0 || sz.y == 0) return false;
    const sf::Vector2u corners[4] = {{0u, 0u}, {sz.x - 1, 0u},
                                     {0u, sz.y - 1}, {sz.x - 1, sz.y - 1}};
    for (const sf::Vector2u c : corners)
        if (img.getPixel(c).a != 0) return false;
    return true;
}

// Post-condition 2: at least one fully opaque pixel survives — the flood ate
// background only and the bottle itself is still there.
bool objectPresent(const sf::Image& img) {
    const sf::Vector2u sz = img.getSize();
    for (unsigned y = 0; y < sz.y; ++y)
        for (unsigned x = 0; x < sz.x; ++x)
            if (img.getPixel({x, y}).a == 255) return true;
    return false;
}

// Facing unit vector (screen convention: +y is DOWN). enemy.cpp keeps its own
// copy inside ITS anonymous namespace; this one exists so the attack-VFX code
// can push the slash pivot in front of the body and drop the APOC_SWING test
// target in the facing lane without touching enemy.hpp/cpp at all — the
// collision harness's translation unit stays byte-for-byte as it was.
sf::Vector2f facingVec(Dir d) {
    switch (d) {
        case Dir::Up:    return {0.f, -1.f};
        case Dir::Left:  return {-1.f, 0.f};
        case Dir::Right: return {1.f, 0.f};
        default:         return {0.f, 1.f}; // Down
    }
}

} // namespace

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

    // ── Item artwork: models/things/<ItemType name>.png — the user-made
    //    item icons, one RGBA file per ItemType (filenames match the enum
    //    names exactly: Bread / CannedFood / Water / Medkit). Loaded ONCE
    //    here, right after the player sprites. loadFromFile returns false
    //    instead of throwing, so a missing file costs only that item's
    //    colour-square fallback and the game keeps running (the same
    //    graceful pattern as uiFontOk_ below). setSmooth(true): the art is
    //    ~344px-class and drawn into a 26px box, so it needs good
    //    minification.
    //    Water.png is the one exception: its exporter can only write an
    //    opaque WHITE background, so it goes through the load-time strip
    //    below — an EDGE-SEEDED flood fill clears exactly the white that is
    //    4-connected to the image border (see stripBackgroundFlood(), which
    //    also documents why a global white colour-key is forbidden: the
    //    bottle's white highlights/label are INSIDE the object and only
    //    border connectivity separates background from artwork). The source
    //    asset on disk is deliberately left untouched; the strip happens
    //    purely in memory, before tex.loadFromImage(). Bread/CannedFood/
    //    Medkit already ship proper alpha and stay on the direct
    //    loadFromFile path, unprocessed. ──
    constexpr const char* kItemTexNames[] = {
        "Bread", "CannedFood", "Water", "Medkit"};
    // Per-entry: strip the white background at load time? True ONLY for
    // Water (the white-background one); the other three have real alpha.
    constexpr bool kItemTexStripBg[] = {false, false, true, false};
    static_assert(sizeof(kItemTexNames) / sizeof(*kItemTexNames) ==
                      static_cast<std::size_t>(ItemType::Count),
                  "kItemTexNames must cover every ItemType, in enum order");
    static_assert(sizeof(kItemTexStripBg) / sizeof(*kItemTexStripBg) ==
                      static_cast<std::size_t>(ItemType::Count),
                  "kItemTexStripBg must cover every ItemType, in enum order");
    int itemTexLoaded = 0;
    std::string stripNote; // Water's strip evidence for the [itemtex] line
    for (std::size_t i = 0; i < itemTex_.size(); ++i) {
        const std::filesystem::path p =
            modelsRoot_ / "things" / (std::string(kItemTexNames[i]) + ".png");
        bool ok = false;
        if (kItemTexStripBg[i]) {
            // Water: load → edge-flood strip → verify → upload. The two
            // post-conditions double as the evidence in the log line: a
            // transparent corner proves the border was the seed, and a
            // surviving fully-opaque pixel proves the object wasn't eaten.
            // If either fails, treat it as a load failure (colour-square
            // fallback) rather than ship a half-stripped icon.
            sf::Image img;
            if (img.loadFromFile(p.string())) {
                const std::size_t stripped = stripBackgroundFlood(img);
                const bool cornerOk = cornersTransparent(img);
                const bool objectOk = objectPresent(img);
                const char* cornerStr = cornerOk ? "transparent" : "opaque";
                const char* objectStr = objectOk ? "present" : "missing";
                ok = cornerOk && objectOk && itemTex_[i].loadFromImage(img);
                if (ok) {
                    stripNote = std::string("Water bg: ") +
                                std::to_string(stripped) +
                                " px stripped, corner=" + cornerStr +
                                ", object=" + objectStr;
                } else {
                    stripNote = std::string("Water bg: FAILED (corner=") +
                                cornerStr + ", object=" + objectStr +
                                ") — colour-square fallback";
                    sf::err() << "[itemtex] " << kItemTexNames[i]
                              << " bg strip post-condition failed (corner="
                              << cornerStr << ", object=" << objectStr
                              << ") — colour-square fallback" << std::endl;
                }
            } else {
                sf::err() << "[itemtex] missing " << p.generic_string()
                          << " — colour-square fallback for "
                          << kItemTexNames[i] << std::endl;
            }
        } else {
            ok = itemTex_[i].loadFromFile(p.string());
            if (!ok)
                sf::err() << "[itemtex] missing " << p.generic_string()
                          << " — colour-square fallback for "
                          << kItemTexNames[i] << std::endl;
        }
        if (ok) {
            itemTex_[i].setSmooth(true);
            itemTexOk_[i] = true;
            ++itemTexLoaded;
        }
    }
    std::cout << "[itemtex] " << itemTexLoaded << "/" << itemTex_.size()
              << " loaded";
    if (!stripNote.empty()) std::cout << ", " << stripNote;
    std::cout << std::endl;

    // ── Attack VFX artwork: models/effects/*.png — the four directional
    //    slash arcs, the hit burst and the spark, all generated by
    //    generate_effects.py (2× art, real alpha, drawn at 0.5×). Loaded
    //    ONCE here, right after the item icons, on the same graceful
    //    contract as itemTexOk_: a missing file costs exactly that effect
    //    (its ok-flag stays false and it simply never draws) — never a
    //    crash, never a fallback shape. Slash order MUST match
    //    `enum class Dir` (Down, Up, Left, Right) so static_cast<int>(dir)
    //    indexes it directly. ──
    constexpr const char* kFxSlashNames[] = {
        "slash_down", "slash_up", "slash_left", "slash_right"};
    static_assert(sizeof(kFxSlashNames) / sizeof(*kFxSlashNames) ==
                      static_cast<std::size_t>(Dir::Count),
                  "kFxSlashNames must cover every Dir, in enum order");
    const std::filesystem::path fxDir = modelsRoot_ / "effects";
    int fxLoaded = 0;
    const auto loadFx = [&](sf::Texture& tex, bool& ok,
                            const std::filesystem::path& p,
                            const char* what) {
        if (tex.loadFromFile(p.string())) {
            tex.setSmooth(true); // minified 0.5× — same call as the sprites
            // nodiscard: a failed mip chain is not fatal (linear alone is
            // still fine), but say so instead of dropping the return.
            if (!tex.generateMipmap())
                std::cerr << "[effects] mipmap failed: " << p.generic_string()
                          << std::endl;
            ok = true;
            ++fxLoaded;
        } else {
            sf::err() << "[effects] missing " << p.generic_string()
                      << " — " << what << " disabled" << std::endl;
        }
    };
    for (std::size_t i = 0; i < fxSlashTex_.size(); ++i)
        loadFx(fxSlashTex_[i], fxSlashOk_[i],
               fxDir / (std::string(kFxSlashNames[i]) + ".png"), "slash arc");
    loadFx(fxImpactTex_, fxImpactOk_, fxDir / "impact.png", "hit burst");
    loadFx(fxSparkTex_, fxSparkOk_, fxDir / "spark.png", "spark");
    std::cout << "[effects] " << fxLoaded << "/6 loaded from "
              << fxDir.generic_string() << std::endl;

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

void Game::handleEvents() {
    while (const auto event = window_.pollEvent()) {
        if (event->is<sf::Event::Closed>()) {
            // SFML has no separate CloseRequested event: Closed IS the close
            // request (the window stays open until close() runs below).
            // Checkpoint a live run first so quitting mid-game loses nothing;
            // Menu/Dead frames are skipped by autoSaveIfInRun().
            autoSaveIfInRun();
            window_.close();
        }

        // Keep the fixed 800x800 view aspect-correct on resize/fullscreen.
        if (const auto* rs = event->getIf<sf::Event::Resized>())
            fitView({rs->size.x, rs->size.y});

        if (const auto* kp = event->getIf<sf::Event::KeyPressed>())
            onKeyPressed(kp->code);

        // Mouse: wired ONLY for the save-system modals — there were no
        // clickable surfaces anywhere before this batch, and onModalClick()
        // is a no-op whenever uiMode_ is None, so gameplay and the existing
        // menus keep behaving exactly as before.
        if (const auto* mb = event->getIf<sf::Event::MouseButtonPressed>())
            onModalClick(mb->button, mb->position);
    }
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

// ── Save / continue — rolling slot store in <exe dir>/saves/ ───────────

std::filesystem::path Game::savesDir() const {
    // Beside the executable, next to models/ fonts/ shaders/ sounds/ — the
    // same base dir the old save.dat lived in (a save is not an asset, so
    // it stays out of modelsRoot_ itself).
    return modelsRoot_.parent_path() / "saves";
}

std::filesystem::path Game::legacySavePath() const {
    return modelsRoot_.parent_path() / "save.dat";
}

bool Game::anySaves() const {
    return slots::any(savesDir()); // run() migrated any legacy save.dat already
}

void Game::clearAllSaves() {
    slots::clearAll(savesDir());
}

SaveState Game::makeSaveState() const {
    SaveState s;
    // Player — FLAT: SaveState has no `moving` (recomputed from input).
    s.playerX = player_.x;
    s.playerY = player_.y;
    s.lastDirC = player_.lastDirC;
    s.lastDirR = player_.lastDirR;
    s.dir = static_cast<int>(player_.dir);
    s.frame = static_cast<int>(player_.frame);
    s.animTimer = player_.animTimer;
    s.stepToggle = player_.stepToggle;

    s.survival = survival_;
    s.inv = inv_;

    s.attackCd = attackCd_;
    s.attackFlash = attackFlash_;
    s.hurtFlash = hurtFlash_;
    s.pickupTimer = pickupTimer_;
    s.toastTimer = toastTimer_;
    s.bannerTimer = bannerTimer_;
    s.lastBlockR = lastBlockR_;
    s.lastBlockC = lastBlockC_;
    s.hudAlpha = hudAlpha_;
    s.toast = toast_;

    s.groundItems = groundItems_; // full vector — never a world-gen diff
    s.enemies = enemies_;         // full vector, every zombie field
    s.lang = lang_;
    s.days = days_;               // day/night clock (save format v2)
    s.timeOfDay = timeOfDay_;
    return s;
}

// ── Screenshot: WORLD view only (no HUD, no pause overlay, no menus) ──
// Preferred: the postfx scene RT — it holds exactly world + loot + sprites
// from the last rendered frame (≤1 frame stale: saves fire during update/
// events, the RT still shows the frame before — fine for a browser card).
// Fallback: postfx off / no frame rendered yet (fresh boot, spawn
// checkpoint) → render the world ONCE into a temp RT right here.
// Failure ⇒ return false: the caller writes the slot WITHOUT a png, the
// browser shows a placeholder. A screenshot NEVER blocks or fails a save.
bool Game::captureSlotShot(const std::filesystem::path& png) {
    std::error_code ec;
    if (sceneRendered_ && sceneRTSize_.x > 0 &&
        sceneRT_.getTexture().copyToImage().saveToFile(png.string()))
        return true;

    try {
        sf::RenderTexture tmp;
        if (!tmp.resize(sf::Vector2u{static_cast<unsigned>(WIN_W),
                                     static_cast<unsigned>(WIN_H)}))
            return false;
        tmp.setView(sceneView_); // logical 800×800 — same view as the RT path
        tmp.clear(sf::Color(20, 20, 30));
        drawWorld(tmp);
        drawGroundItems(tmp);
        const float psx = (player_.x - camera_.cx) + WIN_W * 0.5f;
        const float psy = (player_.y - camera_.cy) + WIN_H * 0.5f;
        drawEntities(tmp, psx, psy);
        tmp.display();
        return tmp.getTexture().copyToImage().saveToFile(png.string());
    } catch (const std::exception&) {
        return false;
    }
}

bool Game::writeNewSlot() {
    const std::filesystem::path apoc = slots::write(savesDir(), makeSaveState());
    if (apoc.empty())
        return false; // I/O failure: old slots untouched, prune never ran
    std::filesystem::path png = apoc;
    png.replace_extension(".png");
    const bool shot = captureSlotShot(png);
    std::cout << "[slots] wrote " << apoc.filename().generic_string()
              << (shot ? " +shot" : " (no shot)") << std::endl;
    return true; // screenshot is best-effort — see captureSlotShot
}

bool Game::loadSlot(const std::string& slotPath) {
    SaveState s;
    // Parse-only first: saveRead validates everything with ZERO game
    // mutation, so a corrupt/hand-edited slot bails out right here with
    // the run exactly as it was.
    if (!saveRead(slotPath, s))
        return false;
    applySaveState(std::move(s)); // the ONLY snapshot → run path
    return true;
}

bool Game::loadRun() {
    const std::vector<SaveMeta> list = listSaves(); // newest first (read-only)
    if (list.empty())
        return false; // no save / every slot corrupt → Game untouched
    return loadSlot(list.front().slotPath);
}

std::vector<SaveMeta> Game::listSaves() const {
    return slots::list(savesDir());
}

void Game::autoSaveIfInRun() {
    if (state_ == GameState::Game || state_ == GameState::Pause)
        writeNewSlot();
}

// The APPLY half of loading (the parse half is saveRead, called by
// loadSlot above): the snapshot already passed strict validation with zero
// mutation, so everything here is a straight copy — Game-local state the
// format omits is re-derived exactly like the old single-slot loadRun.
void Game::applySaveState(SaveState&& s) {
    // Player (dir/frame already range-checked by saveRead).
    player_.x = s.playerX;
    player_.y = s.playerY;
    player_.lastDirC = s.lastDirC;
    player_.lastDirR = s.lastDirR;
    player_.dir = static_cast<Dir>(s.dir);
    player_.frame = static_cast<Frame>(s.frame);
    player_.animTimer = s.animTimer;
    player_.stepToggle = s.stepToggle;
    player_.moving = false; // recomputed from input on the next frame

    survival_ = s.survival;
    inv_ = s.inv;

    attackCd_ = s.attackCd;
    attackFlash_ = s.attackFlash;
    hurtFlash_ = s.hurtFlash;
    pickupTimer_ = s.pickupTimer;
    toastTimer_ = s.toastTimer;
    bannerTimer_ = s.bannerTimer;
    lastBlockR_ = s.lastBlockR;
    lastBlockC_ = s.lastBlockC;
    hudAlpha_ = s.hudAlpha;
    toast_ = std::move(s.toast);
    groundItems_ = std::move(s.groundItems);
    enemies_ = std::move(s.enemies);
    lang_ = s.lang;
    days_ = s.days;           // v1 saves keep SaveState's defaults (1 / 0)
    timeOfDay_ = s.timeOfDay; // — see the version branch in saveRead

    // Not saved → back to their startup values:
    pickupIdx_ = -1;      // recomputed on the first frame
    attackNow_ = false;   // no phantom swing on resume
    pauseSel_ = PAUSE_CONTINUE;
    // Room-entry alert: no phantom alert on Continue — seed the mirror at
    // the RESTORED position (updateGame would otherwise see -1 ≠ current
    // room and fire on the first frame), and drop stale alert flags (the
    // enemies vector survives a load; slots never carry `alerted`).
    lastRoomR_ = std::clamp(static_cast<int>(player_.y / ROOM_PX), 0, ROOMS_N - 1);
    lastRoomC_ = std::clamp(static_cast<int>(player_.x / ROOM_PX), 0, ROOMS_N - 1);
    for (Enemy& e : enemies_)
        e.alerted = false;
    // Audio mirror of the restored walk cycle — no phantom footstep on the
    // first frame after Continue (Game-local only, nothing serialized).
    lastStepToggle_ = player_.stepToggle;
    // Camera snaps to the player exactly like startRun does (no sweep-in).
    updateCameraTarget(camera_, player_);
    camera_.cx = camera_.tx;
    camera_.cy = camera_.ty;

    state_ = GameState::Game;
}

void Game::onKeyPressed(sf::Keyboard::Key key) {
    using K = sf::Keyboard::Key;

    // ── Modals own EVERY key while open (focus trap). It sits above the
    //    Esc→pause toggle, so Esc inside the browser closes the browser and
    //    inside the confirm dialog cancels it — neither can fall through to
    //    the list underneath and flip the game's state. Mute (M) is handled
    //    inside handleModalKey so it keeps working everywhere, like it does
    //    outside. ──
    if (uiMode_ != UiModal::None) {
        handleModalKey(key);
        return;
    }

    // ── Pause toggle (Esc) — also the way back from the death screen ──
    if (key == K::Escape) {
        if (state_ == GameState::Game) {
            state_ = GameState::Pause;
            pauseSel_ = PAUSE_CONTINUE; // default on Continue
            attackNow_ = false; // a Space in this batch must not survive the pause
        } else if (state_ == GameState::Pause) {
            state_ = GameState::Game;
        } else if (state_ == GameState::Dead) {
            state_ = GameState::Menu;
            menuSel_ = MENU_LOAD; // first entry — clamped in renderMenu if none
        }
        return;
    }

    // ── Mute toggle (M) — works in every state; Escape stays silent ──
    if (key == K::M) {
        audio_.setMuted(!audio_.muted());
        return;
    }

    // Capture the state ONCE and route to exactly one handler (else-if).
    // A Pause→Menu transition on this event must not also be handled as a
    // main-menu key press — it would instantly re-enter the game via
    // menuSel_==MENU_LOAD (the browser) or MENU_NEW_RUN (startRun).
    const GameState s = state_;

    if (s == GameState::Dead) {
        // Enter/Space = respawn for a new run; Esc (handled above) = menu.
        if (key == K::Enter || key == K::Space) {
            audio_.play(Sfx::Confirm); // respawn counts as an activation
            startRun();
        }
    } else if (s == GameState::Pause) {
        // Pause entries — see PAUSE_* in ui.hpp: 0=language, 1=continue,
        // 2=save, 3=load, 4=main menu (pauseSel_ defaults to Continue).
        if (key == K::Up || key == K::W) {
            pauseSel_ = (pauseSel_ + PAUSE_COUNT - 1) % PAUSE_COUNT;
            audio_.play(Sfx::MenuMove); // navigation only, not language flips
        } else if (key == K::Down || key == K::S) {
            pauseSel_ = (pauseSel_ + 1) % PAUSE_COUNT;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Left || key == K::Right || key == K::A || key == K::D) {
            if (pauseSel_ == PAUSE_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        }
        else if (key == K::Enter || key == K::Space) {
            audio_.play(Sfx::Confirm); // every pause entry is an activation
            if (pauseSel_ == PAUSE_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
            else if (pauseSel_ == PAUSE_CONTINUE)
                state_ = GameState::Game;
            else if (pauseSel_ == PAUSE_SAVE) {
                // Save ONLY — STAY in Pause (保存并退出 was split: exiting is
                // Main Menu's job and that entry deliberately does not save;
                // the periodic autosave + window-close checkpoint cover data
                // loss instead). Toast ticks in updateGame, so it's frozen
                // visible for as long as the player stays paused. Writes a
                // NEW rolling slot (auto/manual saves are equal citizens).
                writeNewSlot();
                toast_ = lang_ == Lang::ZH ? "已保存" : "Saved";
                toastTimer_ = 1.6f;
            }
            else if (pauseSel_ == PAUSE_LOAD) {
                // Disabled (greyed) without any save slot → no-op, exactly
                // the way the main-menu 读取存档 entry stays quiet when the
                // store is empty. With saves: open the slot browser (a modal
                // over THIS pause list — Esc returns to it with the cursor
                // untouched, Enter/click on a row loads that slot).
                if (anySaves())
                    openBrowser();
            }
            else { // "Main Menu" → return-to-title confirm (no save here)
                // PAUSE_MAIN_MENU still never writes a slot: the dialog only
                // WARNS. Opening it instead of jumping straight to the menu
                // is what makes the unsaved-progress policy visible.
                uiMode_      = UiModal::Confirm;
                uiFromPause_ = true;
                confirmSel_  = 0; // 确认 is the default (Enter accepts)
            }
        }
    } else if (s == GameState::Menu) {
        // Main-menu entries — see MENU_* in ui.hpp: 0=load (HIDDEN without
        // a save, never greyed), 1=new run, 2=language, 3=exit. Navigation
        // runs over the VISIBLE set via stepMainMenuEntry(), so the hidden
        // 读取存档 row can never be selected (and a cursor left on it clamps
        // in renderMenu before anything is drawn).
        const bool has = anySaves();
        if (key == K::Up || key == K::W) {
            menuSel_ = stepMainMenuEntry(menuSel_, -1, has);
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S) {
            menuSel_ = stepMainMenuEntry(menuSel_, +1, has);
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Left || key == K::Right || key == K::A || key == K::D) {
            if (menuSel_ == MENU_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
        }
        else if (key == K::Enter || key == K::Space) {
            audio_.play(Sfx::Confirm); // load/new/language/exit alike
            if (menuSel_ == MENU_LOAD) {
                // The row only exists while anySaves(), but re-check: the
                // store can be emptied between frames (death / new run).
                if (anySaves())
                    openBrowser(); // modal — Enter/click picks the SLOT
            }
            else if (menuSel_ == MENU_NEW_RUN)
                startRun();
            else if (menuSel_ == MENU_LANGUAGE)
                lang_ = (lang_ == Lang::ZH ? Lang::EN : Lang::ZH);
            else
                window_.close();
        }
    } else if (s == GameState::Game) {
        // ── Inventory: hotbar select 1..9, use with E ──
        // Hotbar keys sit AFTER the else-if chain so a Menu→Game transition
        // on this same event can't also fire (same trap as the pause bug
        // noted above). A Pause state never reaches here: Escape returns
        // before this block and Pause's other keys are swallowed earlier.
        if (key >= K::Num1 && key <= K::Num9) {
            inv_.selected = static_cast<int>(key) - static_cast<int>(K::Num1);
        } else if (key == K::Space) {
            // One swing per press (KeyPressed never auto-repeats here);
            // the cooldown gate lives in updateGame so this stays a flag.
            attackNow_ = true;
        } else if (key == K::E) {
            if (pickupIdx_ >= 0) {
                // Standing on loot: the polled pickup in updateGame owns E
                // this frame — don't also burn the held item.
            } else if (useSelected(inv_, survival_)) {
                audio_.play(Sfx::Use); // consumable actually applied
                const ItemDef& d = itemDef(inv_.slots[inv_.selected].type);
                const char* nm = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
                toast_ = (lang_ == Lang::ZH
                              ? std::string("使用 ") + nm
                              : std::string("Used ") + nm);
                toastTimer_ = 1.6f;
            } else {
                audio_.play(Sfx::Fail); // nothing usable in this slot
                toast_ = lang_ == Lang::ZH ? "无法使用" : "Can't use that";
                toastTimer_ = 1.2f;
            }
        }
    }
}

void Game::updateGame(float dt) {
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

    // ── Day / night clock (VISUAL ONLY): the ONE place time advances —
    //    only run() calls updateGame, and only while state_ == Game, so
    //    pause/menu/death frames freeze both the clock and the counter. ──
    timeOfDay_ += dt / MC_DAY_CYCLE_SEC;
    while (timeOfDay_ >= 1.f) {
        timeOfDay_ -= 1.f;
        ++days_;
    }

    // ── Input (no diagonal: only one axis at a time) ──
    int dirR = 0, dirC = 0;
    // FIX: sf::Keyboard::isKeyPressed() polls the GLOBAL key state and keeps
    // returning true while our window is unfocused (SFML docs), so alt-tabbing
    // into a terminal and typing would still steer the character. Gate
    // movement input on window focus.
    if (window_.hasFocus()) {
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
    updateMovement(player_, dirC, dirR, dt,
                   sprites_.halfWidth(), sprites_.drawHeight(), speedFactor);

    // ── Player melee: one swing per Space press, gated by PLAYER_ATTACK_CD.
    //    Runs BEFORE enemy AI so a killing blow lands before the victim
    //    gets a retaliatory bite in the same frame. ──
    attackCd_    = std::max(0.f, attackCd_ - dt);
    attackFlash_ = std::max(0.f, attackFlash_ - dt);
    hurtFlash_   = std::max(0.f, hurtFlash_ - dt);
    updateAttackFx(dt); // ages last swing's arc/burst/sparks; BEFORE the
                        // block below so a freshly spawned effect keeps its
                        // full life on the frame it is born
    if (attackNow_) {
        attackNow_ = false;
        if (attackCd_ <= 0.f) {
            attackCd_    = PLAYER_ATTACK_CD;
            attackFlash_ = PLAYER_ATTACK_FLASH;
            audio_.play(Sfx::Swing); // the swing always whooshes …
            // … and connects only if at least one enemy took the hit.
            // Snapshot the red flash BEFORE the swing: hitFlash is set by
            // nothing except playerAttack, so "was dark, is flashing now" is
            // an exact struck-set — except for an enemy saved mid-flash
            // (< ENEMY_HIT_FLASH after a load), which this excludes.
            fxFlashBefore_.assign(enemies_.size(), 0);
            for (std::size_t i = 0; i < enemies_.size(); ++i)
                fxFlashBefore_[i] = enemies_[i].hitFlash > 0.f ? 1u : 0u;
            spawnSlash(); // the arc belongs to the swing, hit or miss
            if (playerAttack(enemies_, groundItems_, player_.x, player_.y,
                             player_.dir, sprites_.drawHeight()) > 0) {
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
                audio_.play(killed ? Sfx::Kill : Sfx::Hit);
            }
        }
    }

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

    // ── Enemy AI: alert/chase/wander/attack (Safe-district players are
    //    immune — updateEnemies itself enforces that and the haven no-entry
    //    rule). Damage feeds survival_ BEFORE the death check below. ──
    const float enemyDmg = updateEnemies(enemies_, player_.x, player_.y,
                                          sprites_.halfWidth(),
                                          sprites_.drawHeight(), dt,
                                          roomChanged, rr, rc);
    if (enemyDmg > 0.f) {
        survival_.health = std::max(0.f, survival_.health - enemyDmg);
        hurtFlash_ = PLAYER_HURT_FLASH;
        audio_.play(Sfx::Hurt); // the player must always notice a bite
    }

    if (district(lastBlockR_, lastBlockC_).tag == DistrictTag::Safe)
        applySafeHeal(survival_, dt);
    else
        survival_.safeTimer = 0.f; // left the safe zone: bank nothing
    if (survival_.dead()) {
        state_ = GameState::Dead;
        audio_.play(Sfx::Death); // last sound of the run
        // Rolling-store semantics of the old single-slot delete: a dead run
        // is not continuable, so EVERY slot (and screenshot) goes now — the
        // next run's spawn checkpoint starts from an empty store, and there
        // is no stale-save flag to maintain.
        clearAllSaves();
        toastTimer_ = 0.f; // toast only ticks in updateGame — drop it so it can't freeze over the death overlay
        player_.frame = Frame::Idle; // freeze on a calm pose, not mid-step
        return; // no camera/banner work on the death frame
    }

    // ── Pickup target: first ground item under the player, recomputed
    //    EVERY frame (the highlight must follow the player instantly, and
    //    stored indexes go stale the moment an item is erased). ──
    pickupIdx_ = -1;
    for (int i = 0; i < static_cast<int>(groundItems_.size()); ++i)
        if (pickupOverlap(player_.x, player_.y, sprites_.halfWidth(),
                          sprites_.drawHeight(), groundItems_[i])) {
            pickupIdx_ = i;
            break;
        }

    // ── Pickup: hold E. One swallow window per grab so a 60 fps hold
    //    doesn't vacuum the pile in a single frame; per grab EVERY item
    //    under the player is taken (stack merging handles the space). ──
    const bool useHeld =
        window_.hasFocus() && sf::Keyboard::isKeyPressed(sf::Keyboard::Key::E);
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
            if (pickupOverlap(player_.x, player_.y, sprites_.halfWidth(),
                              sprites_.drawHeight(), groundItems_[i])) {
                if (inv_.add(groundItems_[i].type)) {
                    groundItems_.erase(groundItems_.begin() + i);
                    ++taken;
                }
            }
        pickupIdx_ = -1; // indexes shifted by the erases above
        if (taken > 0) {
            audio_.play(Sfx::Pickup); // item actually entered the hotbar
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

    if (toastTimer_ > 0.f)
        toastTimer_ = std::max(0.f, toastTimer_ - dt);

    // Autosave badge lifetime rides with the other HUD timers: it freezes
    // while paused (like the toast and the district banner) and resumes in
    // Game. drawAutosaveBadge() only reads it.
    if (badgeTimer_ > 0.f)
        badgeTimer_ = std::max(0.f, badgeTimer_ - dt);

    // ── Camera ──
    updateCameraTarget(camera_, player_);
    const float lerp = std::min(1.f, dt * 8.f);
    camera_.cx += (camera_.tx - camera_.cx) * lerp;
    camera_.cy += (camera_.ty - camera_.cy) * lerp;

    updateAnimation(player_, dt);
    // ── Footstep: fire once per walk-cycle toggle flip, pitch-varied so
    //    consecutive steps don't sound machine-gun identical. ──
    if (player_.moving && player_.stepToggle != lastStepToggle_) {
        lastStepToggle_ = player_.stepToggle;
        audio_.play(Sfx::Step, 0.92f + (std::rand() % 16) / 100.f); // 0.92..1.07
    }
    // (district resolution + banner timer moved to the top of this
    //  function — see the "District: resolve FIRST" block.)
}

void Game::renderMenu(float dt) {
    // Menus never run updateGame, so a toast raised INSIDE a modal (the
    // load-failure path) would hang forever: tick it here instead.
    if (uiMode_ != UiModal::None && toastTimer_ > 0.f)
        toastTimer_ = std::max(0.f, toastTimer_ - dt);

    // The 读取存档 row exists only while a slot does (never a greyed row —
    // it is hidden), so a cursor left on it by death/new-game (which clears
    // the store) clamps to 开始游戏 before anything is drawn or navigated.
    const bool has = anySaves();
    if (!has && menuSel_ == MENU_LOAD)
        menuSel_ = MENU_NEW_RUN;

    drawMainMenu(window_, uiFont_, uiFontOk_, lang_, menuSel_, has);
    if (uiMode_ == UiModal::Browser)
        drawLoadBrowser(window_, uiFont_, uiFontOk_, lang_, browser_,
                        browserSel_, modalHover());
    if (uiMode_ != UiModal::None && toastTimer_ > 0.f)
        drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
}

// ── Save-slot browser ───────────────────────────────────────────────────
// Opens over whichever state asked for it (main menu or pause), builds the
// localized row views ONCE, then logs the evidence line. Everything that
// touches the disk happens here — not per frame.

// Box-average downscale. sf::Image::resize() is NEAREST, which turns a
// 960×579 screenshot into blocky mush at the 96 px row size; averaging the
// source region each destination pixel covers keeps it readable. Raw
// getPixelsPtr() reads (no per-pixel bounds checks) — this runs once per
// slot at open.
sf::Image boxDownscale(const sf::Image& src, unsigned maxEdge) {
    const sf::Vector2u sz = src.getSize();
    if (sz.x == 0 || sz.y == 0 ||
        (sz.x <= maxEdge && sz.y <= maxEdge))
        return src;
    const unsigned dw = std::max(1u, static_cast<unsigned>(
        (static_cast<std::uint64_t>(sz.x) * maxEdge) / std::max(sz.x, sz.y)));
    const unsigned dh = std::max(1u, static_cast<unsigned>(
        (static_cast<std::uint64_t>(sz.y) * maxEdge) / std::max(sz.x, sz.y)));
    const std::uint8_t* sp = src.getPixelsPtr(); // RGBA8, row-major
    std::vector<std::uint8_t> px(static_cast<std::size_t>(dw) * dh * 4);
    for (unsigned y = 0; y < dh; ++y) {
        const unsigned sy0 = static_cast<unsigned>(
            (static_cast<std::uint64_t>(y) * sz.y) / dh);
        const unsigned sy1 = std::max(
            sy0 + 1u, static_cast<unsigned>(
                          (static_cast<std::uint64_t>(y + 1) * sz.y) / dh));
        for (unsigned x = 0; x < dw; ++x) {
            const unsigned sx0 = static_cast<unsigned>(
                (static_cast<std::uint64_t>(x) * sz.x) / dw);
            const unsigned sx1 = std::max(
                sx0 + 1u, static_cast<unsigned>(
                              (static_cast<std::uint64_t>(x + 1) * sz.x) / dw));
            unsigned r = 0, g = 0, b = 0, a = 0, n = 0;
            for (unsigned yy = sy0; yy < sy1; ++yy) {
                const std::size_t row = static_cast<std::size_t>(yy) * sz.x;
                for (unsigned xx = sx0; xx < sx1; ++xx) {
                    const std::size_t i = (row + xx) * 4;
                    r += sp[i]; g += sp[i + 1]; b += sp[i + 2]; a += sp[i + 3];
                    ++n;
                }
            }
            const std::size_t o = (static_cast<std::size_t>(y) * dw + x) * 4;
            px[o]     = static_cast<std::uint8_t>(r / n);
            px[o + 1] = static_cast<std::uint8_t>(g / n);
            px[o + 2] = static_cast<std::uint8_t>(b / n);
            px[o + 3] = static_cast<std::uint8_t>(a / n);
        }
    }
    return sf::Image({dw, dh}, px.data());
}

void Game::openBrowser() {
    uiFromPause_ = (state_ != GameState::Menu);
    uiMode_      = UiModal::Browser;
    browser_.clear();

    const std::vector<SaveMeta> metas = listSaves(); // newest first, read-only
    browser_.reserve(metas.size());
    int thumbs = 0;
    for (const SaveMeta& m : metas) {
        BrowserSlot b;
        b.slotPath  = m.slotPath;
        b.tag       = m.district;
        b.day       = m.day;
        b.timeOfDay = m.timeOfDay;
        b.health    = m.health;
        b.hunger    = m.hunger;
        b.epoch     = m.epoch;

        // Location: SaveMeta::district is only the district TAG, which 8 of
        // the 25 districts share — the NAME needs the saved position, so the
        // slot is parsed once here (parse-only saveRead, ZERO mutation —
        // exactly the derivation slots::list() itself used) and named via
        // districtAtRoom(). Falls back to the tag label if it ever fails.
        SaveState st;
        if (saveRead(m.slotPath, st)) {
            const District& d = districtAtRoom(
                static_cast<int>(st.playerY / ROOM_PX),
                static_cast<int>(st.playerX / ROOM_PX));
            b.district = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
            b.tag      = d.tag;
        }

        // Screenshot: downscaled ONCE to ≤ BR_THUMB_MAX px, so 8 rows plus
        // the preview stay a few MB instead of tens. No PNG / failed load
        // ⇒ thumbOk stays false and the UI draws its placeholder panel.
        if (!m.pngPath.empty()) {
            sf::Image img;
            if (img.loadFromFile(m.pngPath)) {
                const sf::Image small = boxDownscale(img, BR_THUMB_MAX);
                if (b.thumb.loadFromImage(small)) {
                    b.thumb.setSmooth(true); // minified in both boxes
                    b.thumbOk = true;
                    ++thumbs;
                }
            }
        }
        browser_.push_back(std::move(b));
    }
    browserSel_ = 0; // newest slot is row 0
    std::cout << "[ui] load-browser open: " << browser_.size() << " slot(s), "
              << thumbs << " thumbnail(s), from "
              << (uiFromPause_ ? "pause" : "menu") << std::endl;
}

void Game::closeBrowser() {
    uiMode_ = UiModal::None;
    browser_.clear();
    browser_.shrink_to_fit(); // every thumbnail texture is freed here —
                              // nothing is cached while the browser is closed
}

sf::Vector2f Game::logicalMouse() const {
    // Letterboxed 800×800 view → the cursor in the same space the UI draws
    // in (baseView_ is what window_ holds in every state).
    return window_.mapPixelToCoords(sf::Mouse::getPosition(window_), baseView_);
}

int Game::modalHover() const {
    if (uiMode_ == UiModal::None)
        return -1;
    const sf::Vector2f p = logicalMouse();
    if (uiMode_ == UiModal::Browser) {
        const int r = browserRowAt(p.x, p.y);
        if (r < 0 || r >= static_cast<int>(browser_.size()))
            return -1;
        return r;
    }
    return confirmButtonAt(p.x, p.y);
}

void Game::loadBrowserSlot() {
    if (browser_.empty())
        return;
    const int i = std::clamp(browserSel_, 0,
                             static_cast<int>(browser_.size()) - 1);
    const std::string path = browser_[i].slotPath; // copy: closed below
    if (loadSlot(path)) {
        audio_.play(Sfx::Confirm);
        closeBrowser(); // applySaveState already put us in GameState::Game
        std::cout << "[ui] load-browser loaded: "
                  << std::filesystem::path(path).filename().string()
                  << " -> Game" << std::endl;
        toast_      = lang_ == Lang::ZH ? "已读取" : "Loaded";
        toastTimer_ = 1.6f;
    } else {
        // listSaves() already dropped every corrupt slot, so this is the
        // rare "vanished between open and Enter" path: keep the browser up
        // and say why instead of dumping the player back to the menu.
        audio_.play(Sfx::Fail);
        toast_      = lang_ == Lang::ZH ? "存档无法读取" : "Can't load";
        toastTimer_ = 1.8f;
    }
}

void Game::activateConfirm() {
    audio_.play(Sfx::Confirm);
    uiMode_ = UiModal::None;
    // Deliberate and unchanged: PAUSE_MAIN_MENU never saved, and this
    // dialog only WARNS — 确认 still writes nothing (the periodic autosave
    // and the window-close checkpoint remain the data-loss policy).
    state_   = GameState::Menu;
    menuSel_ = MENU_LOAD; // first entry; renderMenu clamps if no saves
}

void Game::cancelConfirm() {
    audio_.play(Sfx::MenuMove);
    uiMode_ = UiModal::None; // pauseSel_ untouched → cursor stays put
}

void Game::handleModalKey(sf::Keyboard::Key key) {
    using K = sf::Keyboard::Key;

    // Mute keeps working inside a modal, exactly as it does outside.
    if (key == K::M) {
        audio_.setMuted(!audio_.muted());
        return;
    }

    if (uiMode_ == UiModal::Browser) {
        const int n = static_cast<int>(browser_.size());
        if (key == K::Escape) {
            audio_.play(Sfx::MenuMove); // back to whichever list opened us
            closeBrowser();
            return;
        }
        if (n == 0)
            return; // empty state: Esc above is the only way out
        if (key == K::Up || key == K::W || key == K::Left || key == K::A) {
            browserSel_ = (browserSel_ + n - 1) % n;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Down || key == K::S || key == K::Right ||
                   key == K::D) {
            browserSel_ = (browserSel_ + 1) % n;
            audio_.play(Sfx::MenuMove);
        } else if (key == K::Enter || key == K::Space) {
            loadBrowserSlot();
        }
        return;
    }

    // ── Confirm dialog: Esc always cancels, arrows pick the button,
    //    Enter activates the one on screen (确认 is the default). ──
    if (key == K::Escape) {
        cancelConfirm();
        return;
    }
    if (key == K::Up || key == K::Down || key == K::Left || key == K::Right ||
        key == K::W || key == K::S || key == K::A || key == K::D) {
        confirmSel_ = 1 - confirmSel_; // two buttons: a toggle IS the move
        audio_.play(Sfx::MenuMove);
    } else if (key == K::Enter || key == K::Space) {
        if (confirmSel_ == 0)
            activateConfirm();
        else
            cancelConfirm();
    }
}

void Game::onModalClick(sf::Mouse::Button button, sf::Vector2i pos) {
    if (uiMode_ == UiModal::None || button != sf::Mouse::Button::Left)
        return; // plain gameplay clicks are untouched
    const sf::Vector2f p = window_.mapPixelToCoords(pos, baseView_);
    if (uiMode_ == UiModal::Confirm) {
        const int b = confirmButtonAt(p.x, p.y);
        if (b < 0)
            return; // outside the buttons → no-op (the dialog stays up)
        confirmSel_ = b;
        if (b == 0)
            activateConfirm();
        else
            cancelConfirm();
        return;
    }
    // Browser: a click selects the row; clicking the SELECTED row again (or
    // its thumbnail/preview) loads it — so the mouse is a full substitute
    // for ↑↓ + Enter.
    const int r = browserRowAt(p.x, p.y);
    if (r < 0 || r >= static_cast<int>(browser_.size()))
        return;
    if (r == browserSel_)
        loadBrowserSlot();
    else {
        browserSel_ = r;
        audio_.play(Sfx::MenuMove);
    }
}

// ── Autosave badge ──────────────────────────────────────────────────────
// Bottom-left, raised ONLY by the periodic autosave: an open ring (the
// gap is what makes the spin visible) turning around a red "A" that stays
// upright — the letter is the message, the ring is the motion. Drawn in
// the HUD phase, straight to the window, so the postfx and APOC_NO_SHADER
// paths show byte-identical badges (it is UI, not world).
void Game::drawAutosaveBadge() {
    if (badgeTimer_ <= 0.f)
        return; // one compare on every frame that has no badge
    if (state_ != GameState::Game && state_ != GameState::Pause)
        return; // same gating as the autosave itself: never in menus/death
    // badgeTimer_ is ticked in updateGame (so it freezes while paused);
    // fxTime_ only drives the ring's rotation, which keeps turning.

    const float inA  = std::min(1.f, (BADGE_LIFE - badgeTimer_) / BADGE_FADE_IN);
    const float outA = std::min(1.f, badgeTimer_ / BADGE_FADE_OUT);
    const auto  A    = [&](sf::Color c) {
        c.a = static_cast<std::uint8_t>(
            std::clamp(255.f * std::min(inA, outA), 0.f, 255.f));
        return c;
    };

    // Backing disc: keeps the mark legible over any floor colour.
    sf::CircleShape disc(BADGE_R + 7.f);
    disc.setOrigin({BADGE_R + 7.f, BADGE_R + 7.f});
    disc.setPosition({BADGE_CX, BADGE_CY});
    disc.setFillColor(A(sf::Color(0, 0, 0, 145)));
    window_.draw(disc);

    // The ring: an annulus sector built as a triangle strip, rotated by
    // fxTime_ (the render clock) so it keeps turning while paused too.
    constexpr int kSeg = 40;
    const float start = fxTime_ * BADGE_SPIN_DPS;
    const float r0 = BADGE_R - BADGE_W * 0.5f;
    const float r1 = BADGE_R + BADGE_W * 0.5f;
    const sf::Color ringCol = A(sf::Color(240, 200, 80));
    sf::VertexArray ring(sf::PrimitiveType::TriangleStrip, (kSeg + 1) * 2);
    for (int i = 0; i <= kSeg; ++i) {
        const float deg = start + BADGE_ARC_DEG *
                                     (static_cast<float>(i) / kSeg);
        const float rad = deg * 3.14159265f / 180.f;
        const float cs  = std::cos(rad), sn = std::sin(rad);
        ring[2 * i].position     = {BADGE_CX + cs * r0, BADGE_CY + sn * r0};
        ring[2 * i].color        = ringCol;
        ring[2 * i + 1].position = {BADGE_CX + cs * r1, BADGE_CY + sn * r1};
        ring[2 * i + 1].color    = ringCol;
    }
    window_.draw(ring);

    if (uiFontOk_) {
        // The A stays UPRIGHT (legibility beats a spinning letter).
        CachedText ct = cachedText(uiFont_, std::string_view("A"),
                                   static_cast<unsigned>(BADGE_TEXT));
        ct.text.setFillColor(A(sf::Color(226, 64, 48)));
        placeText(ct, BADGE_CX - ct.bounds.size.x * 0.5f - ct.bounds.position.x,
                  BADGE_CY - ct.bounds.size.y * 0.5f - ct.bounds.position.y);
        window_.draw(ct.text);

        const char* cap = lang_ == Lang::ZH ? "已自动保存" : "Autosaved";
        CachedText lt = cachedText(uiFont_, std::string_view(cap), 14);
        lt.text.setFillColor(A(sf::Color(215, 215, 225)));
        placeText(lt, BADGE_CX + BADGE_R + 12.f - lt.bounds.position.x,
                  BADGE_CY - lt.bounds.size.y * 0.5f - lt.bounds.position.y);
        window_.draw(lt.text);
    }
}

void Game::drawWorld(sf::RenderTarget& target) {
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
                          sy - 22.f);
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
    for (int i = 0; i < static_cast<int>(enemies_.size()); ++i) {
        const Enemy& e = enemies_[i];
        if (!e.alive)
            continue;
        const float sx = e.x + ox;
        const float sy = e.y + oy;
        if (sx + hw < 0.f || sx - hw > static_cast<float>(WIN_W) ||
            sy + dh < 0.f || sy > static_cast<float>(WIN_H))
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
        sf::Sprite spr = sprites_.sprite(e.dir, e.frame);
        spr.setColor(e.hitFlash > 0.f ? sf::Color(255, 110, 100)   // just hit
                                      : sf::Color(150, 205, 120)); // infected green
        spr.setPosition({e.x + ox, e.y + oy});
        target.draw(spr);

        // Damage bar above wounded zombies (hidden at full HP).
        if (e.hp < ENEMY_HP) {
            constexpr float BW = 46.f, BH = 5.f;
            const float bx = e.x + ox - BW * 0.5f;
            const float by = e.y + oy - 10.f;
            wallRect_.setSize({BW, BH});
            wallRect_.setFillColor(sf::Color(40, 20, 20, 220));
            wallRect_.setPosition({bx, by});
            target.draw(wallRect_);
            wallRect_.setSize({BW * std::clamp(e.hp / ENEMY_HP, 0.f, 1.f), BH});
            wallRect_.setFillColor(sf::Color(210, 60, 50, 240));
            wallRect_.setPosition({bx, by});
            target.draw(wallRect_);
        }
    }

    // Attack VFX paint LAST, so the arc and the burst always read on top of
    // the bodies they belong to — and, on the postfx path, into the very
    // same scene RT the grade runs over (see drawAttackFx).
    drawAttackFx(target, ox, oy);
}

// ── Attack VFX ─────────────────────────────────────────────────────────
// Spawned ONLY by events: the swing block in updateGame pushes one arc per
// swing and one burst (+ sparks) per struck zombie. Nothing here runs on an
// idle frame — fxLive_ == 0 short-circuits both the update and the draw to
// a single integer compare, so the autostart/perf path cannot move.
//
// Drawing goes through `target`, i.e. INTO the scene RT while the shader is
// live (grade, room-edge ambient, night and vignette all pass over the
// effects) and straight to the window with APOC_NO_SHADER, where the very
// same sprites land — the render split only ever changes WHERE calls go.
void Game::spawnSlash() {
    const int di = static_cast<int>(player_.dir);
    if (di < 0 || di >= static_cast<int>(Dir::Count) || !fxSlashOk_[di])
        return; // art missing → no arc, never a crash, never a fallback shape
    slashT_   = 0.f;
    slashDir_ = player_.dir;
    // Pivot = body centre pushed out along the facing, so the crescent
    // straddles the reach in front of the player instead of the torso.
    const sf::Vector2f f = facingVec(player_.dir);
    slashX_ = player_.x + f.x * FX_SLASH_PUSH;
    slashY_ = player_.y + sprites_.drawHeight() * 0.5f + f.y * FX_SLASH_PUSH;
    fxLive_ = 1; // wake the update/draw gate for this frame
}

void Game::spawnImpact(float worldX, float worldY, bool killed) {
    if (!fxImpactOk_ && !fxSparkOk_)
        return;
    if (fxImpactOk_) {
        // Fixed pool, no allocation: take a free slot, else the OLDEST one
        // (a room can hold several zombies on the same swing; the pool size
        // is what caps the per-frame sprite count in a crowd).
        FxImpact* slot = nullptr;
        FxImpact* oldest = nullptr;
        for (auto& im : fxImpacts_) {
            if (im.t < 0.f) { slot = &im; break; }
            if (!oldest || im.t > oldest->t) oldest = &im;
        }
        if (!slot) slot = oldest;
        if (slot) {
            slot->t   = 0.f;
            slot->x   = worldX;
            slot->y   = worldY;
            slot->big = killed;
            // Fixed rotation per burst (deterministic, seeded by position) so
            // simultaneous hits never look stamped from one mould.
            fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
            slot->rot = static_cast<float>((fxSeed_ >> 16) % 360u);
        }
    }
    // Sparks: deterministic directions from the same LCG (no rand(), so two
    // identical runs spawn identical particles).
    const int n = killed ? FX_SPARKS_KILL : FX_SPARKS_HIT;
    for (int i = 0; i < n; ++i) {
        if (!fxSparkOk_) break;
        FxSpark* slot = nullptr;
        FxSpark* oldest = nullptr;
        for (auto& sp : fxSparks_) {
            if (sp.t < 0.f) { slot = &sp; break; }
            if (!oldest || sp.t > oldest->t) oldest = &sp;
        }
        if (!slot) slot = oldest;
        if (!slot) break;
        fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
        const float a = static_cast<float>(fxSeed_ & 0xFFFFu) /
                        65536.f * 6.2831853f;
        fxSeed_ = fxSeed_ * 1664525u + 1013904223u;
        const float speed = FX_SPARK_SPEED *
            (0.62f + 0.56f * (static_cast<float>(fxSeed_ & 0xFFFFu) / 65536.f));
        slot->t = 0.f;
        slot->x = worldX;
        slot->y = worldY;
        slot->vx = std::cos(a) * speed;
        slot->vy = std::sin(a) * speed;
    }
    fxLive_ = 1; // wake the update/draw gate for this frame
}

void Game::updateAttackFx(float dt) {
    if (fxLive_ <= 0)
        return; // nothing in the air: one integer compare, no loop at all
    int live = 0;
    if (slashT_ >= 0.f) {
        slashT_ += dt;
        if (slashT_ >= FX_SLASH_LIFE)
            slashT_ = -1.f;
        else
            ++live;
    }
    for (auto& im : fxImpacts_)
        if (im.t >= 0.f) {
            im.t += dt;
            if (im.t < FX_IMPACT_LIFE) ++live;
            else im.t = -1.f;
        }
    const float damp = std::exp(-FX_SPARK_DRAG * dt); // no gravity: top-down
    for (auto& sp : fxSparks_)
        if (sp.t >= 0.f) {
            sp.t += dt;
            if (sp.t >= FX_SPARK_LIFE) { sp.t = -1.f; continue; }
            sp.vx *= damp;
            sp.vy *= damp;
            sp.x += sp.vx * dt;
            sp.y += sp.vy * dt;
            ++live;
        }
    fxLive_ = live;
}

void Game::drawAttackFx(sf::RenderTarget& target, float ox, float oy) {
    if (fxLive_ <= 0)
        return;
    const float W = static_cast<float>(WIN_W);
    const float H = static_cast<float>(WIN_H);
    const auto alpha = [](float u, float sharp) {
        return static_cast<std::uint8_t>(
            std::clamp(std::pow(1.f - u, sharp) * 255.f, 0.f, 255.f));
    };

    // ── Hit bursts: one per struck zombie, bigger on a kill. ──
    if (fxImpactOk_)
        for (const auto& im : fxImpacts_) {
            if (im.t < 0.f) continue;
            const float sx = im.x + ox, sy = im.y + oy;
            if (sx < -120.f || sx > W + 120.f ||
                sy < -120.f || sy > H + 120.f)
                continue; // off the 800×800 view
            const float u = im.t / FX_IMPACT_LIFE;
            const float e = 1.f - (1.f - u) * (1.f - u);
            const float sc = FX_IMPACT_DRAW * (im.big ? FX_IMPACT_BIG : 1.f) *
                (FX_IMPACT_SCALE0 + (FX_IMPACT_SCALE1 - FX_IMPACT_SCALE0) * e);
            const auto sz = fxImpactTex_.getSize();
            sf::Sprite s(fxImpactTex_);
            s.setOrigin({sz.x * 0.5f, sz.y * 0.5f});
            s.setScale({sc, sc});
            s.setRotation(sf::degrees(im.rot));
            s.setPosition({sx, sy});
            s.setColor({255, 255, 255, alpha(u, 1.35f)});
            target.draw(s);
        }

    // ── Sparks: a handful of dots that fly out, slow down and wink out. ──
    if (fxSparkOk_)
        for (const auto& sp : fxSparks_) {
            if (sp.t < 0.f) continue;
            const float sx = sp.x + ox, sy = sp.y + oy;
            if (sx < -40.f || sx > W + 40.f || sy < -40.f || sy > H + 40.f)
                continue;
            const float u = sp.t / FX_SPARK_LIFE;
            const float sc = FX_SPARK_DRAW * (1.f - 0.55f * u);
            const auto sz = fxSparkTex_.getSize();
            sf::Sprite s(fxSparkTex_);
            s.setOrigin({sz.x * 0.5f, sz.y * 0.5f});
            s.setScale({sc, sc});
            s.setPosition({sx, sy});
            s.setColor({255, 255, 255, alpha(u, 1.2f)});
            target.draw(s);
        }

    // ── Slash arc LAST, on top of the burst it caused: the blade is the
    //    thing the eye should catch, and an impact bloom drawn over its
    //    belly made the crescent read as two disconnected streaks (seen in
    //    the first evidence dump). Pops in at full strength, fades while it
    //    scales up and sweeps across the front of the player. ──
    if (slashT_ >= 0.f) {
        const int di = static_cast<int>(slashDir_);
        if (di >= 0 && di < static_cast<int>(Dir::Count) && fxSlashOk_[di]) {
            const float u = slashT_ / FX_SLASH_LIFE;
            const float e = 1.f - (1.f - u) * (1.f - u); // ease-out
            const float sc = FX_SLASH_DRAW *
                (FX_SLASH_SCALE0 + (FX_SLASH_SCALE1 - FX_SLASH_SCALE0) * e);
            const auto sz = fxSlashTex_[di].getSize();
            sf::Sprite s(fxSlashTex_[di]);
            s.setOrigin({sz.x * 0.5f, sz.y * 0.5f});
            s.setScale({sc, sc});
            s.setRotation(sf::degrees(FX_SLASH_SWEEP0 +
                                      (FX_SLASH_SWEEP1 - FX_SLASH_SWEEP0) * e));
            s.setPosition({slashX_ + ox, slashY_ + oy});
            s.setColor({255, 255, 255, alpha(u, 1.15f)});
            target.draw(s);
        }
    }

}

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
// the boundaries are real clock hours now (1 real second = 1 game minute):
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

void Game::renderGameAndPause(float dt) {
    window_.clear(sf::Color(20, 20, 30));
    fxTime_ += dt;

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
    drawGroundItems(*target); // world loot under the player sprite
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
        f.light     = {psx / static_cast<float>(WIN_W),
                       (psy + sprites_.drawHeight() * 0.5f) /
                           static_cast<float>(WIN_H)}; // player centre, uv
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
    const auto s3 = tick();
    // Suppressed while a modal is up — the toast is re-drawn AFTER it below
    // so a load-failure message is never hidden behind the dialog that
    // reported it (the pause path keeps its single draw at the same spot).
    if (toastTimer_ > 0.f && uiMode_ == UiModal::None)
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

    // Pause overlay on top of the (frozen) game frame
    if (state_ == GameState::Pause)
        drawPauseOverlay(window_, uiFont_, uiFontOk_, lang_, pauseSel_,
                         anySaves());

    // ── Save-system modals over everything drawn so far (they are only ever
    //    opened FROM the pause list), then the toast on top of them. ──
    if (uiMode_ == UiModal::Browser) {
        drawLoadBrowser(window_, uiFont_, uiFontOk_, lang_, browser_,
                        browserSel_, modalHover());
        if (toastTimer_ > 0.f)
            drawToast(window_, uiFont_, uiFontOk_, toast_, toastTimer_);
    } else if (uiMode_ == UiModal::Confirm) {
        drawConfirmDialog(window_, uiFont_, uiFontOk_, lang_, confirmSel_,
                          modalHover());
    }

    // Death overlay drawn last (after the banner, so both could coexist —
    // though updateGame stops the banner timer on death anyway).
    if (state_ == GameState::Dead)
        drawDeathOverlay(window_, uiFont_, uiFontOk_, lang_);
}

// ── APOC_SAVE_TEST=1: round-trip the whole run state through a slot ───
// Same env-var pattern as APOC_SELFTEST (sprite_selftest.cpp): run BEFORE
// the window loop and exit with 0 = pass / 1 = fail. The window itself is
// constructed as usual (main() already probed the display). The rolling
// contract itself (prune/migration/corrupt/clear) lives in slotsSelfTest.
int Game::saveSelfTest() {
    int fails = 0;
    const auto fail = [&fails](const char* what) {
        std::printf("[savetest] FAIL: %s\n", what);
        ++fails;
    };

    // 1. Fresh run — rule 1 of the save spec: startRun clears the store
    //    and checkpoints at spawn, so EXACTLY one slot exists afterwards.
    startRun();
    if (listSaves().size() != 1)
        fail("startRun() did not leave exactly the spawn checkpoint slot");

    // 2. Recognizable pattern (an empty world couldn't prove anything).
    if (enemies_.empty() || groundItems_.empty()) {
        std::printf("[savetest] FAIL: empty world (enemies=%zu groundItems=%zu)\n",
                    enemies_.size(), groundItems_.size());
        window_.close();
        return 1;
    }
    const std::size_t groundN = groundItems_.size();
    player_.x += 123.f;
    player_.y -= 45.f;
    survival_.health = 7.5f;
    survival_.hunger.level = 13.f;
    survival_.hunger.saturation = 4.25f;
    inv_.add(ItemType::Water);
    inv_.selected = 3;
    toast_ = "测试 save round-trip";
    toastTimer_ = 1.25f;
    enemies_[0].hp = 11.5f;
    days_ = 42;          // day/night clock (save format v2)
    timeOfDay_ = 0.723f;
    const float wantX = player_.x;
    const float wantY = player_.y;

    // 3. Save — appends a NEW slot (the spawn checkpoint is not overwritten).
    if (!writeNewSlot())
        fail("writeNewSlot() returned false");
    const std::vector<SaveMeta> afterSave = listSaves();
    if (afterSave.size() != 2)
        fail("manual save did not append a second slot");
    // The NEWEST slot is what loadRun()/PAUSE_LOAD resume — read its header.
    const std::filesystem::path path =
        afterSave.empty() ? std::filesystem::path{}
                          : std::filesystem::path(afterSave.front().slotPath);
    if (!path.empty()) {
        std::ifstream in(path, std::ios::binary);
        std::string header;
        std::getline(in, header);
        if (header != "apoc-save " + std::to_string(SAVE_VERSION))
            fail("save header is not the current version");
    }

    // 4. Scramble the in-memory run so a successful load can only have come
    //    from the file. (startRun() checkpoints at spawn — rule 1 — which
    //    would clobber the very save under test in step 3, so mutate
    //    directly instead.)
    player_.x = -1.f;
    survival_.health = 1.f;
    inv_ = Inventory{};
    toast_ = "scrambled";
    days_ = 7;
    timeOfDay_ = 0.111f;

    // 5. Load — loadRun() picks the NEWEST slot (the step-3 save).
    if (!loadRun()) {
        fail("loadRun() returned false");
    } else {
        // 6. Every mutated value must round-trip bit-exactly.
        if (player_.x != wantX)
            fail("player.x did not round-trip");
        if (player_.y != wantY)
            fail("player.y did not round-trip");
        if (survival_.health != 7.5f)
            fail("survival.health did not round-trip");
        if (survival_.hunger.level != 13.f)
            fail("hunger.level did not round-trip");
        if (survival_.hunger.saturation != 4.25f)
            fail("hunger.saturation did not round-trip");
        if (inv_.selected != 3)
            fail("inv.selected did not round-trip");
        // inv_.add(Water) is a mutation too — it must survive as well.
        if (inv_.slots[0].type != ItemType::Water || inv_.slots[0].count != 1)
            fail("hotbar slot (Water) did not round-trip");
        if (toast_ != "测试 save round-trip")
            fail("toast did not round-trip");
        if (enemies_.empty() || enemies_[0].hp != 11.5f)
            fail("enemies[0].hp did not round-trip");
        if (groundItems_.size() != groundN)
            fail("groundItems_.size() did not round-trip");
        if (days_ != 42)
            fail("days did not round-trip");
        if (timeOfDay_ != 0.723f)
            fail("timeOfDay did not round-trip");
    }

    // 7. Always clear the whole store when the harness is done.
    clearAllSaves();

    if (fails == 0)
        std::printf("[savetest] PASS (x/y, health, hunger, inv, toast, "
                    "enemy hp, ground items, days/timeOfDay round-tripped "
                    "through a slot; header current version)\n");
    else
        std::printf("[savetest] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}

// ── APOC_SLOTS_TEST=1: the rolling SAVE_MAX_SLOTS store ───────────────
// Same env-var pattern (exit 0 = pass), runs BEFORE the window loop.
// Contract points, in order:
//   1. migration — a fabricated legacy save.dat MOVES into saves/ as the
//      first slot, the old file is gone, the payload parses bit-exact;
//   2. rolling prune — 10 writes into an empty store leave EXACTLY 8
//      (SAVE_MAX_SLOTS), newest first, the 2 oldest FILES deleted;
//   3. round-trip — write a known state, loadSlot() restores every field
//      bit-exactly AND leaves the slot itself untouched (load = read);
//   4. corrupt slot — a garbage .apoc (+ junk .png) is skipped AND both
//      files deleted, the 8 good slots stay in place;
//   5. clearAllSaves — store empty, anySaves() false, dir restored.
// Every artifact it creates is removed before returning.
int Game::slotsSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[slotstest] %-3s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };
    const std::filesystem::path dir = savesDir();
    const auto countExt = [&](const char* ext) {
        int n = 0;
        std::error_code ec;
        std::filesystem::directory_iterator it(dir, ec);
        if (ec)
            return 0;
        for (const auto& e : it)
            if (e.is_regular_file(ec) && e.path().extension() == ext)
                ++n;
        return n;
    };
    std::error_code ec;

    // 0. Populated world for the battery (startRun = clear + spawn slot),
    //    then wipe so step 1 starts from an empty store; drop any stray
    //    legacy file the boot migration didn't already consume.
    startRun();
    clearAllSaves();
    std::filesystem::remove(legacySavePath(), ec);
    if (enemies_.empty() || groundItems_.empty()) {
        std::printf("[slotstest] FAIL: empty world (enemies=%zu groundItems=%zu)\n",
                    enemies_.size(), groundItems_.size());
        window_.close();
        return 1;
    }

    // ── 1. Legacy migration ──
    {
        SaveState s;
        s.playerX = 1234.5f;
        s.playerY = 678.25f;
        s.days = 9;
        s.timeOfDay = 0.42f;
        s.survival.health = 6.5f;
        s.survival.hunger.level = 11.25f;
        s.inv.selected = 4;
        s.inv.slots[0] = {ItemType::Water, 3};
        s.toast = "legacy 迁移";
        s.groundItems.push_back(GroundItem{ItemType::Bread, 55.f, 66.f});
        Enemy e;
        e.x = 77.f;
        e.y = 88.f;
        e.hp = 3.5f;
        e.alive = true;
        s.enemies.push_back(e);
        if (!saveWrite(legacySavePath(), s)) {
            std::printf("[slotstest] FAIL: could not fabricate save.dat\n");
            window_.close();
            return 1;
        }
        const std::filesystem::path slot =
            slots::migrateLegacy(legacySavePath(), dir);
        check(!slot.empty(), "migration created a slot");
        check(!std::filesystem::exists(legacySavePath(), ec),
              "legacy save.dat is gone");
        SaveState back;
        const bool parsed = !slot.empty() && saveRead(slot, back);
        check(parsed && back.playerX == 1234.5f && back.playerY == 678.25f &&
                  back.days == 9 && back.timeOfDay == 0.42f &&
                  back.survival.health == 6.5f &&
                  back.survival.hunger.level == 11.25f &&
                  back.inv.selected == 4 &&
                  back.inv.slots[0].type == ItemType::Water &&
                  back.inv.slots[0].count == 3 && back.toast == "legacy 迁移" &&
                  back.groundItems.size() == 1 && back.enemies.size() == 1 &&
                  back.enemies[0].hp == 3.5f,
              "legacy slot parses bit-exact (payload/version untouched)");
    }

    // ── 2. Rolling prune: 10 writes into an EMPTY store → exactly 8 ──
    clearAllSaves(); // step 1's migration slot is not part of this count
    for (int i = 1; i <= 10; ++i) {
        survival_.health = 1.f + static_cast<float>(i); // order marker
        if (!writeNewSlot()) {
            std::printf("[slotstest] FAIL: write #%d failed\n", i);
            break;
        }
    }
    {
        const std::vector<SaveMeta> list = listSaves();
        check(static_cast<int>(list.size()) == SAVE_MAX_SLOTS,
              "10 writes leave exactly 8 slots");
        check(countExt(".apoc") == SAVE_MAX_SLOTS,
              "the 2 oldest .apoc files are physically deleted");
        bool ordered = true;
        for (std::size_t k = 1; k < list.size(); ++k)
            if (!(list[k - 1].slotPath > list[k].slotPath))
                ordered = false;
        check(ordered, "listSaves() newest-first (slot keys strictly descend)");
        check(!list.empty() && list.front().health == 11.f,
              "newest slot is write #10 (health 11)");
        check(!list.empty() && list.back().health == 4.f,
              "oldest surviving slot is write #3 (health 4)");
    }

    // ── 3. Round-trip through a slot (the save-test field battery) ──
    const std::size_t groundN = groundItems_.size();
    player_.x += 123.f;
    player_.y -= 45.f;
    survival_.health = 7.5f;
    survival_.hunger.level = 13.f;
    survival_.hunger.saturation = 4.25f;
    inv_.add(ItemType::Water);
    inv_.selected = 3;
    toast_ = "测试 slot round-trip";
    enemies_[0].hp = 11.5f;
    days_ = 42;
    timeOfDay_ = 0.723f;
    const float wantX = player_.x;
    const float wantY = player_.y;
    check(writeNewSlot(), "round-trip slot written");
    const std::vector<SaveMeta> rt = listSaves();
    check(!rt.empty(), "round-trip slot listed");
    const std::string rtPath = rt.empty() ? std::string{} : rt.front().slotPath;

    player_.x = -1.f; // scramble: only the file can restore these
    survival_.health = 1.f;
    inv_ = Inventory{};
    toast_ = "scrambled";
    days_ = 7;
    timeOfDay_ = 0.111f;

    const bool loaded = !rtPath.empty() && loadSlot(rtPath);
    check(loaded, "loadSlot() parsed the round-trip slot");
    if (loaded) {
        check(player_.x == wantX && player_.y == wantY,
              "player x/y round-trip");
        check(survival_.health == 7.5f, "health round-trip");
        check(survival_.hunger.level == 13.f &&
                  survival_.hunger.saturation == 4.25f,
              "hunger round-trip");
        check(inv_.selected == 3 &&
                  inv_.slots[0].type == ItemType::Water &&
                  inv_.slots[0].count == 1,
              "inventory round-trip");
        check(toast_ == "测试 slot round-trip", "toast round-trip");
        check(!enemies_.empty() && enemies_[0].hp == 11.5f,
              "enemy hp round-trip");
        check(groundItems_.size() == groundN, "ground items round-trip");
        check(days_ == 42 && timeOfDay_ == 0.723f,
              "days/timeOfDay round-trip");
        // Load is READ-ONLY: same slot still there, still newest.
        const std::vector<SaveMeta> after = listSaves();
        check(!after.empty() && after.front().slotPath == rtPath,
              "loadSlot did not rewrite/reorder the slot");
    }

    // ── 4. Corrupt slot: skipped + deleted, good slots intact ──
    {
        // Newest-looking key, so the skip can't hide behind ordering;
        // the companion junk .png must go with it.
        const std::filesystem::path bad = dir / "9999999999_999999.apoc";
        const std::filesystem::path badPng = dir / "9999999999_999999.png";
        {
            std::ofstream o(bad, std::ios::binary | std::ios::trunc);
            o << "not a save at all\n";
        }
        {
            std::ofstream o(badPng, std::ios::binary | std::ios::trunc);
            o << "junk";
        }
        const std::vector<SaveMeta> list = listSaves(); // [slots] removed corrupt slot …
        check(!std::filesystem::exists(bad, ec), "corrupt .apoc skipped+deleted");
        check(!std::filesystem::exists(badPng, ec),
              "corrupt slot's .png deleted too");
        check(static_cast<int>(list.size()) == SAVE_MAX_SLOTS,
              "the 8 good slots stay intact");
        check(!list.empty() && list.front().slotPath == rtPath,
              "newest good slot unchanged after corrupt skip");
    }

    // ── 5. clearAllSaves empties the store ──
    clearAllSaves();
    check(!anySaves(), "anySaves() false after clearAllSaves()");
    check(countExt(".apoc") == 0 && countExt(".png") == 0,
          "no .apoc/.png left in the store");
    std::filesystem::remove(dir, ec); // restore pre-test state (dir gone)

    if (fails == 0)
        std::printf("[slotstest] PASS (migration, rolling prune to %d, "
                    "bit-exact round-trip, corrupt skipped+deleted, "
                    "clearAll emptied the store)\n", SAVE_MAX_SLOTS);
    else
        std::printf("[slotstest] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}

// APOC_AUDIO_TEST=1 — proves three separate things and says WHICH one broke:
//   (a) every one of the 10 wavs loads (a file problem is always a FAIL),
//   (b) with a device, a play() really reports Playing via getStatus()
//       and the mute flag really gates play(),
//   (c) without a device, Audio disables itself silently (no throw/abort)
//       and play() stays a safe no-op → the run PASSES with a note.
int Game::audioSelfTest() {
    int fails = 0;
    const auto fail = [&fails](const char* what) {
        std::printf("[audiotest] FAIL: %s\n", what);
        ++fails;
    };

    // Mute must start (and end) false — a stray flag would fake (b).
    audio_.setMuted(false);

    // (a) Buffers: independent of any playback device.
    const int want = static_cast<int>(Audio::Sfx::Count);
    if (audio_.loadedCount() != want) {
        std::printf("[audiotest] FAIL: only %d/%d buffers loaded (missing or "
                    "corrupt wav in sounds/)\n",
                    audio_.loadedCount(), want);
        return 1;
    }

    if (!audio_.available()) {
        // (c) No device is a designed-for state, not a defect: buffers are
        // all in, the flag is down, and play() below is a no-op.
        audio_.play(Audio::Sfx::Confirm); // must not throw/abort
        std::printf("[audiotest] %d/%d buffers OK — no playback device, "
                    "audio disabled as designed (PASS)\n",
                    audio_.loadedCount(), want);
        audio_.setMuted(false);
        return 0;
    }

    // (b) Real device → playback and gating must be observable.
    audio_.play(Audio::Sfx::Confirm);
    if (!audio_.isPlaying(Audio::Sfx::Confirm))
        fail("play(Confirm) but getStatus() never reported Playing");

    // Muted play() must be a no-op. Fail has NOT been played yet anywhere in
    // this harness, so "not playing" right after the call proves the muted
    // play never started it (checking a voice the smoke loop below already
    // started would be reading a leftover, not a gating failure).
    audio_.setMuted(true);
    audio_.play(Audio::Sfx::Fail);
    if (audio_.isPlaying(Audio::Sfx::Fail))
        fail("muted play() started a sound");
    audio_.setMuted(false);

    // …and unmuting restores playback for real.
    audio_.play(Audio::Sfx::Fail);
    if (!audio_.isPlaying(Audio::Sfx::Fail))
        fail("unmuted play() did not start the sound");

    if (audio_.muted())
        fail("muted() still true after setMuted(false)");

    // Smoke: touch every voice (any throw or crash would abort the harness).
    for (int i = 0; i < want; ++i)
        audio_.play(static_cast<Audio::Sfx>(i));

    std::printf("[audiotest] %d/%d buffers, device present, playback and "
                "mute gating OK\n",
                audio_.loadedCount(), want);
    audio_.setMuted(false); // leave the flag clean, whatever happened above
    return fails == 0 ? 0 : 1;
}

// ── APOC_COLLISION_TEST=1: contact-combat regression in a fixed scene ──
// Same env-var pattern as the other harnesses (exit 0 = pass): runs BEFORE
// the window loop, then exits. One scene, two reported bugs, eight checks:
//   part 1 — an ALERTED zombie walking straight down at a stationary
//            player must stop with this-axis box overlap ≤
//            ENEMY_PLAYER_MAX_OVERLAP while STILL touching, so the bites
//            keep landing (the "walks inside me and bites inescapably" half);
//   part 2 — a zombie centred in the player's body must take a hit even
//            with the player facing away (the "and I can't hit back" half);
//   gates  — facing (outside the point-blank radius), range and wall are
//            re-checked so the fix can never have *deleted* those gates.
// The scene is wall-probed at start-up, so a future map change that puts a
// wall (or a Safe district) under the lane fails loudly instead of
// silently proving nothing.
int Game::collisionSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[collision] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };

    const float halfW = sprites_.halfWidth();
    const float drawH = sprites_.drawHeight();

    // Fixed scene: player at the CENTRE of room (0,0) — player x is the
    // box CENTRE, y its TOP. The zombie starts 140 px directly above and
    // walks straight down (dx = 0 → vertical is the dominant axis every
    // frame), so penetration is measured as the boxes' y-overlap.
    constexpr float kPX = 400.f;        // room(0,0) centre = player x
    constexpr float kPY = 400.f;        // player box top
    constexpr float kEY = kPY - 140.f;  // zombie box top at t=0
    constexpr float kDt = 1.f / 60.f;
    constexpr int   kSteps = 120;       // simulated 2.0 s

    // 1. Scene verification: whole approach lane (both box edges included)
    //    wall-free, and the district must not be Safe (a Safe district
    //    zeroes contact damage and part 1 would prove nothing).
    int probes = 0, clear = 0;
    for (float y = kEY; y <= kPY + drawH; y += 16.f)
        for (const float sx : {kPX - halfW, kPX, kPX + halfW}) {
            ++probes;
            if (!isWallAt(sx, y))
                ++clear;
        }
    check(probes == clear, "scene lane is wall-free");
    const District& dist = district(0, 0);
    check(dist.tag != DistrictTag::Safe, "scene district is not Safe");

    // 2. Part 1 — approach under the cap, bites still land at contact.
    //    Alerted, mercy-windowed exactly like generateEnemies() would; the
    //    roomChange=false keeps the release-then-alert block out of it.
    Enemy foe;
    foe.id = 0xC0FFEEu;
    foe.x = kPX;
    foe.y = kEY;
    foe.hp = ENEMY_HP;
    foe.alive = true;
    foe.alerted = true;
    foe.attackCd = ENEMY_FIRST_HIT_DELAY;
    foe.rng = foe.id | 1u;
    std::vector<Enemy> foes{foe};
    std::vector<GroundItem> drops;

    float damage = 0.f, maxOv = 0.f;
    for (int i = 0; i < kSteps; ++i) {
        damage += updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                /*roomChanged=*/false, 0, 0);
        const float ov = std::min(kPY + drawH, foes[0].y + drawH) -
                         std::max(kPY, foes[0].y);
        maxOv = std::max(maxOv, ov);
    }
    std::printf("[collision] part1: max penetration %.1f px (cap %.1f), "
                "bites taken %.1f dmg in %d steps\n",
                static_cast<double>(maxOv),
                static_cast<double>(ENEMY_PLAYER_MAX_OVERLAP),
                static_cast<double>(damage), kSteps);
    check(maxOv <= ENEMY_PLAYER_MAX_OVERLAP + 0.01f,
          "penetration never exceeds ENEMY_PLAYER_MAX_OVERLAP");
    check(damage > 0.f, "bites still land while zombie is pressed against player");

    // 3. Part 2 — zombie centred inside the body, player facing AWAY.
    foes[0].x = kPX;
    foes[0].y = kPY;
    foes[0].hp = ENEMY_HP;
    foes[0].alive = true;
    int hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH);
    std::printf("[collision] part2: hits=%d (centred zombie, facing away)\n", hits);
    check(hits >= 1, "point-blank: centred zombie is hittable facing away");

    // 4a. Facing gate must still reject OUTSIDE the point-blank radius:
    //     zombie 100 px below (in ATTACK_RANGE=110, out of 28), dot < 0.
    foes[0].y = kPY + 100.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH);
    check(hits == 0, "facing gate intact outside point-blank radius");

    // 4b. Range gate: facing toward it, but centre distance 150 > 110.
    foes[0].y = kPY + 150.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Down, drawH);
    check(hits == 0, "range gate intact");

    // 4c. Wall gate: room (0,0)/(0,1) wall band is x ∈ [784, 800). A player
    //     centred at 760 and a zombie centred at 810 sit 50 px apart — in
    //     range, in front — but the midpoint (785, 186) is on the wall and
    //     OFF the door slot (door y-band is [320, 480); box top 150 →
    //     centre y 186, deliberately outside it).
    foes[0].x = 810.f;
    foes[0].y = 150.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, 760.f, 150.f, Dir::Right, drawH);
    check(hits == 0, "wall gate intact");

    if (fails == 0)
        std::printf("[collision] PASS (8 checks: lane, district, cap, bites, "
                    "point-blank, facing, range, wall)\n");
    else
        std::printf("[collision] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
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
    // specific moment (0.95 = 22:48, deep night).
    if (const char* tv = std::getenv("APOC_TOD"); tv && *tv) {
        const float t = std::strtof(tv, nullptr);
        if (t >= 0.f && t < 1.f)
            timeOfDay_ = t;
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
    unsigned    shotN   = 90;
    if (const char* v = std::getenv("APOC_SHOTS_N"); v && *v)
        shotN = static_cast<unsigned>(std::atoi(v));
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
