#!/usr/bin/env python3
"""Build a self-contained distribution of the game — the player installs nothing.

Usage:  python3 tools/make_portable.py [--bin build/Apocalypse] [--out dist]

Why this exists: `ldd build/Apocalypse` names ~30 shared libraries (SFML,
freetype, harfbuzz, ogg/vorbis, FLAC, libpng, glib, udev, the X11 client
stack, ...). Someone who downloads the source has none of them, and a binary
linked against THIS machine's toolchain will not necessarily run on an older
distro either. So the package carries its own libraries beside the executable
plus a launcher that points the loader at them: extract, run, done.

Three deliberate exclusions from the bundle:

  * the C runtime (libc, libm, ld-linux, libpthread, libdl, librt) — bundling
    glibc breaks more machines than it fixes, because symbol versions are
    matched against the running kernel's ABI, not against a directory;
  * the compiler runtime (libstdc++, libgcc_s) — same rule one level up:
    system libraries loaded AT RUN TIME (mesa's GLX stack above all) resolve
    their own dependencies through this bundle's transitive DT_RPATH, so a
    bundled older C++ runtime silently poisons them on any distro newer than
    the build image. The measured failure and fix live at _OS_PREFIXES;
  * the X11 client stack (libX*, libxcb*, libxkbcommon) — it must agree with
    the X server actually running. The game also dlopens libX11 by name for
    its display probe (src/display_check.cpp), and a bundled copy there while
    SFML links the host's would put two X11 clients in one process.

The font is the other half of the size story: NotoSansCJKsc-Regular.otf is
15.7 MB and the game prints a few hundred distinct characters, so the packager
subsets it to exactly the characters the UI can print — the SAME scanner the
`font` ctest gate uses (tools/check_font_coverage.py::iter_ui_chars), so the
subset can never disagree with the coverage check. The repo's fonts/ is left
alone: fonts/README.md records an earlier in-repo subset that broke the moment
new text landed, and this path keeps the full face in the tree while shipping
a small one.

Exit codes: 0 = packaged, 1 = packaging failed (a gate, not a suggestion).
"""
import argparse
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile

ROOT = Path(__file__).resolve().parent.parent      # repo root, whatever the CWD
SKIP_FONT = "NotoSansCJKsc-Regular.otf"            # the face the game loads
BOLD_FONT = "NotoSansCJKsc-Bold.otf"               # never loaded — not shipped

# The C runtime, the compiler runtime, and the display server stack: see the
# module docstring. The C++ entries are load-bearing, not hygiene — measured
# on Arch (2026-12): a bundle shipping the build image's libstdc++.so.6
# (gcc12, GLIBCXX_3.4.30) dies at startup with `X_CreateColormap BadMatch`,
# because our DT_RPATH is TRANSITIVE: the dlopened GL stack (mesa →
# libgallium → libSPIRV-Tools, built with gcc13 → needs GLIBCXX_3.4.32)
# resolves libstdc++.so.6 through $ORIGIN/lib first, the version lookup
# fails, glvnd ends up with no vendor, every glXGetConfig errors without
# writing its output, SFML's selectBestVisual silently rejects all 340
# visuals and hands XCreateColormap a NULL visual. The clean ubuntu:22.04
# verify container has a same-generation mesa, so CI never sees it — only a
# modern host does. System libraries' own dependencies must resolve against
# the RUNNING system's runtime, exactly like glibc.
_OS_PREFIXES = (
    "libc.", "libm.", "ld-linux", "libpthread.", "libdl.", "librt.",
    "libstdc++", "libgcc_s",
    "libX", "libxcb", "libxkbcommon",
)

# Characters that exist only at runtime, never inside a string literal: the
# HUD prints counts and clocks from std::to_string, and format strings
# assemble them with punctuation the compiler never sees as a literal. The
# literal scanner cannot know these, so the packager adds them outright.
# Everything above BMP-adjacent CJK ideographs stays out — that is the point
# of subsetting.
_SAFETY_RANGES = (
    (0x0020, 0x007E),   # printable ASCII: digits, letters, punctuation
    (0x00A0, 0x00FF),   # Latin-1 supplement: ° × ± é
    (0x2000, 0x206F),   # general punctuation: – — … “ ” ‘ ’ •
    (0x2190, 0x21FF),   # arrows: → ↑ ↓ ↔
    (0x25A0, 0x25FF),   # geometric shapes: ■ □ ▲ ▼ ● ◆
    (0x3000, 0x303F),   # CJK symbols: 、。「」『』【】
    (0xFF01, 0xFF5E),   # fullwidth forms: ，。？！：；
)


