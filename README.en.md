# Apocalypse

**中文** | [English](README.en.md)

A top-down survival game in the spirit of the original Zelda. C++20 + SFML 3,
bilingual UI (Chinese / English), an 800×800 logical view, day/night cycle +
pickups + crafting + save slots.

Code comments are English; the root docs come in both languages — this file is
the English one, `README.md` is its section-by-section Chinese counterpart
(`tools/README.md` is Chinese-only for now). Every in-game string exists in
both languages, switched by `APOC_LANG` / the in-game menu.

---

## Just want to play? Download it

If you would rather not build it, grab a portable bundle (all dependencies
bundled — no SFML, no package manager). Open
**[Releases](https://github.com/zezhengjiang/Apocalypse/releases/latest)**
and take the asset for your OS:

| OS | Asset |
|---|---|
| Linux x86_64 | `Apocalypse-linux-x86_64.tar.gz` |
| Windows x86_64 | `Apocalypse-windows-x86_64.zip` |
| macOS (Apple silicon) | `Apocalypse-macos-arm64.zip` |
| macOS (Intel) | `Apocalypse-macos-x86_64.zip` |

**Linux**:

```bash
tar xzf Apocalypse-linux-x86_64.tar.gz && cd Apocalypse-linux-x86_64/ && ./run.sh
```

**Windows**: unzip it (Explorer is enough) and double-click `Apocalypse.exe`
(or `run.bat`).

**macOS** (an unsigned download gets stopped by Gatekeeper — drop the
quarantine attribute first):

```bash
unzip Apocalypse-macos-arm64.zip     # Intel: use -x86_64 instead
cd Apocalypse-macos-arm64/
xattr -dr com.apple.quarantine .
./Apocalypse
```

Requirements: 64-bit Linux with a graphical session (Debian 12 / Ubuntu 22.04 /
Fedora 36 / Arch and newer all run it — the bundle is built against glibc 2.35);
Windows 10/11; macOS 13+. Saves are written to `saves/` next to the extracted
bundle. The bundle ships a bilingual `README.txt`.

## Quick start

```bash
cmake -S . -B build
cmake --build build -j"$(nproc)"
cd build && ./Apocalypse
```

One command builds and runs every gate:

```bash
tools/check.sh
```

## Dependencies

| Dependency | Version | Notes |
|---|---|---|
| CMake | ≥ 3.20 | |
| C++ compiler | C++20 | GCC / Clang; the project is kept warning-free under `-Wall -Wextra -Wpedantic` |
| **SFML** | **3.x** | Must be 3, not 2.x; needs both the Graphics and Audio components |
| Python 3 | optional | Only the `font` / `lint` / `art` gates need it; without it they SKIP |
| `uv` | optional | With it, the Python dependencies above are fetched automatically (fontTools / ruff / Pillow) |

Ways to get SFML 3 (pick one):

```bash
# distro package (Arch's sfml is already 3.x)
sudo pacman -S sfml

# or the official prebuilt package (note: its audio lib is bound to a specific
# soname and will fail to link if it disagrees with the system's FLAC)
curl -LO https://github.com/SFML/SFML/releases/download/3.1.0/SFML-3.1.0-linux-gcc-64-bit.tar.gz
tar xzf SFML-3.1.0-linux-gcc-64-bit.tar.gz
cmake -S . -B build -DCMAKE_PREFIX_PATH="$PWD/SFML-3.1.0"

# or build from source (what CI does — the least likely to hit a soname trap)
cmake -S <sfml-src> -B sfml-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$PWD/.sfml" -DBUILD_SHARED_LIBS=ON && \
  cmake --build sfml-build -j"$(nproc)" && cmake --install sfml-build
cmake -S . -B build -DCMAKE_PREFIX_PATH="$PWD/.sfml"
```

## Shipping it to someone else (the portable build)

Building locally means installing SFML 3 plus a pile of graphics/audio
libraries — **players should not have to install any of that**. The release
bundle packs every dependency into the archive: unpack and play. **The bundles
on GitHub Releases are produced by CI** (pushing a `v*` tag triggers
`release.yml`: the 12 gates → Linux builds inside an ubuntu:22.04 container,
Windows/macOS build on their own runners, all three package their bundle and
**run it in place** to verify it → four assets are attached to the Release →
then they are fetched back from `releases/latest/download/` and re-verified).
To reproduce the Linux bundle locally:

```bash
tools/in_old_image.sh ubuntu:22.04 tools/build_release.sh dist
# → dist/Apocalypse-<version>-linux-x86_64.tar.gz  (~7 MB)
```

The Release uploads a **stable name**, `Apocalypse-linux-x86_64.tar.gz` (no
version in it): the README's download link is
`releases/latest/download/<asset>`, and a versioned name would turn that link
into a lie the moment the next tag ships. The version still appears on the
first line of the bundle's own `README.txt`.

What the other person gets (Linux):

```bash
tar xzf Apocalypse-*.tar.gz && cd Apocalypse-*/ && ./run.sh
```

The layout differs per platform:

- **Linux**: `Apocalypse` (the binary), `lib/` (bundled runtime libs — SFML ×4
  plus freetype + harfbuzz + ogg/vorbis/FLAC + libpng + libstdc++ etc.),
  `fonts/`, `models/`, `sounds/`, `shaders/`, `run.sh`, `README.txt`;
- **Windows**: the DLLs are **flat** beside `Apocalypse.exe` (the loader looks
  in the application directory first, so no PATH setup — double-click and play),
  `run.bat`, the asset directories, `README.txt`;
- **macOS**: the dylibs go into `lib/`, the executable's `LC_RPATH` is rewritten
  to `@executable_path/lib` and it is re-signed (Ad-hoc), so
  `./Apocalypse` just runs.

**Why build in a container instead of on your own machine?** The linker records
dependencies against the **host** libc's default symbol versions: a binary built
on Arch (glibc 2.44) demands `GLIBC_2.43`, and on Debian 12 (glibc 2.36) it dies
with `version 'GLIBC_2.43' not found` — before a single dependency even loads, so
a complete bundle would not save it. Hence the recipe is pinned to
**Ubuntu 22.04 / glibc 2.35** (runs on Debian 12+, Ubuntu 22.04+, Fedora 36+,
Arch), the same trick manylinux uses for Python wheels. Incidentally, no distro
repo carries SFML 3 (Debian 13 has only 2.6.2), so SFML is also built from
source in that container.

**Why is the font only 0.3 MB?** The repo's
`fonts/NotoSansCJKsc-Regular.otf` is a 15.7 MB full-coverage font; **at packaging
time** it is subsetted down to the UI character set that
`tools/check_font_coverage.py` scans out (plus a safety margin for punctuation /
digits / full-width symbols). The repo itself is never subsetted —
`fonts/README.md` records the time an aggressive in-repo subset silently broke
whenever new copy was added, and now a glyph-coverage gate watches over it:
subsetting happens only on the release surface, and every glyph is re-verified
right after. `NotoSansCJKsc-Bold.otf` (16 MB) is loaded by nothing in the repo
and never ships.

**The packaging script gets bug-checked too**: it once copied by the
dereferenced `Path.resolve()` filename (`libsfml-graphics.so.3.1.0`) while the
loader looks up by SONAME (`.so.3.1`), so the bundle "worked" on the build
machine (the system libs took over) and was dead on arrival on a player's
machine. `release.yml` therefore runs the produced tarball **inside a container
with no SFML installed**: with no display it must reach `Cannot open a window`
(proving every .so resolved out of `lib/`), and under Xvfb it must print
`uiFontOk=1` (proving the subsetted font and the art actually loaded).

## Running it, and crispness

The default window is 800×800. **800×800 is a logical coordinate system, not a
resolution** — for a crisper picture, use a larger framebuffer (the logical
view, the HUD layout and the collision boxes all stay put):

```bash
cd build
./Apocalypse                          # default 800×800 (byte-identical to the existing screenshot baselines)
APOC_WIN_SCALE=2  ./Apocalypse         # 1600×1600, noticeably sharper fonts/icons
APOC_FULLSCREEN=1 ./Apocalypse         # fill the desktop, the 800² view centred with letterboxing
APOC_TEXT_DENSITY=2 ./Apocalypse       # pin the glyph raster density by hand (defaults to tracking the window ratio)
```

**Win condition**: survive to **day 30** and the run ends normally with an
ending screen. **Any key** then starts a new game, ESC returns to the main menu.
The day counter sits in the HUD's top-left corner (`Day N / 30`, reverting to a
plain `Day 30` once the target is reached). One full day/night cycle is
**8 minutes** (5 minutes of day, 3 of night), so 30 days is a **4-hour** run —
long enough to walk every district and complete every crafting line, short
enough that somebody actually finishes it.

