// One-shot probe: prove the restructured day-string snprintf in
// src/ui_hud.cpp (ui_hud.cpp, drawHud) is BYTE-IDENTICAL to the nested
// ternary it replaced.
//
// Why a probe instead of a screenshot: the branch that changed is
// `p.days >= WIN_DAYS` (day 50+), which no APOC_* env var can reach — the
// default capture is day 1. Screenshots would therefore compare only the
// branch that was NOT restructured. This enumerates every combination of
// (days, hordeTonight, zh) instead, so the whole input space is covered,
// not a sample of it.
//
// Build & run (no display needed):
//   g++ -std=c++20 -O2 -o /tmp/day_probe tools/probe_day_string.cpp && /tmp/day_probe
// Exit 0 = every combination matches; 1 = a mismatch (printed).
#include <cstdio>
#include <cstring>

static constexpr int WIN_DAYS = 50;

// ── OLD: exactly the code that was in ui_hud.cpp before the fix ──────────
static void oldFormat(char* day, std::size_t n, int days, bool hordeTonight,
                      bool zh) {
    if (zh)
        std::snprintf(day, n,
                      days < WIN_DAYS
                          ? (hordeTonight ? "第 %d / %d 天 · 今晚兽潮"
                                          : "第 %d / %d 天")
                          : "第 %d 天",
                      days, WIN_DAYS);
    else
        std::snprintf(day, n,
                      days < WIN_DAYS
                          ? (hordeTonight ? "Day %d / %d · HORDE"
                                          : "Day %d / %d")
                          : "Day %d",
                      days, WIN_DAYS);
}

// ── NEW: exactly what ui_hud.cpp does now ────────────────────────────────
static void newFormat(char* day, std::size_t n, int days, bool hordeTonight,
                      bool zh) {
    if (zh) {
        if (days >= WIN_DAYS)
            std::snprintf(day, n, "第 %d 天", days);
        else
            std::snprintf(day, n,
                          hordeTonight ? "第 %d / %d 天 · 今晚兽潮"
                                       : "第 %d / %d 天",
                          days, WIN_DAYS);
    } else {
        if (days >= WIN_DAYS)
            std::snprintf(day, n, "Day %d", days);
        else
            std::snprintf(day, n,
                          hordeTonight ? "Day %d / %d · HORDE"
                                       : "Day %d / %d",
                          days, WIN_DAYS);
    }
}

int main() {
    char a[64], b[64];
    int mismatches = 0, checked = 0;
    // -1 catches "below day 1" (shouldn't happen, but the format must not
    // care), 0 and 1 sit either side of the horde predicate, then every day
    // through the goal and well past it (the restructured branch).
    for (int days = -1; days <= WIN_DAYS + 5; ++days)
        for (int h = 0; h < 2; ++h)
            for (int l = 0; l < 2; ++l) {
                const bool horde = h != 0, zh = l != 0;
                oldFormat(a, sizeof a, days, horde, zh);
                newFormat(b, sizeof b, days, horde, zh);
                ++checked;
                if (std::strcmp(a, b) != 0) {
                    ++mismatches;
                    std::printf("MISMATCH days=%d horde=%d zh=%d\n"
                                "  old: %s\n  new: %s\n",
                                days, horde, zh, a, b);
                }
            }

    // Spot-check the restructured branch actually produces the goal string:
    // a "match" that agreed on both being empty would be worthless.
    newFormat(a, sizeof a, WIN_DAYS, false, true);
    if (std::strcmp(a, "第 50 天") != 0) {
        ++mismatches;
        std::printf("SANITY FAIL: expected \"第 50 天\", got \"%s\"\n", a);
    }
    newFormat(b, sizeof b, WIN_DAYS, true, false);
    if (std::strcmp(b, "Day 50") != 0) {
        ++mismatches;
        std::printf("SANITY FAIL: expected \"Day 50\", got \"%s\"\n", b);
    }

    std::printf("%s: %d combination(s) compared, %d mismatch(es)\n",
                mismatches ? "FAILED" : "PASSED", checked, mismatches);
    return mismatches ? 1 : 0;
}