def _ensure_fonttools(via_uv: bool) -> None:
    """Subsetting needs fontTools; re-exec under uv when this interpreter lacks it.

    Mirrors tools/check_font_coverage.py: package managers tuck fontTools
    away in tool venvs, so the interpreter running this script frequently
    does not have it even when the machine does. Re-exec happens before any
    file is written, so a failure here leaves no half-built package.
    """
    if importlib.util.find_spec("fontTools") is not None:
        return
    if shutil.which("uv") and not via_uv:
        # Pass the caller's own arguments through: without them the child
        # would fall back to defaults and silently rename the package.
        cmd = (["uv", "run", "--with", "fonttools", "--python", sys.executable,
                os.path.abspath(__file__), *sys.argv[1:], "--via-uv"])
        print("fontTools missing → re-running under uv:", " ".join(cmd))
        rc = subprocess.call(cmd)
        raise SystemExit(rc if rc in (0, 1) else
                         f"packaging failed under uv (exit {rc})")
    raise SystemExit(
        "fontTools is required to subset the font.\n"
        "  install:  uv tool install fonttools   (or)   pip install fonttools\n"
        "  or run:   uv run --with fonttools python3 tools/make_portable.py")


def ui_charset(src_font: Path) -> str:
    """Every character the release font must keep, as one string for subsetter.

    Literal-derived characters come from the coverage gate's own scanner
    (imported, not copied — see iter_ui_chars), plus the runtime-only ranges
    above. Both are then intersected with the SOURCE font's cmap: the safety
    ranges exist to cover text that only appears at runtime, and a character
    the upstream face never had is not something a subset can lose — asking
    for it just makes the post-subset verification below cry wolf (Noto CJK
    has no U+200B, and 222 such "losses" would bury a real one).
    Deduplicated and sorted so the subset is byte-reproducible.
    """
    from fontTools.ttLib import TTFont  # noqa: PLC0415 (see _ensure)

    sys.path.insert(0, str(ROOT / "tools"))
    from check_font_coverage import iter_ui_chars

    have = TTFont(str(src_font)).getBestCmap()
    chars = {ch for ch, _ in iter_ui_chars() if ord(ch) in have}
    for lo, hi in _SAFETY_RANGES:
        chars.update(chr(c) for c in range(lo, hi + 1) if c in have)
    return "".join(sorted(chars))


def subset_font(src: Path, dst: Path, charset: str) -> None:
    """Write `dst` as a copy of `src` restricted to `charset`'s glyphs."""
    from fontTools import subset as ftsubset
    from fontTools.ttLib import TTFont

    options = ftsubset.Options()
    options.layout_features = ["*"]   # kerning + CJK punctuation compression
    options.name_IDs = ["*"]          # SIL OFL requires the copyright to travel
    options.name_languages = ["*"]
    options.name_legacy = True
    options.notdef_outline = True     # an unknown char draws a box, not nothing
    options.recalc_timestamp = False  # keep the upstream modification time
    options.hinting = True            # the render gate measures text sharpness

    font = ftsubset.load_font(str(src), options)
    subsetter = ftsubset.Subsetter(options=options)
    subsetter.populate(text=charset)
    subsetter.subset(font)
    ftsubset.save_font(font, str(dst), options)
    font.close()

    # Prove the artefact, not the intent: a subsetter that silently dropped a
    # glyph would ship tofu that the `font` gate never sees (it reads the
    # repo's full face, not this copy).
    have = TTFont(str(dst)).getBestCmap()
    missing = sorted((c for c in charset if ord(c) not in have), key=ord)
    if missing:
        shown = " ".join(f"U+{ord(c):04X}" for c in missing[:12])
        raise SystemExit(f"subset lost {len(missing)} glyph(s): {shown}\n"
                         "refusing to package a font that would render tofu")