**Hunger and thirst**: both are "spend by acting → refill by eating/drinking"
gauges; they never tick down on their own. Sprinting spends both at once (0.1
fatigue per metre; every 4 accumulated points first drain hidden satiety, then
one pip), so you cannot sprint at hunger ≤6 and healing needs hunger ≥18.
**Empty thirst also costs HP** — 1 HP every 4 seconds, floored at 1 HP, and
like starving it never kills you outright; water is therefore not decoration,
so glance at that blue bar before a long trip.

**Chests**: the world's loot lives in **wooden chests** (only enemy drops still
stay on the ground). Walk up and press **E** to **take everything in one key**
— what fits goes straight into your bag, what does not stays in the chest (it
never vanishes), and a toast reports `took N pieces`; an empty chest says so as
usual. If you would rather pick yourself, set the chest looting option to **open
the panel**: that is the Minecraft-style **container screen**, **chest's 36
slots on top, your own 36 below**, moved piece by piece. Both modes are
triggered by the same E key and split by that setting.

**Night drops**: daytime zombie kills drop exactly what they always did (3/4
chance, bread / water / canned food). **After dark every corpse drops, and it
drops one of the crafting materials** (cloth / planks / metal parts / alcohol /
herbs — precisely the five all recipes consume). **The corpse's body type picks
which column it drops from**: wanderers keep the original five-way choice;
runners carry only light gear (cloth / herbs / alcohol), brutes drag only heavy
stock (metal parts / planks / alcohol). So the loop is: **loot by day to stay
fed, fight at night to stock up on bandage, torch and spear materials**, and
picking which body type to fight is picking which material you want. A given
zombie's drops are decided by its id, one column by day and one by night, and
repeated kills do not change them.

**Three infected types**: the rooms no longer hold a single kind of zombie. The
body type is derived from the enemy **id** (as deterministic as the drops,
unchanged by loading, no new save field), and the three types need different
handling:

- **Wanderer** (green, the baseline): 150 px/s, 20 HP, three bare-handed hits
- **Runner** (pale yellow, ~22%): speed ×1.15, HP ×0.7 (14 HP, two bare-handed
  hits) — it can bite you in daylight and is harder to shake at night, but the
  world caps pursuit speed so sprinting always escapes; stride cadence ×1.45,
  knockback ×1.25, light enough to be shoved
- **Brute** (rust, 1.15× size, ~10%): speed ×0.8, HP ×2.2 (44 HP), bite damage
  ×1.5 — slow, but standing trades with it are expensive; stride cadence ×0.75,
  knockback only ×0.45, so if you cannot push it, walk around it

Body type changes more than numbers: **gait** only sets the pacing of the walk
animation (runners stride fast, brudes lumber) and never changes actual pursuit
speed; **weight** decides how far one hit shoves it, elites being the heaviest
(×0.30). Both derive from the id and neither is saved, so a loaded corpse keeps
the same gait and weight.

**Bleeding**: brute and elite bites leave a **lingering wound** — **1 stack**
from a brute, **2** from an elite, capped at **3**. Each stack deals **1 HP**
every **8 seconds**, and like starving and dehydration it **stops at 1 HP**, so
the wound itself can never kill you; but it cancels natural regeneration and
leaves you in the "one more bite and I die" position. The HUD keeps showing
`bleed ×N` next to the health bar until it is treated. **Bandages /
disinfectant / medkits** stop the bleed as a side effect of being used — even
at full health, if you have a wound the item is still consumed and still works;
**salve only heals and does not stop bleeding**, the herbal line's cheap option
saves the bar but not the wound. With no dressings left, the clinic's triage
bed is the only way to stop it.

The horde's ordinary zombies mix by the same table; elites keep their own 1.4×
dark-red form, which always takes priority over the body-type table.

**Midnight horde**: at the midnight that opens **day 10 / 20** (the darkest
moment of the day; day 30 is the victory, not another horde night), the room
**you are standing in** fills with a ring of zombies and **one elite** — 1.4×
size, dark red, 6× the HP of an ordinary zombie. It does not wait for you to
walk in: the whole pack spawns already chasing. The previous dusk (20:30) warns
you with a special "horde tonight" message, so you get two choices:

- **Hide**: stay in a **safe zone** or **any building interior** at midnight and
  the horde refuses to spawn, posting one notice instead — safe zones and
  interiors are the only answer to this, not decoration
