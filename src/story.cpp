#include "story.hpp"

#include <algorithm>

namespace {

// ── Opening narration ───────────────────────────────────────────────────
// Four pages. Each one earns its screen:
//   1. the event (what happened, no exposition dump),
//   2. the world shape (25 districts, one rumour: the Last Sanctuary),
//   3. THE RULE THE PLAYER WILL FEEL (nights escalate with days survived —
//      this is the DANGER_* curve made legible, so it reads as design and
//      not as enemies secretly getting faster),
//   4. the survival basics the HUD assumes (safe zones heal, torches burn,
//      don't leave empty-handed).
constexpr StoryPage kIntro[] = {
    {"隔离带失守那天，没有人被通知。",
     "Nobody was told the day the quarantine line fell."},
    {"城市被划成二十五块。广播里只剩一句：向末日圣所靠拢。",
     "The city was cut into twenty-five blocks. One line survived on the "
     "radio: head for the Last Sanctuary."},
    {"白天搜刮，入夜别再走动。你活得越久，它们跑得越快。",
     "Scavenge by day; after dark, stop moving. The longer you last, the "
     "faster they run."},
    {"安全区会慢慢治好你，火把能撑半宿。别空手出门。",
     "Safe zones mend you slowly, a torch buys half a night. Never leave "
     "empty-handed."},
};

constexpr StoryPage kEpilogueFirst[] = {
    {"你没能熬过最初几夜。", "You did not last the first nights."},
};
constexpr StoryPage kEpilogueLong[] = {
    {"你撑过了几个夜晚。这里终究没有你的位置。",
     "You outlasted a few nights. This place still had no room for you."},
};
constexpr StoryPage kEpilogueLegend[] = {
    {"你走得很远。末日圣所的门，也许真的存在。",
     "You got far. Maybe the Last Sanctuary's door is real after all."},
};

} // namespace

int introPageCount() {
    return static_cast<int>(sizeof(kIntro) / sizeof(*kIntro));
}

const StoryPage& introPage(int i) {
    if (i < 0) i = 0;
    const int last = introPageCount() - 1;
    if (i > last) i = last;
    return kIntro[i];
}

int storyAdvance(int page, int count) {
    if (count <= 0)
        return 0;
    const int last = count - 1;
    if (page < 0)
        page = 0;             // defensive: a negative cursor is page 0
    return std::min(page + 1, last);
}

EpilogueBand epilogueBand(int days) {
    if (days >= 7)
        return EpilogueBand::Legend;
    if (days >= 3)
        return EpilogueBand::LongRun;
    return EpilogueBand::FirstNights;
}

const char* epilogueZh(EpilogueBand b) {
    switch (b) {
    case EpilogueBand::Legend:     return kEpilogueLegend[0].zh;
    case EpilogueBand::LongRun:    return kEpilogueLong[0].zh;
    case EpilogueBand::FirstNights: return kEpilogueFirst[0].zh;
    }
    return kEpilogueFirst[0].zh;
}

const char* epilogueEn(EpilogueBand b) {
    switch (b) {
    case EpilogueBand::Legend:     return kEpilogueLegend[0].en;
    case EpilogueBand::LongRun:    return kEpilogueLong[0].en;
    case EpilogueBand::FirstNights: return kEpilogueFirst[0].en;
    }
    return kEpilogueFirst[0].en;
}