def runtime_deps(binary: Path) -> tuple[list[tuple[str, Path]], int]:
    """Shared libraries the binary needs that are not part of the OS.

    Returns (name to ship as, real file to copy) pairs plus how many were
    skipped as OS runtime. The name matters more than the file: the loader
    asks for each dependency by SONAME — the name in the ELF DT_NEEDED entry,
    which is what ldd prints — so a library copied under its resolved filename
    (libsfml-graphics.so.3.1.0 instead of libsfml-graphics.so.3.1) is
    invisible to it, and the game silently falls back to the system's copy.
    That failure is invisible on the build machine (the system has them
    anyway) and total on the player's, which is exactly the bug this
    packaging exists to prevent.
    """
    if not sys.platform.startswith("linux"):
        return [], 0   # Windows builds use a static triplet; see the CI workflow
    out = subprocess.run(["ldd", str(binary)], capture_output=True, text=True,
                         check=True).stdout
    deps: dict[str, Path] = {}
    excluded = 0
    for line in out.splitlines():
        if "=> " not in line:
            continue                                   # linux-vdso, not a file
        # SONAME is the LEFT side of "=>" — the right side is a filesystem
        # path that may differ (ld-linux is printed as /lib64/ld-linux-...).
        # Measured on a real build the two agree for every shippable library,
        # but the left side is the one the loader actually asks for.
        soname = os.path.basename(line.split("=>")[0].strip())
        path = line.split("=>")[1].split("(")[0].strip()
        if not path or path.startswith("not found"):
            raise SystemExit(f"unresolved dependency: {line.strip()}")
        if soname.startswith(_OS_PREFIXES):
            excluded += 1
            continue
        real = Path(path).resolve()                    # follow the .so.N symlink
        if soname not in deps:
            deps[soname] = real
    return sorted(deps.items()), excluded


def _launcher(dest: Path) -> None:
    """run.sh: point the loader at lib/ no matter where the player extracts to."""
    script = dest / "run.sh"
    script.write_text(
        "#!/bin/sh\n"
        "# Apocalypse — self-contained launcher.\n"
        "# The bundled libraries live in lib/; nothing needs to be installed.\n"
        "here=$(CDPATH= cd -- \"$(dirname -- \"$0\")\" && pwd)\n"
        "LD_LIBRARY_PATH=\"$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\" \\\n"
        "  exec \"$here/Apocalypse\" \"$@\"\n",
        encoding="utf-8")
    script.chmod(0o755)


def _readme(dest: Path, version: str, n_libs: int) -> None:
    """README.txt for the extracted folder — bilingual, since the player may
    read either language.

    The underline is interpolated as a value rather than written as
    `"…" "=" * 54 + "…"`: multiplication and addition bind tighter than
    implicit string concatenation, so that spelling repeats the title line 54
    times and hands .format() only the tail — the {version} placeholder is
    silently dropped (ruff's F522 caught exactly this).
    """
    underline = "=" * 54
    (dest / "README.txt").write_text(
        f"Apocalypse {version} — portable build (linux-x86_64)\n"
        f"{underline}\n\n"
        "运行 / Run:\n"
        "    ./run.sh\n\n"
        f"这个包自带全部依赖({n_libs} 个运行库 + 字体 + 素材),不需要安装 SFML 或\n"
        "任何开发工具;只要是一台带图形界面的 64 位 Linux 就能直接玩。\n"
        f"This bundle carries every runtime dependency ({n_libs} libraries, the font\n"
        "and all assets). No SFML, no compiler, no package manager — any\n"
        "64-bit Linux with a graphical session runs it as-is.\n\n"
        "存档保存在可执行文件旁边的 saves/ 目录。\n"
        "Saves are written to saves/ beside the executable.\n\n"
        "字体 / Font: Noto Sans CJK SC, SIL Open Font License 1.1 (subset to\n"
        "the characters this build prints; fonts/README.md has the details).\n",
        encoding="utf-8")