- **Fight**: the elite always drops **2 crafting materials + 1 medkit** (medkits
  only show up in the tail 10% of the ordinary world loot table, and safe zones
  swap them for water; the clinic's signature chest is another steady source),
  and the scale scales with the day (4 zombies on day 10, 6 + the elite on day
  20). This is the best supply run of the whole 30 days, and the easiest night
  to die on

Horde generation is deterministic: the same horde night, the same room and the
same stance always produce the same fight (the zombie ring depends only on day
and room, and the elite always appears on your far side); the elite's identity
is encoded in the top bit of the enemy id, so **the save format needs no
upgrade** and a wounded elite is still an elite after a load. The HUD's day
counter turns orange-red on the eve of a horde and reads `HORDE` — the warning
starts at 00:00 that day, giving you a full daylight hours to decide between
looting and finding a place to sit the night out.

**Ambience**: there is always an **ambient bed** under the game, and it follows
the day/night clock — wind and birds by day, a low hum and insects once night
falls (past the halfway point of the same ramp that darkens the screen). The
switch is driven every frame from `darkness()` by the HUD timer, so no time
route (including sleeping through the night with `R`) can miss it. It is the
"sound of the world", not music: kept low enough that it never drowns out
footsteps / swings / hits. `M` mutes it along with everything else, and
returning to the menu stops it too (the title screen has no world); the
**ambience volume** slider in settings adjusts it separately, and moving it
re-volumes the bed **already playing** on the spot, without waiting for the
next switch. Both beds are 6-second seamless loops, deterministically generated
by `tools/generate_sfx.py`.

**Sleep till dawn (R)**: at night, stand in a **safe zone** (haven center /
abandoned farm / neon night market / Last Sanctuary) and press **R** to jump the rest
of the night straight to 06:00. It is the pacing valve of a long run — 30 days
does not have to be survived night by night. But it is **not a free skip**:

- **House and clinic interiors count as beds**: duck into either building type
  in any district (hazard districts included) and you can press R at night —
  that is their second use besides loot
- Hunger and thirst must both be **≥7** to sleep (the same threshold as
  sprinting); otherwise you just get a refusal notice and neither clock nor HP
  moves
- Every skipped game hour **drains both gauges** (2 points each, satiety first)
  and **forfeits that night's material drops** — crafting materials only come
  off corpses
- A night's sleep only **slowly heals** (1 HP per game hour), capped at your
  max HP; it is not a medkit
- Only at night, and only "outdoors in a safe zone" or "indoors in a house /
  clinic"; pressing R in daylight or inside a shop / warehouse / workshop /
  chapel does nothing, and the HUD only shows `press R to sleep till dawn` when
  those conditions hold
- Time still goes through the single `updateClock()` entry point: crossing
  midnight still adds the day, and sleeping past day 30's midnight still
  triggers the victory

**Torches have a price**: the light pool is the only "seeing" information there
is, and it now makes **every moving zombie faster at night** (both pursuit and
wandering, `TORCH_NIGHT_SPEED_MULT` ×1.10, stacking at midnight, 0 at dusk and
always 1 by day). To shake a chaser, put it out (switch to another hotbar slot,
or let it burn out); even in the worst case (maxed hazard bonus + lit + midnight)
you are still slower than a sprint, so there is no unwinnable chase. **A torch
does not wake zombies from afar** — the only wake rule is "entered a room" (an
invariant the self-tests pin), and light cannot break it.

- **Left click**: nothing in hand → pick up the whole stack; something in hand →
  drop / merge (up to 64) / swap places
- **Right click**: nothing in hand → take **half** (rounded up); something in
  hand → place **one**
- The stack in hand **follows the mouse** and can travel freely between the
  chest and the bag
- **Quick double-click** the same slot (two left clicks within 0.4 s) = **gather
  the item's scattered stacks** into your hand up to a full 64 (collected from
  the chest and bag sides together); weapons never take part (durability belongs
  to the individual instance), and a burnt-out torch does not get "refurbished"
  this way
- Clicking empty panel space = **drop what is in your hand on the ground**
  (it becomes a pickup)
- Weapons never merge (durability is per instance) and a swap keeps durability
  exactly as it was
- Emptying a chest does **not** auto-close it (you may be about to put something
  back in); **Esc** closes it, and anything in your hand is returned or dropped
  on the ground — it never disappears

**Buildings**: houses you can walk into are scattered over the empty lots (about
one every 4 rooms, spawn room excepted). Walk up and press **E to enter**; inside
is **a full-screen map of its own**: outer walls + **that prototype's own interior
dividers** (each prototype has **3** layouts, chosen per room) + **2 to 4**
searchable chests, with the exit at the doorway along the bottom edge.

Buildings come in **6 prototypes**, differing in exterior, interior structure,
floor colour and the "signature loot" of their first chest:

- **House**: pitched roof + chimney, L-shaped divider; the signature chest always
  yields **bread + water**
- **Grocery**: flat roof + striped awning, two shelving rows + a back room; the
  signature chest always yields **cloth + bread**
- **Clinic**: flat roof + a red cross, three consulting rooms + counter + triage
  bed; the signature chest always yields **medkit + bandage**
- **Warehouse**: low corrugated roof + roller door, a maze of wooden crates; the
  signature chest always yields **planks + cloth**
- **Workshop**: sawtooth roof + vent ducts, a central workbench + side shelves;
  the signature chest always yields **metal parts + planks**
- **Chapel**: steeple + bell tower, altar + pews + a centre aisle; the signature
  chest always yields **bandages + herbs**

