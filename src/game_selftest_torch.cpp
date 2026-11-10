// ── APOC_TORCH_TEST harness (its own file: one harness, one file) ──────────
// Task 3e contracts: the torch widens ONLY the night pool, daylight is
// bit-identical with or without a torch, the switch eases instead of
// popping, and torchHeld(inv_) reads the right slot. Everything drives the two
// PURE helpers (lanternTargetRadius / stepLightRadius) — no window, no
// render loop; the headless skip is main's usual exit 77.

#include "game.hpp"

#include <cmath>
#include <cstdio>

int Game::torchSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[torch] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };
    const auto near = [](float a, float b, float eps = 1e-6f) {
        return std::fabs(a - b) <= eps;
    };

    // ── (a) DAY: torch in hand changes NOTHING (exactly, not ≈) ──
    const float dayBare = lanternTargetRadius(0.f, false);
    const float dayTorch = lanternTargetRadius(0.f, true);
    check(dayBare == LANTERN_RADIUS_DAY && dayTorch == LANTERN_RADIUS_DAY &&
              dayBare == dayTorch,
          "day (dark=0): with AND without torch == LANTERN_RADIUS_DAY, bit-equal");

    // ── (b) NIGHT: the stops land on the config constants ──
    check(near(lanternTargetRadius(1.f, true), LIGHT_RADIUS_TORCH_NIGHT),
          "dark=1 + torch target == LIGHT_RADIUS_TORCH_NIGHT");
    check(near(lanternTargetRadius(1.f, false), LANTERN_RADIUS_NIGHT),
          "dark=1 bare target == LANTERN_RADIUS_NIGHT");
    check(LIGHT_RADIUS_TORCH_NIGHT > LANTERN_RADIUS_NIGHT,
          "torch pool strictly larger than the bare pool");

    // The lerp line: at every sampled darkness the torch target sits between
    // DAY and the torch stop, is strictly wider than bare once lit — and BOTH
    // curves only ever SHRINK as night deepens (0.45 → 0.22/0.38: the pool
    // tightening into midnight IS the design), so a single non-increasing
    // sweep per curve proves no dip/crossover hides anywhere, while the
    // torch's advantage widens from 0 (noon) to its max at midnight.
    bool lerpOk = true, wideOk = true, monoOk = true, gapGrow = true;
    float prevT = 1e9f, prevB = 1e9f, prevGap = -1.f;
    for (int i = 0; i <= 20; ++i) {
        const float dark = static_cast<float>(i) / 20.f;
        const float t = lanternTargetRadius(dark, true);
        const float b = lanternTargetRadius(dark, false);
        const float lo = std::min(LANTERN_RADIUS_DAY, LIGHT_RADIUS_TORCH_NIGHT);
        const float hi = std::max(LANTERN_RADIUS_DAY, LIGHT_RADIUS_TORCH_NIGHT);
        if (t < lo - 1e-6f || t > hi + 1e-6f)
            lerpOk = false;
        if (dark > 0.f && !(t > b + 1e-9f))
            wideOk = false;
        if (t > prevT + 1e-7f || b > prevB + 1e-7f)
            monoOk = false; // no upward wiggle: deeper night ⇒ never wider
        const float gap = t - b;
        if (gap + 1e-7f < prevGap)
            gapGrow = false; // the advantage only ever grows after dusk
        prevT = t;
        prevB = b;
        prevGap = gap;
    }
    check(lerpOk, "every torch target lies between DAY and the torch stop");
    check(wideOk, "once lit (dark>0) torch target is strictly wider, all the way");
    check(monoOk, "both pools only shrink as night deepens (design: tighten to midnight)");
    check(gapGrow && near(prevGap,
                          LIGHT_RADIUS_TORCH_NIGHT - LANTERN_RADIUS_NIGHT),
          "torch advantage grows monotonically with darkness (0 at noon -> max at midnight)");

    // A mid-ramp sample pins the exact formula (dark=0.5 = dusk edge case).
    check(near(lanternTargetRadius(0.5f, true),
               LANTERN_RADIUS_DAY +
                   0.5f * (LIGHT_RADIUS_TORCH_NIGHT - LANTERN_RADIUS_DAY)),
          "mid-ramp value matches the documented lerp exactly");

    // ── Smoothing: bounded, converging, idempotent, deterministic ──
    {
        // Largest real switch: day stop (0.45) → torch-night (0.38).
        const float from = LANTERN_RADIUS_DAY;
        const float to = LIGHT_RADIUS_TORCH_NIGHT;
        const float span = std::fabs(to - from);
        const int maxFrames =
            static_cast<int>(std::ceil(span / LIGHT_R_SMOOTH_STEP - 1e-6f));
        float cur = from;
        bool bounded = true, closing = true;
        for (int f = 1; f <= maxFrames; ++f) {
            const float before = std::fabs(to - cur);
            const float step = std::fabs(stepLightRadius(cur, to) - cur);
            if (step > LIGHT_R_SMOOTH_STEP + 1e-7f)
                bounded = false;
            cur = stepLightRadius(cur, to);
            if (std::fabs(to - cur) > before + 1e-9f)
                closing = false; // distance to target only ever shrinks
        }
        check(bounded, "one frame never moves more than LIGHT_R_SMOOTH_STEP");
        check(closing, "each frame lands strictly closer to the target");
        check(near(cur, to),
              "largest switch lands EXACTLY within the frame budget (no crawl)");
        check(near(stepLightRadius(cur, to), to) && near(stepLightRadius(to, to), to),
              "at target: idempotent (stays put, no jitter)");
        // Determinism: two identical sequences must match frame-for-frame.
        float a = from, b = from;
        for (int f = 0; f < 20; ++f) {
            a = stepLightRadius(a, to);
            b = stepLightRadius(b, to);
        }
        check(a == b, "two identical easing sequences are bit-identical");

        // Day-cycle sanity: easing is driven by dark × target each frame, so
        // a torch drop at night eases from a WIDER start than a noon drop.
        const float nightBare = lanternTargetRadius(1.f, false);
        const float nightTorch = lanternTargetRadius(1.f, true);
        float c = nightBare;
        const int nFrames = [&] {
            int n = 0;
            while (!near(c, nightTorch) && n < 500) {
                c = stepLightRadius(c, nightTorch);
                ++n;
            }
            return n;
        }();
        check(nFrames * LIGHT_R_SMOOTH_STEP >=
                      nightTorch - nightBare - LIGHT_R_SMOOTH_STEP - 1e-6f &&
                  nFrames <= 500,
              "night torch-in hand eases within budget (finite, bounded)");
        std::printf("[torch]     … night bare→torch: %.0f frames (%.2f s at 60 fps)\n",
                    static_cast<float>(nFrames), nFrames / 60.f);
        std::printf("[torch]     … worst switch (day→torch-night): %d frames\n",
                    maxFrames);
    }

    // ── torchHeld(inv_): the selector itself ──
    {
        // (The harness never ran a game; slots are their value-init 0 ⇒
        // empty ⇒ torchHeld(inv_) must be false.) Then hand ourselves a torch
        // in slot 0 and select it.
        check(!torchHeld(inv_), "empty hotbar: nothing held");
        inv_.selected = 3;
        inv_.slots[3] = {ItemType::Cloth, 2, 0}; // a MATERIAL in the slot
        check(!torchHeld(inv_), "cloth in the selected slot is NOT a torch");
        inv_.selected = 0;
        inv_.slots[0] = {ItemType::Torch, 1, 0};
        check(torchHeld(inv_), "selected torch → held (count 1, dur 0 fine)");
        inv_.selected = 1; // cursor elsewhere: the torch exists but isn't held
        check(!torchHeld(inv_), "cursor moved off → not held");
        inv_.selected = 0;
        inv_.slots[0] = {ItemType::Torch, 0, 0}; // wiped slot (count 0)
        check(!torchHeld(inv_), "count 0 in the selected slot → not held");
    }

    // ── BURN (task 4): burnDur is the free primitive — the darkness gate
    //    around it lives in updateTorchBurn (production; the harness runs
    //    before the loop and dispatch returns first), so everything below
    //    drives the fuel protocol with exact counts. No wall-clock anywhere:
    //    synthetic dt, dur decrements, toast timers.
    {
        const auto burn = [&](int n) {
            int emptied = 0;
            for (int i = 0; i < n; ++i)
                if (burnDur(inv_, inv_.selected, lang_, audio_, toast_,
                            toastTimer_))
                    ++emptied;
            return emptied;
        };

        // (i) SINGLE stick: one dur per call, the LAST tick empties the
        //     slot AND raises the burn-out toast (part 3, the only path
        //     that returns true for a lone torch).
        inv_ = Inventory{};
        inv_.add(ItemType::Torch, -1);
        inv_.selected = 0;
        check(inv_.slots[0].durability == TORCH_START_DUR &&
                  inv_.slots[0].count == 1,
              "fresh torch starts at TORCH_START_DUR, count 1");
        // Walk down to the threshold: silent above it …
        toastTimer_ = 0.f;
        toast_.clear();
        check(burn(TORCH_START_DUR - TORCH_LOW_FUEL_WARN - 1) == 0 &&
                  inv_.slots[0].durability == TORCH_LOW_FUEL_WARN + 1 &&
                  toastTimer_ <= 0.f,
              "fuel above the threshold: silent (no early ping)");
        // … ping fires exactly ON the crossing, once per stick (task 5) …
        check(burn(1) == 0 && inv_.slots[0].durability == TORCH_LOW_FUEL_WARN &&
                  toastTimer_ == TORCH_BURN_TOAST_SEC &&
                  (lang_ == Lang::ZH ? toast_ == "火把燃料不足"
                                     : toast_ == "Torch fuel low"),
              "LOW-FUEL ping exactly at TORCH_LOW_FUEL_WARN (once per stick)");
        // … then cadence continues silently to the last point.
        toastTimer_ = 0.f;
        toast_.clear();
        check(burn(TORCH_LOW_FUEL_WARN - 1) == 0 &&
                  inv_.slots[0].durability == 1 && inv_.slots[0].count == 1,
              "after the ping it keeps burning silently to the last point");
        toastTimer_ = 0.f;
        toast_.clear();
        check(burn(1) == 1 && inv_.slots[0].count == 0,
              "last tick empties the slot (burn-out)");
        check(toastTimer_ == TORCH_BURN_TOAST_SEC &&
                  (lang_ == Lang::ZH ? toast_ == "火把烧尽了"
                                     : toast_ == "The torch burned out"),
              "burn-out toast raised (bilingual, current language)");

        // (ii) STACK: the front stick pops at 0 and a FRESH stick takes the
        //      burn (TORCH_START_DUR, part 2) — fuel never hands over empty.
        inv_ = Inventory{};
        inv_.add(ItemType::Torch, -1);
        inv_.add(ItemType::Torch, -1);
        inv_.selected = 0;
        toastTimer_ = 0.f;
        toast_.clear();
        check(inv_.slots[0].count == 2, "second torch stacks onto one slot");
        check(burn(TORCH_START_DUR) == 0 &&
                  inv_.slots[0].count == 1 &&
                  inv_.slots[0].durability == TORCH_START_DUR,
              "front pops at 0, NEXT stick starts at full fuel");
        check(toastTimer_ > 0.f &&
                  (lang_ == Lang::ZH ? toast_ == "火把燃料不足"
                                     : toast_ == "Torch fuel low"),
              "stick 1 ended on its LOW-FUEL ping — never the burn-out line");
        check(burn(TORCH_START_DUR) == 1 && inv_.slots[0].count == 0,
              "second stick burns out -> slot empty");
        check(toastTimer_ > 0.f &&
                  (lang_ == Lang::ZH ? toast_ == "火把烧尽了"
                                     : toast_ == "The torch burned out"),
              "final line is the burn-out (overwrote the ping, single lane)");

        // (iii) Inert guards: wrong type / empty / out-of-range must not
        //       touch anything or count as an event.
        inv_ = Inventory{};
        inv_.add(ItemType::Bread, -1);
        inv_.selected = 0;
        const std::string keep = toast_;
        check(!burnDur(inv_, 0, lang_, audio_, toast_, toastTimer_),
              "non-torch slot: burnDur is a no-op");
        check(!burnDur(inv_, HOTBAR_SLOTS, lang_, audio_, toast_, toastTimer_) &&
                  !burnDur(inv_, -1, lang_, audio_, toast_, toastTimer_),
              "slot out of range: no-op, no OOB write");
        inv_.selected = 0;
        check(!burnDur(inv_, 0, lang_, audio_, toast_, toastTimer_),
              "empty slot: no-op");
        toast_ = keep; // leave the lane as we found it for later blocks

        // (iv) GATE quadrants (task 5): the whole burn condition as a pure
        //      predicate — edge-exact at the floor, day NEVER burns even
        //      when held, night never burns when something else is held.
        check(!burnGate(0.f, true),
              "day + held: off (daylight can never spend fuel)");
        check(!burnGate(0.f, false), "day + unheld: off");
        check(!burnGate(TORCH_BURN_DARK_MIN, true),
              "AT the floor: off (strict >, boundary is the OFF side)");
        check(burnGate(TORCH_BURN_DARK_MIN + 1e-6f, true),
              "just above the floor: ON (boundary is edge-exact)");
        check(!burnGate(1.f, false),
              "deep night + unheld: dormant (bag torch is free)");
        check(burnGate(1.f, true), "deep night + held: burning");

        // (v) FUEL PRESERVATION: a torch's durability is instance state.
        //     Moving a whole stack must not zero its fuel (a zero-dur torch
        //     is silently unburnable and poisons every later save).
        {
            // dur-0 front stick is already spent: burnDur pops it and hands
            // over to a fresh stick (or empties the slot).
            inv_ = Inventory{};
            inv_.slots[0] = {ItemType::Torch, 1, 0}; // count 1, burned out
            inv_.selected = 0;
            check(burnDur(inv_, 0, lang_, audio_, toast_, toastTimer_),
                  "zero-dur front stick: slot empties (burn-out)");
            check(inv_.slots[0].count == 0, "…and the slot is free");

            // Moving a torch stack through invMoveIn keeps its front dur.
            inv_ = Inventory{};
            inv_.slots[0] = {ItemType::Torch, 1, 120}; // half-burned torch
            ItemStack src = inv_.slots[0];
            inv_.slots[0] = ItemStack{}; // simulate lift onto cursor
            const bool ok = invMoveIn(inv_, src);
            check(ok && src.count == 0 && inv_.slots[0].count == 1 &&
                      inv_.slots[0].durability == 120,
                  "invMoveIn preserves the front stick's fuel");

            // The worn front gets its own cell; fresh remainder can merge
            // without refueling it or duplicating the worn durability.
            inv_ = Inventory{};
            inv_.slots[0] = {ItemType::Torch, 1, 40};
            inv_.slots[1] = {ItemType::Torch, 1, TORCH_START_DUR};
            src = {ItemType::Torch, 2, 80};
            const bool moved = invMoveIn(inv_, src);
            check(moved && src.count == 0 && inv_.slots[0].count == 2 &&
                      inv_.slots[0].durability == 40 &&
                      inv_.slots[1].durability == TORCH_START_DUR &&
                      inv_.slots[2].count == 1 &&
                      inv_.slots[2].durability == 80,
                  "invMoveIn isolates a worn torch before merging fresh ones");

            Chest chest;
            chest.slots[0] = {ItemType::Torch, 2, TORCH_START_DUR};
            src = {ItemType::Torch, 3, 60};
            const bool chestMoved = chestMoveIn(chest, src);
            check(chestMoved && src.count == 0 &&
                      chest.slots[0].count == 4 &&
                      chest.slots[0].durability == TORCH_START_DUR &&
                      chest.slots[1].count == 1 &&
                      chest.slots[1].durability == 60,
                  "chestMoveIn preserves one worn front and fresh remainder");

            inv_ = Inventory{};
            inv_.add(ItemType::Torch, -1);
            const bool pickedWorn = inv_.add(ItemType::Torch, 73);
            check(pickedWorn && inv_.slots[0].count == 1 &&
                      inv_.slots[1].count == 1 &&
                      inv_.slots[1].durability == 73,
                  "picking up a worn torch keeps its fuel in a separate slot");

            // Merging a partial front onto a fresh stack is refused
            // (no free refuel): slotClick keeps both stacks intact.
            inv_ = Inventory{};
            inv_.slots[0] = {ItemType::Torch, 1, 40};   // partial front
            inv_.slots[1] = {ItemType::Torch, 1, 240};  // fresh
            ItemStack held = inv_.slots[0];
            inv_.slots[0] = ItemStack{};
            slotClick(inv_.slots[1], held, false); // left-click merge attempt
            check(held.count == 1 && held.durability == 40 &&
                      inv_.slots[1].count == 1 && inv_.slots[1].durability == 240,
                  "slotClick refuses to merge partial front (no free refuel)");
        }
    }

    if (fails == 0)
        std::printf("[torch] PASS (day bit-equal, night stops, lerp ladder, "
                    "bounded easing, selector, burn: tick/ping/stack/toast/"
                    "guards/gate-quadrants)\n");
    else
        std::printf("[torch] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