def git_version() -> str:
    """Best-effort version string for the package name and README.txt.

    Never fatal: the release build runs in a container where git may be
    absent (or the tree may not be a checkout at all), and a missing version
    label is not a reason to refuse to ship a package that is otherwise
    complete. Falls back to "dev" — a name that does not pretend to be a tag.
    """
    try:
        out = subprocess.run(["git", "describe", "--tags", "--always"],
                             cwd=ROOT, capture_output=True, text=True,
                             timeout=10)
    except (OSError, subprocess.SubprocessError):
        return "dev"
    return out.stdout.strip() or "dev"


def main() -> int:
    # --via-uv only marks "this is the child re-exec under uv"; consume it
    # here, before argparse can see it, and remember it for _ensure_fonttools.
    via_uv = "--via-uv" in sys.argv
    sys.argv[:] = [a for a in sys.argv if a != "--via-uv"]
    _ensure_fonttools(via_uv)

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--bin", default=str(ROOT / "build" / "Apocalypse"),
                    help="executable to package (default: build/Apocalypse)")
    ap.add_argument("--out", default=str(ROOT / "dist"),
                    help="output directory (default: dist/)")
    ap.add_argument("--name", default=None,
                    help="package folder name (default: Apocalypse-<git>)")
    args = ap.parse_args()

    binary = Path(args.bin).resolve()
    if not binary.is_file():
        raise SystemExit(f"no binary at {binary} — build it first "
                         "(cmake --build build)")

    name = args.name
    if name is None:
        name = f"Apocalypse-{git_version()}-linux-x86_64"

    out_root = Path(args.out).resolve()
    dest = out_root / name
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)

    # 1. the executable and its non-OS libraries
    shutil.copy2(binary, dest / binary.name)
    deps, n_excluded = runtime_deps(binary)
    libdir = dest / "lib"
    libdir.mkdir()
    for soname, real in deps:
        shutil.copy2(real, libdir / soname)

    # 2. assets — the game resolves them relative to the executable
    for folder in ("models", "sounds", "shaders"):
        shutil.copytree(ROOT / folder, dest / folder)

    # 3. the font, subsetted (Bold is never loaded — see fonts/README.md)
    (dest / "fonts").mkdir()
    charset = ui_charset(ROOT / "fonts" / SKIP_FONT)
    subset_font(ROOT / "fonts" / SKIP_FONT, dest / "fonts" / SKIP_FONT, charset)
    # Ship the font's own README beside the font: README.txt points at
    # "fonts/README.md has the details", and it carries what a recipient of
    # a subsetted OFL face should have — license, upstream source, and why
    # the shipped face is 0.3 MB while the repo keeps the full 15.7 MB. A
    # reference to a file the package does not contain is a dead link to the
    # first person who follows it (found by auditing README.txt against the
    # extracted tree).
    shutil.copy2(ROOT / "fonts" / "README.md", dest / "fonts" / "README.md")

    # 4. launcher + notes
    _launcher(dest)
    _readme(dest, git_version(), len(deps))

    # 5. one file to hand out
    archive = out_root / f"{name}.tar.gz"
    if archive.exists():
        archive.unlink()
    with tarfile.open(archive, "w:gz") as tf:
        tf.add(dest, arcname=name)

    def mib(p: Path) -> float:
        # rglob("*") does not yield p itself, so a lone file would measure 0.
        files = [p] if p.is_file() else list(p.rglob("*"))
        return sum(f.stat().st_size for f in files if f.is_file()) / 2**20

    print(f"packaged  {dest}")
    print(f"  binary  {mib(dest / binary.name):6.1f} MB  {binary.name}")
    print(f"  libs    {mib(libdir):6.1f} MB  {len(deps)} bundled, "
          f"{n_excluded} excluded as OS runtime")
    print(f"  font    {mib(dest / 'fonts' / SKIP_FONT):6.1f} MB  "
          f"subset to {len(charset)} chars "
          f"(from {mib(ROOT / 'fonts' / SKIP_FONT):.1f} MB)")
    print(f"  assets  {mib(dest / 'models') + mib(dest / 'sounds') + mib(dest / 'shaders'):6.1f} MB")
    print(f"archive   {archive}  ({archive.stat().st_size / 2**20:.1f} MB)")
    print(f"\nrun it:  {dest / 'run.sh'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