Besides the signature chest, ordinary chests draw on a per-prototype loot table
(house = general, grocery = mall, **clinic/chapel = shelter**, warehouse/workshop
= industrial), so *where you loot* is itself a decision. **The shelter table is
also the only source of books** (the librarian's trade needs them, see above), so
"loot the safe zone" is an errand as much as a supply run. Prototype distribution
follows the district type too: industrial districts hold more warehouses and
workshops, commercial districts more groceries, safe zones more clinics and
chapels, the outskirts more houses / warehouses / chapels.

A prototype decides the **style**; each prototype additionally has **3 interior
layouts** (chosen by a room hash, never saved), so three clinics with the same
name may be one with side-by-side consulting rooms, one with curtained beds and
one with a left consulting room and an open ward.

The same prototype also has **4 states**, legible from outside the door and named
in the enter notice:

- **Stocked**: doors and windows nailed shut with fresh planks, exterior still
  bright, **4** chests, and the signature chest holds one extra piece — the
  rarest target
- **Intact**: windows whole, **3–4** chests — the highest-priority target
- **Ransacked**: windows boarded, only **2–3** chests left
- **Burnt**: charred exterior, black window openings, only the signature chest
  and **1** ordinary chest left

The state only changes *how much is left*, not *what this place is*: the
signature chest is always there, and the dividers, exits and collision are
completely unchanged. Hazard districts burn more often and never stock up; safe
districts are more often intact or stocked.

**The workshop's workbench**: every workshop interior, in all three layouts, has
a metal work plate in front of the bench. Stand at it and press **E** to consume
**1 metal part** and repair the **currently selected hotbar weapon** to full
durability (club / iron pipe / knife / spear all work). Torch fuel, food and
materials cannot be repaired — which makes metal parts both a crafting material
and the repair fee that buys a good weapon one more life. With no damaged
weapon, no parts, or a non-weapon selected, E only prints the matching notice
and cannot consume the wrong thing.

**The grocery counter**: every unburnt grocery has an unmanned counter inside;
stand at it and press **E** to barter. The counter takes **exactly one material**
and gives **exactly one consumable**, and the trade executes atomically inside
your inventory — with too little material or no room in the bag, nothing is
deducted:

- **Cloth ×4 → bandage**, **metal parts ×4 → medkit**, **herbs ×3 →
  disinfectant**, **planks ×4 → canned food**
- The offer is derived from the building itself (position + layout), so
  different shops take different things and loading does not change them
- **State sets the price**: a stocked shop takes 1 less, an intact shop charges
  list, a ransacked shop takes 1 more; **a burnt shop has no counter**
- It is a **conversion**, not creation: the counter is never stocked or restocked,
  has no save field, and trading repeatedly only swaps your materials around

**The warehouse's breakdown bench**: every warehouse (any state, burnt included)
has one. Select a weapon in the hotbar, stand at the bench and press **E** and
the weapon is dismantled for **one** matching framing material:

- **Metal weapons** (iron pipe, knife) → **1 metal part**
- **Wooden weapons** (club, spear) → **1 plank**
- Consumables, materials and torches cannot be dismantled; E only prints a notice
- **Durability does not affect the yield**: early or late you get 1; but a weapon
  used to destruction leaves nothing — the bench is damage control for a weapon
  about to die, not a material printer
- Recycling is always a **net loss** (most finished weapons cost more than 1
  material to build), which is exactly why it cannot break the economy

**The chapel's vigil**: the chapel's stone altar is the only place that converts
**hunger and thirst directly into health**. Stand before it and press **E**:

- **Daytime**: −8 hunger / −8 thirst → **+5 health**
- **After dark**: −6 hunger / −6 thirst → **+8 health** — a candlelit vigil is
  cheaper and stronger, so when you come is a choice
- It only applies when your **missing health ≥ the heal**: too lightly wounded
  and it is refused, and **nothing is deducted**, so the offering is never wasted
- Too hungry or too thirsty is also refused; refusal always happens before any
  deduction
- Consumes no items and writes no save field; the cost is the two bars that
  sprinting and natural recovery both need, and after a vigil you will run worse

**The clinic's triage bed**: every clinic interior (all three layouts) has a
red-cross triage bed — the clinic's second verb, and the only way to stop a
bleeding wound when you have no dressings. Stand at the bed and press **E**:

- Pay **4 hunger + 4 thirst** for **wound closed + 2 health**
- Only taken when you actually have a wound; not bleeding, too hungry or too
  thirsty prints a notice and **deducts nothing**
- Like the vigil, it checks before it charges: refusal is atomic, so there is no
  "hunger spent and the wound did not close"
- Consumes no items and adds no save field (only the wound itself is saved)

- The building itself is a **solid**: like a chest it cannot be walked through;
  collision only blocks *going in*, and if you are already inside you can walk
  out normally
- Interiors hold **no zombies and no NPCs** — entering is safe, so focus on looting
- The exit is the doorway along the bottom edge; standing on it shows `press E to leave`
- **Loot state is remembered**: a building whose chests are emptied does not
  regrow loot the next time you walk in
- **The save records two things**: *which buildings were emptied* + **what is
  still inside a half-looted one** (the save version rose to **v21** with the new
  `bint`/`bch`/`bchest`/`bs` sections; **v22** only raised the value gate to
  book = 22, books walking around as ground/chest items). Houses and their
  interiors regenerate from the same seed as always, so every run's map is
  identical — but **loot halfway, save, quit, load, and the loot is exactly where
  you left it, not regrown** (v20 and earlier saves stored only the list, so a
  half-looted house loaded back full: old saves are filled in once under the
  rules of their day, and from the next save on they stay faithful)
- Saving indoors records you **outside the doorway**, so you load standing in
  front of the house (indoor coordinates are not part of the world map)

**Combat feel**: a hit briefly freezes the screen (35 ms for a normal hit, 75 ms
for a kill), nudges the camera and knocks the zombie back about 14 px; being
bitten shakes the camera harder, and a horde spawn lands one long shake. All of
this is presentation — it never changes damage, reach, cooldowns or random rolls
— and knockback is blocked by walls and room bounds like everything else.

**Bear trap (a one-shot control tool)**: craft one from **metal parts ×2 +
planks ×1**. Holding it outdoors and pressing **E** lays it at your feet, where it
arms immediately. The first infected to step on it is caught:

- Costs **18 HP** (a 14 HP runner drops outright, a 20 HP brute is left on 2 HP —
  not a free instant kill)
- Unconscious for **2.5 seconds**: during it they do not chase, bite or move, so
  you can finish them off or walk away
- The trap is **one-shot and not returned**: it disappears when it fires, and
  walking over it will not put it back in your bag

It only works **outdoors**: pressing E inside is refused and **costs nothing**.
The trap counts as an ordinary item on the ground (saved along with it), so it is
neither picked up nor accidentally cleaned away.

**Campfire (the second placeable: light you do not carry)**: craft one from
**planks ×1 + cloth ×1**. Holding it outdoors and pressing **E** lights it at
your feet. Unlike the bear trap it is not a weapon — what it buys is a **lamp**:

- Standing **beside a lit campfire (within 120 px)** raises your light pool
  straight to the **torch-level night radius**, and you **need not be holding a
  torch**
- Crucially, it **does not mark you**. The fire is on the ground, not in your
  hand — so `lit` (the marker that makes infected 10% faster at night) follows
  only a **held** torch. A campfire gives you the lamp without the torch's price
- **Fuel is a two-way economy**: the campfire only burns fuel **after the dusk
  line** (free by day, same `burnGate` as the torch), 1 point every **0.5
  seconds**, **whether or not you stand beside it**, for **480 points ≈ 240
  seconds of night**
- **One-shot, unrecoverable, outdoors only**: when the fuel runs out the campfire
  **vanishes** from the ground (a full-fuel save row is the only legal row, so
  "burned out" means "gone"), it cannot be picked back up, and pressing E inside
  is refused and costs nothing
- It **competes for the same planks** as bear traps and iron pipes: carrying one
  out means one less of something else

The campfire saves like any ordinary ground item (`gitem` rows), and the save
version rose to **v18** (value gate only: v≤17 saves may not contain a type-19
campfire).

**Molotov (the third outdoor tool: offense)**: craft one from **alcohol ×1 +
cloth ×1** — the **same raw materials as a bandage**, that same bottle of
alcohol, this time burned instead of wrapped. Holding it outdoors and pressing
**E** throws it **130 px in the direction you face**, where it shatters into a
**burning patch**:

- **The drawn circle is the burning circle**: a **60 px** fire ring in which
  everything — infected **and you** — takes **8 damage per second** (a 20 HP
  wanderer falls after 2.5 s standing in it)
- **The landing spot searches backwards for open ground**: if 130 px away is a
  wall, the world edge or a building, the bottle **retreats step by step to the
  nearest legal landing point** before impact (as close as 100 px, still keeping
  the ring out of reach of yourself); **fully blocked means the throw is refused
  and nothing is spent** — hugging a wall means you genuinely cannot throw
- **A two-way economy**: the molotov is **spent on release** (unrecoverable,
  cannot be thrown again), the fire **burns day and night** (no dusk gate like
  the campfire — fire is fire), 1 fuel point every **0.5 seconds**, **21 points
  ≈ 10.5 seconds** in total, after which the ring **vanishes** from the ground
- **Standing in your own fire burns you too**: no invincibility frames, and safe
  zones grant no exemption — fire is not a zombie
- **One-shot, un-pickable, outdoors only**: a burning ring is ground scenery;
  walking onto it does not suck it into your bag, and pressing E inside is
  refused and costs nothing
- It **competes for the same cloth and alcohol** as bear traps and campfires:
  bandages, molotovs and campfires share one raw-material pool, so one extra
  bottle is one fewer dressing

The molotov's ring saves like any ordinary ground item (`gitem` rows, `dur` is
the remaining fuel), and the save version rose to **v19** (value gate plus the
fuel special case: v≤18 saves may not contain a type-20 molotov; type-20 ground
rows must carry 1..21 fuel).

**Fire-fearing infected (the ring changes AI, not just HP)**: once a molotov
lands the ring is not merely a damage zone — it **changes how infected walk**:

- **Light bodies go around**: **wanderers and runners** refuse to step into a
  burning ring. A step that would *newly enter* it is rejected; a pursuer **switches
  to the perpendicular axis** and takes the side **farther from the fire's centre**
  (the shortest detour, decided per frame by geometry — following your position
  would pick a side and oscillate at the fire's edge forever, never getting
  around), so it **comes round the far side** of the ring and keeps chasing; with
  both sides blocked it **stands still**. Wanderers simply **stay put** and wait
  for their direction dice to re-roll (0.6–2.6 s)
- **Heavy bodies walk through**: **brutes and elites** do not fear fire at all —
  they **cross the ring in a straight line**, taking damage as they go. That is
  the molotov's tension: **the one you most want to stop is the one you cannot**
- **Whoever is inside always gets out**: the check only blocks *new entry*. A
  body already standing in the fire **moves freely** (out, deeper, straight
  across) — fire **never traps its victims** (the same rule as the player-body
  gate: moving backwards is always allowed)
- **Drawn circle = burning circle = dodged circle**: damage, avoidance and
  rendering all read the **same pair**, `firePatchCircle` / `boxTouchesCircle`,
  so the radius you see (including the fill and stroke that fade with the fuel)
  is the radius that burns you and the radius the infected avoid — the three
  cannot disagree
- **Only live fire counts**: a ring whose fuel is exhausted leaves the ground and
  naturally stops blocking

The ring still saves as a ground item, **with no new save field** (fire-fearing
is derived from the infected's id, the same trick as body type and the elite bit:
it never enters an `Enemy` field and comes back automatically on load).

**Rattle can (the diversion)**: crafted from metal parts ×1 + cloth ×1 and
thrown outdoors **pressing E facing your direction** — it **does not land**: the
can **rings for 5 seconds** at its landing point (up to 240 px, as near as 120 px,
reusing the molotov's "search backwards for a landing point" all the way), pulling
the infected **currently chasing you** in that room over to it. The fourth leg of
the outdoor kit: the trap handles control, the campfire handles light, the molotov
handles offense and the rattle handles **diversion** — it deals no damage at all;
what it buys is **one safe passage**.

- **Who gets diverted**: only **alert bodies in the room you are in** — the alert
  rule is still **triggered only by changing rooms**, so a quiet room cannot be
  pre-cleared with a rattle (`nothing to divert` is refused outright, costing no
  item)
- **Heavy ones are immune**: **brutes and elites** do not fall for it (the same
  `enemyIsHeavyBody` split as fire-fear), so with only heavies left the throw is
  refused — `the heavy ones don't fall for it`, again costing no item. The write
  side still stamps the whole room, and the read side then consults
  `enemyFallsForRattle`, so the immunity **does not depend on a single writer**
  and both sides are pinned by tests
- **While diverted**: the pursuit target switches from **you** to the **noise
  point**, and they walk **to the point and stop** (12 px arrival radius, so the
  sign of the offset cannot make them jitter frame to frame); **contact damage is
  refused** (things staring at noise do not bite); the countdown ticks down
  **before** the movement decision and resumes chasing you **the frame** it hits
  0; fire-fearing bodies still walk around the ring to reach the noise point
- **Pulse rings**: the landing point draws two pale blue sonar rings, **read
  straight back from the currently diverted enemies** (`divertX/divertY/divertTimer`),
  their opacity fading with the timer — what you see is exactly that it is still
  ringing
- **Zero save fields**: the rattle effect only touches the enemy's **runtime
  fields** (the same policy as `stunTimer`, never serialized), spent the instant
  it lands and leaving **nothing** on the ground; the save version therefore rose
  to **v20** — the only change being the `maxTypeFor` value gate: v≤19 saves may
  not contain type 21 (a rattle row could never appear in an honest save anyway,
  and v19's own newest type, the 20 molotov, still loads as before)

**Chests and NPCs are solids, you cannot walk through them**: walking up is
blocked (edging along is fine). Collision only blocks *going in* — if a load has
already put you inside, you can walk straight out and will not be stuck.

**Backpack**: 9 hotbar slots + **27 bag slots** (36 in total). Press **0** to open
it; it uses the **same drag operations** as a chest: left click takes or places a
whole stack, right click takes half or places one, and the stack in hand follows
the mouse; a **quick double-click** on the same slot also gathers an item's
scattered stacks into your hand (same as in a chest). **Only items in the hotbar
(the last row) can be used or swung** — a weapon in the bag has to be swapped
into the hotbar first, and that is deliberate.

**Mouse**: almost every UI is "hover to highlight, click to act", **with no
keyboard cursor** — the main menu, the pause menu, the container screen, the bag,
the crafting panel, the save browser and the confirm dialog all work that way.
**The settings screen is the only exception**: it is a *select a row* surface,
so the arrow keys + Enter can drive the whole thing (see below).

**Settings**: both the main menu and the pause menu carry a **Settings** row
(row 6 of the main menu, row 6 of the pause list — both open the same panel).
Seven rows, **every change takes effect and hits disk immediately**, no OK button:

- **Three volume faders**: master / sfx / ambience — the master is a **master
  gate multiplied over the other two**, the sfx fader multiplies every `play()`
  and the ambience fader multiplies the bed currently playing (moving it changes
  the sound on the spot, without waiting for the next switch)
- **Language**: 中 / EN, the same field and the same write as the menu's Language row
- **Screen shake**: with it off, `addShake` refuses outright and the whole
  hit/explosion camera shake disappears (one gate, not a per-site edit)
- **Walk-over pickup**: when on, ground items are picked up as you walk over
  them, inside the **same 8-frame swallow window** your E press captures (so the
  two methods cannot steal each other's input)
- **Chest looting**: defaults to **take everything in one key** (E takes all that
  fits); switch to **open the panel** for the piece-by-piece container screen

Both input paths work: **mouse** — click anywhere on a row to flip it, click a
fader to set its value by position, click the empty space outside every row to
close; **keyboard** — ↑↓ move the cursor (with wrap), ←→ step by ±5 (toggles
flip), Enter / Space behave like ←→, Esc closes, and `M` still mutes from this
panel. Every change goes through the one `commitOptions()` and lands in the
**`options.txt` next to the executable** (`build/options.txt`), **read at
startup** — settings survive a restart; a new game, a load or returning to the
menu never touches it (settings belong to the player, not to one run).

**Controls**: both the main menu and the pause menu carry a **Controls** row —
a full page of key references (movement/combat, items/backpack, world
interaction, mouse drag rules), printed by F1 only in a debug run. **Any key or
click** closes it; it cannot get stuck.

**World map (Tab)**: press **Tab** for the whole map — 25×25 rooms and all 25
districts at a glance. Every cell uses **the same palette as the world floor**
(`districtFloorColor`, so the map cannot disagree with the ground under your
feet); **safe zones** (green ring) and **hazard zones** (red ring) are drawn on
the 5×5 district blocks, with small dots for buildings — **bright white = still
worth entering** (never visited, or visited but still holding loot), **dark grey
= already emptied** (the same `cleared` flag as the opened chests in the room and
the list in the save, so the three surfaces cannot disagree), and the legend
permanently lists `Spent` at the end (that same dark grey) to name it, so you can
skip emptied houses at a glance instead of re-checking door by door; **the amber
square is today's airdrop crate** — but only crates **still worth visiting** are
drawn: an emptied airdrop makes its square (and the red ring around it) vanish
from the map at once, reading the **same predicate** as the compass chip at the
top right, so no surface can point you at a dead end; **while the crate's guards
are alive, a red ring wraps the square**, and the legend permanently lists
`Guards` (that same red ring) to name it; the gold cross is your room, and below
the map the current district name and tag update live (the legend is a glossary
of seven fixed entries that never grow or shrink with state, the last being
`Spent`). Read-only, freezes the run (same contract as the crafting panel, so you
cannot be bitten while reading the map), **closed by any key or click**. The
Controls page's `world · interaction` section lists this entry too — matching
every branch one to one, never printing a hard-coded key.

**Daily airdrop**: at **06:00** of every game day a supply crate is dropped
somewhere in the world, holding **bread ×2 + water ×2 + medkit ×1** plus **one
bonus decided by that day's hash** (molotov / rattle can / metal parts ×2 / cloth
×2 — **never a weapon**). It gives the loot→craft loop a **destination**: the
crate is far from where you are, getting there and back eats daylight and still
means travelling at night, so the trip is never free.

- **Its lifetime is 06:00 → 06:00**: the crate belongs to *the day the clock
  shows* — when midnight adds the day it is still **yesterday's** crate (still
  findable if you go out at night), and only at **dawn** is it swapped for the
  new day's (the old one disappears, the new one lands). Sleeping across a day
  goes through the same clock, so waking up changes the crate too
- **Find it on the Tab map**: the amber square is the crate's room, labelled
  `Airdrop` in the legend; **the red ring outside the square = a guard still
  standing there**, and killing the last one removes the ring; **an emptied crate
  removes both square and ring from the map** — map and compass chip read the
  same *is it still worth it* predicate, so neither keeps pointing at an emptied
  destination
- **Plan routes by dot brightness**: building dots are **bright white = loot still
  unclaimed** (never visited, or the chests are not emptied), **dark grey =
  emptied**; emptied and never-visited houses are instantly distinguishable, so
  you can skip grey dots while scanning instead of re-checking door by door. The
  test is the same `cleared` flag recorded by the opened chests and the save's
  list — **the map dims the instant a building is emptied** (the same *only show
  what is usable* rule as the airdrop square vanishing), and it loads back dim
  too, so one building never has three surfaces with three stories
- **Watch the compass chip at the top right while walking**: an amber chip lives
  permanently in the HUD's top-right corner — **its arrow points at today's
  crate** (0° = north = up on screen, clockwise), followed by the **distance**
  (`Airdrop · 7 rooms away`, becoming `same room` once you are in it). **While a
  guard is still alive the chip alarms on its own**: its border turns from amber
  to **red** and the guard count is appended (`Airdrop · 7 rooms away · 2 guards`,
  `· 1 guard` when one remains), **and the frame the last one falls both the
  border and the suffix revert**. **It keeps guiding from inside a building**
  (computed from the spot you stand outside the door, matching the map);
  **an emptied crate makes the chip and the map's amber square disappear
  together** — it never points at a destination with no payoff (the same rule as
  `press R to sleep till dawn`: the UI only shows what is usable), both surfaces
  sharing one freshly computed predicate per frame, so one cannot vanish while
  the other stays. The chip's bearing, distance and guard count are **derived
  state computed every frame from you + the crate position + the guards**, never
  saved and never occupying a field, so a load cannot disagree; its colour matches
  the map's amber square exactly — the same marker following you around
- **No refill**: a looted crate stays empty; **loading or re-syncing the same day
  will not bring it back** — the crate is an ordinary wooden crate riding the
  existing save format, with no new save field
- **Its position is proven**: the crate always lands in the room's **top-right
  corner** (local coordinates 752, 40), a spot outside every generator's
  footprint (building right edge 724, chests/survivors ≤726, lowest top 76,
  walkable right edge 784), so it **never overlaps and is always reachable**, and
  generated loot chests **can never land on the airdrop spot** — which makes the
  position a unique identifier
- **It is guarded**: when the crate lands in a **non-safe zone**, **2 Brutes**
  stand beside it — **alert from birth**, tanky, immune to rattle cans and unafraid
  of fire, so this trip needs a real weapon rather than a free grab (the safe
  zone's first 7 days are free; that is what "haven center" means). The guards
  **appear only when you step into the crate's room** (the same *waking on entry*
  rule as every other zombie — they will not fight your battle in a room you are
  not looking at), and entering posts `airdrop guarded — brutes on the crate`;
  their positions come from that day's hash, so **the same spawn every day of the
  run**, killed guards leave corpses with the same id and **will not respawn that
  day**, and none are sent once the crate is emptied (no fight with no payoff).
  They have no special rules at all: locked doors, room-entry release and drops
  all follow the ordinary corpse's existing rules, with no new save field. **"This
  crate is guarded" is visible on both surfaces**: the Tab map wraps the amber
  square in a red ring and the compass chip turns red with the guard count in its
  text — **that number is computed once per frame and fed to both**, so compass
  and map can never disagree about it; killing a guard drops the ring and the
  suffix immediately. All **derived state**, zero save fields
- **It announces once at dawn**: `airdrop landed — Tab for the map`, held for
  3 seconds; never repeated the same day, never posted on a fresh start or a load
  (that is not something you just witnessed), and never on the ending run (the
  victory card speaks for itself)

**Keyboard** (matching the HUD's bottom hints): **WASD / arrows** move, **Ctrl**
sprints (unavailable at hunger ≤6), **space** swings, `E` picks up / uses /
interacts (with walk-over pickup on, walking over a ground item needs no key),
`C` crafts, `Tab` opens the world map, `0` the backpack, `1..9` the hotbar, `R`
sleeps till dawn at night in a safe zone, `Esc` goes back, `M` mutes; a debug run
adds `F1` for the debug panel. (The menus themselves are still mouse-driven, see
**Mouse** above; **the keyboard cursor only exists inside the settings screen**.)

**Any-key advance**: the opening narration, survivor dialogue and the death and
victory screens all advance on **any key** (not just Enter); `Esc` skips
narration and goes back on the other screens.

**NPCs (survivors)**: the world holds **5 kinds** of NPC — old settler, wandering
trader, wandering medic, survivor guard and old librarian. They appear only in
**safe zones** (haven center / abandoned farm / neon night market / Last
Sanctuary),
never fight and never drop items. **Only the guard moves**: he makes good on
"I patrol every day so the infected don't get in", pacing a **fixed horizontal
patrol lane** inside the room (home is his spawn point, ±40 px either side, lane
width hard-coded in config) at a constant height, never leaving the room or
touching the airdrop crate's corner; the building generator actively keeps 24 px
of clearance for his lane (any footprint landing in the lane is rejected at
generation time, so nothing is ever on it). The patrol phase shares its **source**
with the day/night clock: untouched, it is bit-identical to `timeOfDay_`, so
loads and tests can diff it directly; **standing on him stops him at once** (the
same proximity predicate as the dialogue prompt, so the prompt cannot flicker and
he can never walk through you), and he resumes from the phase he stopped at once
you walk away. The other 4 NPCs stand still (their lines promise no patrol, and
the trade/book hooks would not be moved anyway). Walk up and press **E** to talk;
dialogue advances **one line per any key**, and **any key on the last line ends
the conversation** (it does not wrap around); **ESC** closes it at any time.
Generation is deterministic: the same rooms hold the same survivors every run.

**The wandering trader's trade**: only the trader adds a **gold offer line** to
the dialogue box (labelled `T trade: material → item` — whatever key the screen
says is the key that works), and pressing **T** barters immediately:

- **Herbs ×3 → salve**, **alcohol ×2 → molotov**, **planks ×3 → bread**, **cloth
  ×4 → purified water** — four goods that **overlap the grocery counter not at
  all**: two shops, not one shop under a different name
- Anything with a recipe is **always priced above crafting it yourself** (the
  salve recipe costs only 2 herbs) — the trader is for **convenience**, not for
  **saving**; bread and purified water have no recipe and, like the counter's
  medkit and canned food, are detour goods
- The offer is decided by the trader's **standing position** (deterministic, no
  save field); the trade reuses the counter's **atomic execution**: with too
  little material or no room in the bag nothing is deducted, and the receipt toast
  is drawn **below** the dialogue box (y 678, clear of the offer line), so both
  success and refusal are visible
- Pressing **T** on any other NPC is just an ordinary any key (advancing dialogue
  as usual), and on the **last line** T trades instead of ending

**The old librarian's trade**: "bring me a good book and I'll trade you food" is
no longer an empty promise. His dialogue box carries the same gold offer line, and
pressing **T**:

- **Book ×1 → bread ×2** — the direction matches his words (**you hand over a
  book, he gives bread**), and both the gold line and the receipt read
  `1 book → 2 bread`
- **Books can only be found**: no recipe, shop or NPC makes books; only the
  **Shelter loot table** drops them — "go look for them in the safe zone's
  collection" is exactly the path this line points at
- **Worth the trip**: 2 bread (16 hunger) beats the single bread (8) you could
  pick up in any shelter room, and **bread can never be traded back for a book**,
  so this line only ever flows out — infinite food cannot be farmed from it
- Reuses the same atomic execution: with no room in the bag **the book is not
  taken**, and with no book nothing happens at all; a book is a Material, so E
  will not accidentally eat it (its only verb is this one trade)
- The save version rose to **v22** (a book is a type-22 ground/chest item; v≤21
  saves may not contain books, because there were no such things then)

The window itself can be resized / fullscreened; on resize the scene render
target is rebuilt at the device pixel size rather than resampled.

## Tests

12 gates, all following the same exit-code convention:

| Exit code | Meaning |
|---|---|
| `0` | ran to completion, passed |
| `1` | ran to completion, **genuinely** broken |
| `77` | **did not run** (CTest `SKIP_RETURN_CODE`): missing dependency or no display |

`77` is neither pass nor fail — a check that did not run never pretends to pass.

| Gate | What it covers | Needs |
|---|---|---|
| `save` `slots` `audio` `collision` `night` `items` `torch` `debug` `render` | 9 `APOC_*` self-tests (in-game logic level) | a **display** |
| `font` | every UI literal has a glyph in the font | fontTools |
| `lint` | `tools/*.py` against `tools/ruff.toml` | ruff |
| `art` | item icons and world sprites: resolution / anti-aliasing / no cropping / no duplicates | Pillow |

```bash
cd build && ctest --output-on-failure
cd build && ctest -R render          # one gate
tools/check.sh                        # everything + build + cmake-lint, naming every skip
```

⚠️ **The 9 `APOC_*` self-tests need a real X display.** A display-less
environment (container/CI) SKIPs them, and that is by design. CI inverts the rule
and treats "skipped" as a failure (see below).

## Layout

```
src/            all C++ sources (39 TUs, split by responsibility)
  game.cpp            ctor / run() main loop / startRun
  game_input.cpp      events and keys
  game_update.cpp     per-frame update
  game_render.cpp     world drawing
  game_world_night.cpp day/night, scene RT, lanterns, renderGameAndPause
  game_ui.cpp         menus / save browser / confirm dialog / drag & click hit-testing
  game_craft.cpp      crafting panel / chest & bag lifecycle / double-click gather / debug panel
  game_buildings.cpp  buildings: enter/leave / interior walls / indoor loot
  game_fx.cpp         attack effects
  game_save.cpp       SaveState ⇄ runtime state
  game_selftest*.cpp  8 files, 9 APOC_* self-tests (save/slots/audio/collision share game_selftest.cpp)
  options.cpp         settings persistence (options.txt: read / validate / atomic write)
  save.cpp            save codec           save_store.cpp  slot file management
  items.cpp           item table & rules   ui_hud.cpp      HUD layer
  world.cpp           rooms & walls        district.cpp    district effects
  enemy.cpp           zombie AI            survival.cpp    MC hunger/thirst/heal
  player.cpp          movement & collision postfx.cpp      post-processing pass
  text_cache.hpp      glyph cache + raster density (the key to crispness)
models/         sprites (player, item icons, effects)
fonts/          Noto Sans CJK SC (UI font, ~16 MB, full coverage)
sounds/         12 sfx + 2 day/night ambience beds
shaders/        postfx.frag (grade / night / lantern / grain, single pass)
tools/          asset generation + verification scripts → see tools/README.md
.github/        CI (12 gates)
```

Runtime state: **saves are written next to the executable**
(`build/saves/*.apoc`, gitignored); **settings go to the same place**
(`build/options.txt`, never overwritten by a new game, a load or a return to the
menu).

## Environment variables

### Test hooks (run to completion before the main loop, then exit)

| Variable | Effect |
|---|---|
| `APOC_SAVE_TEST` `APOC_SLOTS_TEST` `APOC_AUDIO_TEST` `APOC_COLLISION_TEST` | save round-trip / slot rolling / audio / contact combat |
| `APOC_NIGHT_TEST` `APOC_ITEMS_TEST` `APOC_TORCH_TEST` `APOC_DEBUG_TEST` | day-night coupling / items & drops / torch light pool / debug panel |
| `APOC_RENDER_TEST` | glyph density contract (density 1 must be bit-identical) |
| `APOC_LOAD_TEST=<file.apoc>` | load a save across builds (verify a new build against an old save) |
| `APOC_SELFTEST` | sprite geometry self-test (standalone hook, not in ctest) |

### Screenshots / frame dumps

| Variable | Effect |
|---|---|
| `APOC_SHOTS=<dir>` | write frame N as a PNG (used with `tools/shoot.sh`) |
| `APOC_SHOTS_N=<n>` | which frame to dump (validated by default, illegal values rejected) |
| `APOC_UI=browser\|load\|craft\|debug\|bag\|confirm\|help\|settings\|pause\|map\|dialogue` | open that dialog/screen before the shot (`pause` is the bare pause list itself, `settings` comes through the same row a click takes in the menu/pause list) |
| `APOC_AIRDROP_GUARDS=1` | walk the player into today's crate's room so the **real** reinforcement logic sends guards (photographs the "guarded" state; fakes no counter) |
| `APOC_AIRDROP_EMPTY=1` | empty today's crate before the shot (photographs the "crate not worth it" state; clears only the crate's own slots, the same place a player's looting writes) |
| `APOC_CLEAR_BUILDING=1` | empty a building the real way before the shot (enter → clear chests → the same refresh → leave, to photograph the map's "dimmed when emptied" state; does not write the flag directly) |
| `APOC_TALK_NPC=trader\|librarian\|guard\|medic` | walk the player to where that NPC (wandering trader / old librarian / survivor guard / wandering medic) stands, so the real proximity scan points the conversation at him on the next frame (with `APOC_UI=dialogue` it photographs the gold offer line + the T trade receipt, or the guard's/medic's **first** line — T is only pressed on an NPC that really has an offer, so a survivor without one never gets paged; does not write `talkNpcIdx_` or `uiMode_` directly) |
| `APOC_WATCH_NPC=guard\|trader\|librarian\|medic\|settler` | put the player in the **farthest legal corner** of that NPC's room and film him: the guard keeps patrolling (his world coordinates really change between the two frames) and the dialogue hold is not triggered |
| `APOC_HURT` `APOC_SWING[=kill]` | force the hurt flash / swing effect for the shot (the latter can specify a kill) |
| `APOC_AUTOSTART=1` | skip the main menu and start a run (performance and screenshots) |
| `APOC_TOD=<0..1>` | pin the time of day (0.5 = noon) |
| `APOC_TORCH=1` | start holding and with the torch selected |
| `APOC_LANG=zh\|en` | UI language |

### Everything else

| Variable | Effect |
|---|---|
| `APOC_WIN_SCALE` / `APOC_FULLSCREEN` / `APOC_TEXT_DENSITY` | resolution and glyph density (see above) |
| `APOC_NO_SHADER=1` | force the no-shader path (A/B verification) |
| `APOC_PERF` | print per-stage timings (events/update/render/display) |
| `APOC_AUTOSAVE_SEC` | autosave interval (seconds) |

## Maintenance conventions

- **Commits**: English conventional commits whose body explains *why*, one change
  per commit, and the pitfalls are spelled out. The history is full of such notes
  on purpose.
- **Splitting**: large TUs get split by responsibility; every split must be
  **behaviour-preserving**, backed by the existing tests.
- **Contracts are pinned by tests**: any property that "could be broken later"
  becomes an `APOC_*` self-test. A gate SKIPping is better than a gate lying.
- **Any rendering change needs a pixel-by-pixel A/B**: the pure path
  (`APOC_NO_SHADER` / menus) must be byte-identical; the shader path has a
  deliberately animated grain, so measure the noise floor before judging a
  difference. The recipe is in `tools/README.md`.
- **Chinese copy**: if you change a UI literal, run the `font` gate to confirm the
  font has the glyph.
- **Never give a behaviour-affecting parameter a default**: `updateEnemies`'s
  `night` argument once defaulted to `0.f` while the one product call site forgot
  to pass it — so the entire night mechanic (speed-up + first-hit mercy) had
  **never run in the real game**, and every self-test passed explicit arguments,
  keeping 11 gates green the whole time. Unit tests cannot see *what a call site
  passed*; dropping the default turns a forgotten argument into a **compile
  error**, which is the real defence against this class of bug. The daytime call
  site must spell out `0.f, 1.f` and say why.

## Static analysis

```bash
run-clang-tidy -p build -quiet src      # reads the repo root's .clang-tidy
```

`.clang-tidy` is a **curated** rule set (path-sensitive `clang-analyzer-*` plus a
few pointer/lifetime rules) and currently reports **zero warnings** on `src/`, so
any new warning deserves a look.

The first full run (LLVM 23, analyzer + bugprone + performance) produced 519
findings; triage found **no real bugs** — all noise / false positives /
micro-optimizations, with the reason for each exclusion written into the comments
in `.clang-tidy`. Start from that file if you want a re-run without re-triaging.

## CI

`.github/workflows/ci.yml`, five jobs:

- `font + lint + art` (seconds): no SFML / CMake / display needed;
- `build + ctest (Xvfb)`: build SFML 3 from source → build the game → run all 12
  gates under `xvfb-run`;
- `build + ctest (macOS arm64)` / `(macOS x86_64)` / `(Windows UCRT64)`: the same
  gates, plus building each platform's portable bundle and **running it in
  place** — macOS audits every Mach-O load command for build-tree references,
  Windows runs the bundled exe under a clean PATH.

**In CI, "skipped" counts as a failure**: nothing is deliberately missing there,
so a green run with no content is a fake pass.

`.github/workflows/release.yml`, triggered by a `v*` tag or manually:

- `test`: `uses:` the ci.yml above (not a copy, so the two cannot drift);
- `package`: run `tools/build_release.sh` inside an ubuntu:22.04 container, then
  verify the tarball in **a container with no SFML installed** (see "Shipping it
  to someone else");
- `release`: attach the four assets across three platforms to the GitHub Release;
- `verify`: fetch the four assets back over the README's
  `releases/latest/download/` links — Linux through the full bundle check,
  Windows/macOS validating the in-bundle layout. **The README's download
  commands are backed by this job.**

