#!/usr/bin/env python3
"""Build a self-contained distribution of the game — the player installs nothing.

Usage:  python3 tools/make_portable.py [--bin build/Apocalypse] [--out dist]

Why this exists: `ldd build/Apocalypse` names ~30 shared libraries (SFML,
freetype, harfbuzz, ogg/vorbis, FLAC, libpng, glib, udev, the X11 client
stack, ...). Someone who downloads the source has none of them, and a binary
linked against THIS machine's toolchain will not necessarily run on an older
distro either. So the package carries its own libraries beside the executable
plus a launcher that points the loader at them: extract, run, done.

The loader differs per platform, so the layout does too:

  * Linux — the non-system closure goes in lib/, and run.sh points
    LD_LIBRARY_PATH at it (or the RPATH the packager asked for, when the
    binary was built with APOC_PORTABLE_RPATH);
  * Windows — the loader searches the APPLICATION DIRECTORY first, so the
    DLLs sit BESIDE the exe and double-clicking works with no launcher and
    no PATH edit at all; run.bat exists only to pin the working directory.
    MinGW's libstdc++/libwinpthread ship here — unlike Linux, where they are
    poison — because a Windows player has no MSYS2 to find them in;
  * macOS — dylibs go in lib/, every reference is rewritten to
    @executable_path/lib/... (or left as @rpath, which dyld resolves through
    one LC_RPATH set on the executable), and every image is then ad-hoc
    signed: install_name_tool invalidates any signature it touches, and
    arm64 macOS refuses to execute unsigned code at all.

On Linux, three deliberate exclusions from the bundle:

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
import platform
import shutil
import subprocess
import sys
import tarfile
import zipfile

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

# Windows: the two DLLs the TEST harness drops beside the built exe (the
# "Provide OpenGL 3.3 for the gates" step in ci.yml). The shipped package
# declares a GPU requirement instead — every real machine has a driver, and
# bundling llvmpipe would shadow it — so these are dropped by name. ntldd
# resolves opengl32.dll to the harness copy sitting in build/, which is
# exactly why the check cannot be "was it outside C:\Windows".
_WIN_TEST_ONLY = ("opengl32.dll", "libgallium_wgl.dll")

# macOS: what dyld itself provides. Anything else in the load closure is a
# third-party dylib that has to travel with the package. /System/Cryptexes
# is the post-Ventura home of some system images; their install names still
# read /usr/lib/..., but a ref that already names the cryptex is the OS's
# too, and treating it as shippable would fail the walk for no reason.
_MACOS_SYSTEM = ("/usr/lib/", "/System/Library/", "/Library/Apple/",
                 "/System/Cryptexes/")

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
    asks for each dependency by the name recorded IN the binary — the ELF
    SONAME, the PE import, the Mach-O LC_LOAD_DYLIB — so a library copied
    under its resolved filename (libsfml-graphics.so.3.1.0 instead of
    libsfml-graphics.so.3.1) is invisible to it, and the game silently falls
    back to the system's copy. That failure is invisible on the build
    machine (the system has them anyway) and total on the player's, which is
    exactly the bug this packaging exists to prevent.

    Each platform reads that record with its own tool: ldd prints DT_NEEDED,
    ntldd -R walks the PE import table, and otool -L only prints references —
    @rpath and @loader_path are not paths, so the macOS walk has to carry
    dyld's own resolution state to turn them into files (_deps_macos).
    """
    if sys.platform.startswith("win"):
        return _deps_windows(binary)
    if sys.platform == "darwin":
        return _deps_macos(binary)
    return _deps_linux(binary)


def _deps_linux(binary: Path) -> tuple[list[tuple[str, Path]], int]:
    """The ELF closure, as ldd prints it (see runtime_deps for the contract)."""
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


def _deps_windows(binary: Path) -> tuple[list[tuple[str, Path]], int]:
    """The PE import closure of OUR binaries, one ntldd call per level.

    ntldd searches where the loader would — application directory, the
    Windows directories, then PATH — so its right-hand side is where THIS
    machine loads the DLL from, which is the only thing that matters here:
    anything under C:\\Windows is the OS's (a player has it too), anything
    under the MSYS2 prefix has to ship. MinGW's libstdc++-6.dll and
    libwinpthread-1.dll are in the second group — the opposite of Linux,
    where the same two libraries are the poison the docstring above warns
    about, because there the OS already ships a copy that other libraries
    must agree with.

    The walk is a BFS that STOPS at the Windows directories instead of
    using ntldd's own -R recursion: a system DLL's sub-dependencies are
    the OS's business and differ between Windows SKUs, so recursing into
    them made this step answer for components no player build ships —
    CI once reported wtdccm.dll, HvsiFileTrust.dll, AzureAttestManager.dll
    and four more security/performance DLLs, reachable only through
    system imports. Stopping at the boundary also keeps the failure
    report honest: an unresolvable name below is reachable from our own
    binaries alone and the importer is named, so the next surprise
    arrives with its chain instead of as a bare leaf.

    A name ntldd cannot place is fatal unless System32 holds it: an import
    that resolves nowhere would leave a package that starts on the build
    machine (its MSYS2 prefix is on PATH) and dies on the player's.
    """
    system_dir = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
    deps: dict[str, Path] = {}
    excluded = 0
    unresolved: list[str] = []
    seen: set[str] = {binary.name.lower()}
    queue: list[Path] = [binary]
    while queue:
        node = queue.pop()
        p = subprocess.run(["ntldd", str(node)],
                           capture_output=True, text=True)
        out = p.stdout if "=>" in p.stdout else p.stderr
        if "=>" not in out:
            raise SystemExit(f"ntldd produced no dependency lines for "
                             f"{node.name} (exit {p.returncode}): "
                             f"{p.stderr.strip()}")
        for line in out.splitlines():
            if "=>" not in line:
                continue
            name, _, rest = line.partition("=>")
            # The left side is what the import table holds; some builds print a
            # full path there, so keep only the leaf — that is what the loader
            # asks for, and what the package must contain it as.
            leaf = name.strip().replace("\\", "/").rsplit("/", 1)[-1]
            key = leaf.lower()
            if not leaf or key in seen:
                continue                # the program itself, or already walked
            seen.add(key)
            if key in _WIN_TEST_ONLY:
                excluded += 1
                continue
            # API-set forwarders are resolved by the loader's api-set schema
            # and never exist as files — ntldd reports "not found" for them and
            # no path check can confirm one. Every Windows 10+ resolves them by
            # contract name, so they are OS runtime, exactly like the test-only
            # pair above. The reserved namespace is the WHOLE api-ms- / ext-ms-
            # prefix (contract sets and extension sets), not the win- segment:
            # matching only "ext-ms-win-" still died on
            # "ext-ms-onecore-appmodel-staterepository-cache-l1-1-0.dll =>
            # not found" in the next CI run. (First found by CI: packaging died
            # on "ext-ms-win-advapi32-registry-l1-1-0.dll => not found".)
            if key.startswith(("api-ms-", "ext-ms-")):
                excluded += 1
                continue
            # ntldd appends the load address — "…\foo.dll (0x7ffb…)" — so cut it
            # off before treating the remainder as a path, exactly as the ldd
            # parser above does; otherwise is_file() is false for every DLL.
            real = Path(rest.split("(")[0].strip())
            if real.is_file():
                # Normalize separators before the prefix test: ntldd prints
                # backslashes, but a forward-slash form is still Windows'.
                if str(real).replace("/", "\\").lower().startswith("c:\\windows\\"):
                    excluded += 1
                    continue        # the OS's DLL: its own imports are not ours
                deps[leaf] = real
                queue.append(real)
            elif (system_dir / leaf).is_file():
                excluded += 1
                continue
            else:
                # Collect instead of raising here: one CI round-trip per
                # unknown name is how early runs of this step burned a full
                # five-job run apiece — every offender is reported at once,
                # with the DLL that pulled it in.
                unresolved.append(f"{leaf} <= {node.name}")
    if unresolved:
        raise SystemExit("unresolved dependencies:\n  "
                         + "\n  ".join(unresolved))
    return sorted(deps.items()), excluded


def _run_tool(argv: list[str]) -> str:
    """Run a platform tool and return its stdout, or fail the package.

    install_name_tool above all is all-or-nothing here: a relink that half
    worked still produces a fine-looking archive which dies on the first
    machine without the build tree on disk. So the command, its exit status
    and its own words go into the failure instead of being swallowed.
    """
    p = subprocess.run(argv, capture_output=True, text=True)
    if p.returncode != 0:
        raise SystemExit(
            f"packaging failed ({argv[0]} exited {p.returncode}):\n"
            f"  $ {' '.join(argv)}\n"
            f"{(p.stderr or p.stdout).strip()}")
    return p.stdout


def _otool_id(path: Path) -> str:
    """LC_ID_DYLIB — a dylib's own name; '' for an executable, which has none."""
    lines = [ln.strip()
             for ln in _run_tool(["otool", "-D", str(path)]).splitlines()
             if ln.strip()]
    return lines[1] if len(lines) > 1 else ""


def _otool_deps(path: Path) -> list[str]:
    """The LC_LOAD_DYLIB entries of `path` — the references a loader follows.

    otool -L prints each as `<name> (compatibility version ...)`, with the
    file's own ID as the first entry for a dylib (LC_ID_DYLIB is not a
    dependency of itself, but it would otherwise be parsed as one).
    """
    ident = _otool_id(path)
    refs = []
    for ln in _run_tool(["otool", "-L", str(path)]).splitlines()[1:]:
        ref = ln.split(" (compatibility")[0].strip()
        if ref and ref != ident:
            refs.append(ref)
    return refs


def _otool_rpaths(path: Path) -> list[str]:
    """The LC_RPATH values of `path`, in order — dyld's run path list seeds."""
    lines = _run_tool(["otool", "-l", str(path)]).splitlines()
    out = []
    for i, ln in enumerate(lines):
        if ln.strip() == "cmd LC_RPATH":
            for nxt in lines[i + 1:i + 4]:     # the `path` line follows the cmd
                if nxt.strip().startswith("path "):
                    out.append(nxt.strip()[5:].split(" (offset")[0])
                    break
    return out


def _rpath_dir(value: str, owner: Path, exe_dir: Path) -> Path:
    """Expand one LC_RPATH against the image that DECLARED it.

    dyld(1) is explicit about this: an @loader_path inside an LC_RPATH is
    "relative to the image containing the LC_RPATH", not to the image doing
    the searching — so the declaring image travels with the value.
    """
    if value.startswith("@loader_path/"):
        return owner.parent / value[len("@loader_path/"):]
    if value.startswith("@executable_path/"):
        return exe_dir / value[len("@executable_path/"):]
    return Path(value)


def _ref_leaf(ref: str) -> str:
    """The name a reference's file is shipped under: the reference minus prefix.

    For an absolute reference only the leaf travels — /opt/homebrew/…/
    libfreetype.6.dylib and /usr/local/…/libfreetype.6.dylib must become the
    same single file in lib/, or the two would collide on disk while each
    reference still asks for its own spelling.
    """
    for prefix in ("@rpath/", "@executable_path/", "@loader_path/"):
        if ref.startswith(prefix):
            return ref[len(prefix):]
    return ref.replace("\\", "/").rsplit("/", 1)[-1]


def _resolve_ref(ref: str, image: Path, chain: list[tuple[str, Path]],
                 exe_dir: Path) -> Path | None:
    """Where dyld would load `ref` from when it is referenced by `image`,
    or None when nothing on this machine holds it.

    `chain` is the run path list dyld builds "from the LC_RPATH load commands
    in the dependency chain that lead to the current dylib load" (dyld(1)),
    each value paired with the image that declared it.
    """
    if ref.startswith("@rpath/"):
        leaf = ref[len("@rpath/"):]
        for value, owner in chain:
            cand = _rpath_dir(value, owner, exe_dir) / leaf
            if cand.is_file():
                return cand.resolve()
        return None
    if ref.startswith("@executable_path/"):
        cand = exe_dir / ref[len("@executable_path/"):]
    elif ref.startswith("@loader_path/"):
        cand = image.parent / ref[len("@loader_path/"):]
    else:
        cand = Path(ref)
    return cand.resolve() if cand.is_file() else None


def _deps_macos(binary: Path) -> tuple[list[tuple[str, Path]], int]:
    """The non-system load closure of `binary`, resolved the way dyld would.

    A Mach-O reference is not a path: @rpath expands against a stack of
    LC_RPATHs, and dyld builds that stack from the chain that loaded the
    image — so a dylib's own @rpath only resolves together with the chain
    above it. The walk therefore carries that chain: each image's references
    are searched against the chain so far PLUS that image's own LC_RPATHs,
    which is the order dyld uses.

    A reference that resolves to nothing is fatal. The build machine has the
    SFML prefix on disk, so a closure that cannot be resolved here would
    still RUN here and die only on a player's machine — the exact failure
    this packaging exists to prevent. (That the walk succeeds at all is
    independently proven: the ctest gates run this same binary from the
    build tree, which means dyld resolves every one of these references on
    this machine, and this function reproduces that resolution.)
    """
    found: dict[str, Path] = {}
    excluded = 0
    exe_dir = binary.parent
    queue: list[tuple[Path, list[tuple[str, Path]]]] = [
        (binary, [(v, binary) for v in _otool_rpaths(binary)])
    ]
    while queue:
        image, chain = queue.pop()
        for ref in _otool_deps(image):
            if ref.startswith(_MACOS_SYSTEM):
                excluded += 1
                continue
            leaf = _ref_leaf(ref)
            if leaf in found:
                continue                           # already shipped under it
            resolved = _resolve_ref(ref, image, chain, exe_dir)
            if resolved is None:
                raise SystemExit(f"cannot resolve {ref!r} needed by {image}")
            found[leaf] = resolved
            queue.append((resolved,
                          chain + [(v, resolved)
                                   for v in _otool_rpaths(resolved)]))
    return sorted(found.items()), excluded


def _relink_macos(dest: Path, exe_name: str) -> None:
    """Make every reference in the packaged Mach-O files point at lib/.

    Two rules, chosen so each edit either SHORTENS the load command or leaves
    it alone. install_name_tool cannot grow a load command that has no
    padding ("no room in load commands"), and a relink that half-worked
    would still produce a fine-looking archive — so the rules are exactly the
    ones that cannot fail on length:

      * @rpath references are KEPT as written. dyld resolves them against the
        run path list of the chain that loaded the image, and that chain
        starts at this executable — the single LC_RPATH set below covers the
        whole closure, dylib-to-dylib included (dyld(1)).
      * @loader_path is kept only inside lib/, where the dylib sits beside
        what its reference names; on the executable it would mean the package
        root, so it is rewritten there.
      * everything else — absolute build paths above all — becomes
        @executable_path/lib/<leaf>, shorter than any absolute path it
        replaces.
    """
    exe = dest / exe_name
    libdir = dest / "lib"

    # 1. the run path the @rpath references above get resolved against.
    want = "@executable_path/lib"
    rpaths = _otool_rpaths(exe)
    if want not in rpaths:
        for old in rpaths:
            if len(old) >= len(want):   # swap in place: strictly shrinking
                _run_tool(["install_name_tool", "-rpath", old, want, str(exe)])
                break              # one entry is enough; no duplicates
        if want not in _otool_rpaths(exe):
            # Nothing long enough to swap in place, so add a fresh entry —
            # which needs padding the linker left behind. If it did not,
            # THIS is where the package fails, with the tool's own words,
            # rather than on a player's machine.
            _run_tool(["install_name_tool", "-add_rpath", want, str(exe)])

    # 2. the references themselves.
    for f in [exe] + sorted(p for p in libdir.rglob("*") if p.is_file()):
        inside_lib = libdir in f.parents
        for ref in _otool_deps(f):
            if ref.startswith(_MACOS_SYSTEM) or ref.startswith("@rpath/"):
                continue
            if inside_lib and ref.startswith("@loader_path/"):
                continue
            new = f"{want}/{_ref_leaf(ref)}"
            if new != ref:
                _run_tool(["install_name_tool", "-change", ref, new, str(f)])


def _codesign_macos(paths: list[Path]) -> None:
    """Ad-hoc sign every packaged image, after all edits are done.

    install_name_tool invalidates any signature it touches, and arm64 macOS
    refuses to execute unsigned code at all — a package that skipped this
    would run on the Intel build machine and be killed by the kernel on an
    M-series player's. "-" is the ad-hoc identity: no developer account
    ships with this project, so Gatekeeper's quarantine prompt is handled in
    README.txt instead of by a certificate we do not have.
    """
    for p in paths:
        _run_tool(["codesign", "--force", "--sign", "-", str(p)])


def _launcher(dest: Path) -> None:
    """The file the README tells the player to run — one per platform.

    Linux needs run.sh because the loader has to be pointed at lib/
    (LD_LIBRARY_PATH; $ORIGIN/lib when the packager asked for the RPATH
    build, which makes the script a belt-and-braces no-op). Windows needs no
    loader setup at all — the application directory is searched first, so
    the DLLs beside the exe are found by double-click — and run.bat exists
    to pin the working directory and to give the README one unambiguous
    thing to say. macOS needs neither: every reference was rewritten to
    @executable_path above, which dyld resolves without help.
    """
    if sys.platform.startswith("win"):
        # CRLF on purpose: cmd.exe's batch parser has historical trouble with
        # LF-only files (labels and the last line especially). newline="\r\n"
        # writes it deliberately instead of leaning on os.linesep, which would
        # only be \r\n on the platform this branch even runs on.
        (dest / "run.bat").write_text(
            "@echo off\n"
            "rem Apocalypse - self-contained launcher.\n"
            "rem The DLLs sit beside this file and Windows searches the\n"
            "rem application directory first, so nothing needs installing.\n"
            "cd /d \"%~dp0\"\n"
            "start \"\" \"Apocalypse.exe\" %*\n",
            encoding="utf-8", newline="\r\n")
        return
    if sys.platform == "darwin":
        return    # nothing to set up: @executable_path is baked into the binary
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

    The run block and the platform paragraph are the only parts that differ
    per OS, and they are the parts a player reads FIRST — so they live in a
    table rather than being duplicated across three copies of the file that
    would then drift apart. The macOS block carries the quarantine xattr on
    purpose: Gatekeeper stops an unsigned download dead, and a README that
    omits that line documents a game that will not start.
    """
    slug = _platform_slug()
    if sys.platform.startswith("win"):
        run = ("运行 / Run:\n"
               "    双击 run.bat(或直接双击 Apocalypse.exe)\n")
        blurb = (
            f"这个包自带全部依赖({n_libs} 个 DLL + 字体 + 素材),不需要安装 SFML、"
            "Visual C++\n"
            "运行库或任何开发工具;64 位 Windows 10/11 直接玩。\n"
            f"This bundle carries every runtime dependency ({n_libs} DLLs, the font "
            "and all\n"
            "assets). No SFML, no Visual C++ redistributable, no compiler — any\n"
            "64-bit Windows 10 or 11 runs it as-is.\n")
    elif sys.platform == "darwin":
        run = ("运行 / Run:\n"
               "macOS 会拦截未签名的下载内容,先在本目录的终端里执行一次:\n"
               "    xattr -dr com.apple.quarantine .\n"
               "然后:\n"
               "    ./Apocalypse\n")
        blurb = (
            f"这个包自带全部依赖({n_libs} 个 dylib + 字体 + 素材),不需要安装 SFML 或\n"
            "任何开发工具;64 位 macOS 13 及以上直接玩。\n"
            f"This bundle carries every runtime dependency ({n_libs} dylibs, the "
            "font and all\n"
            "assets). No SFML, no compiler, no package manager — any 64-bit\n"
            "macOS 13 or newer runs it as-is.\n")
    else:
        run = "运行 / Run:\n    ./run.sh\n"
        blurb = (
            f"这个包自带全部依赖({n_libs} 个运行库 + 字体 + 素材),不需要安装 SFML 或\n"
            "任何开发工具;只要是一台带图形界面的 64 位 Linux 就能直接玩。\n"
            f"This bundle carries every runtime dependency ({n_libs} libraries, the "
            "font\n"
            "and all assets). No SFML, no compiler, no package manager — any\n"
            "64-bit Linux with a graphical session runs it as-is.\n")
    underline = "=" * 54
    (dest / "README.txt").write_text(
        f"Apocalypse {version} — portable build ({slug})\n"
        f"{underline}\n\n"
        f"{run}\n"
        f"{blurb}\n"
        "存档保存在可执行文件旁边的 saves/ 目录。\n"
        "Saves are written to saves/ beside the executable.\n\n"
        "字体 / Font: Noto Sans CJK SC, SIL Open Font License 1.1 (subset to\n"
        "the characters this build prints; fonts/README.md has the details).\n",
        encoding="utf-8")


def _platform_slug() -> str:
    """The platform half of a package name.

    Deliberately NOT derived from the OS release or the CPU brand: release
    assets are named with it, and releases/latest/download/<name> has to keep
    resolving to the newest asset forever — a version or a runner-specific
    detail inside the name would turn every README link into a lie the
    moment the next tag ships.
    """
    if sys.platform.startswith("win"):
        return "windows-x86_64"
    if sys.platform == "darwin":
        return "macos-" + ("arm64" if platform.machine() == "arm64"
                           else "x86_64")
    return "linux-x86_64"     # matches the name build_release.sh pins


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
    if not binary.is_file() and sys.platform.startswith("win") \
            and not binary.name.lower().endswith(".exe"):
        # CMake names the Windows target Apocalypse.exe, while the default
        # above is spelled for POSIX. Without this, a Windows player who DID
        # build gets "no binary at …\Apocalypse — build it first" against a
        # tree that is built, and the README's own command would be wrong.
        with_exe = binary.with_name(binary.name + ".exe")
        if with_exe.is_file():
            binary = with_exe
    if not binary.is_file():
        raise SystemExit(f"no binary at {binary} — build it first "
                         "(cmake --build build)")

    name = args.name
    if name is None:
        name = f"Apocalypse-{git_version()}-{_platform_slug()}"

    out_root = Path(args.out).resolve()
    dest = out_root / name
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)

    # 1. the executable and its non-OS libraries. The layout follows the
    # loader: Windows searches the application directory first, so its DLLs
    # go BESIDE the exe and double-clicking needs no PATH edit; Linux and
    # macOS are pointed at lib/ by LD_LIBRARY_PATH (run.sh) and by the
    # LC_RPATH _relink_macos writes, respectively.
    shutil.copy2(binary, dest / binary.name)
    deps, n_excluded = runtime_deps(binary)
    flat = sys.platform.startswith("win")
    libdir = dest / "lib"
    if not flat:
        libdir.mkdir()
    for dep_name, real in deps:
        shutil.copy2(real, (dest if flat else libdir) / dep_name)
    if sys.platform == "darwin":
        # After the copies, never before: the relink must edit the SHIPPED
        # files, not the cached SFML prefix and not the binary ctest runs.
        _relink_macos(dest, binary.name)
        _codesign_macos([dest / binary.name]
                        + sorted(p for p in libdir.rglob("*") if p.is_file()))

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

    # 5. one file to hand out. zip where a player's own tools open it
    # natively — Explorer on Windows, Archive Utility on macOS — and tar.gz
    # on Linux, where it has always been. Python's zipfile stores each
    # file's st_mode in the entry's external attributes, so the exec bit on
    # the macOS binary survives extraction (the verify step in ci.yml
    # asserts exactly that).
    zipped = flat or sys.platform == "darwin"
    archive = out_root / (f"{name}.zip" if zipped else f"{name}.tar.gz")
    if archive.exists():
        archive.unlink()
    if zipped:
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zf:
            for f in sorted(dest.rglob("*")):
                if f.is_file():
                    zf.write(f, arcname=f"{name}/{f.relative_to(dest).as_posix()}")
    else:
        with tarfile.open(archive, "w:gz") as tf:
            tf.add(dest, arcname=name)

    def mib(p: Path) -> float:
        # rglob("*") does not yield p itself, so a lone file would measure 0.
        files = [p] if p.is_file() else list(p.rglob("*"))
        return sum(f.stat().st_size for f in files if f.is_file()) / 2**20

    # The libraries are summed from the SHIPPED files rather than measured
    # through libdir: Windows has no libdir (its DLLs sit beside the exe),
    # and measuring a directory that does not exist reports a confident 0.0.
    place = dest if flat else libdir
    lib_mib = sum((place / n).stat().st_size for n, _ in deps) / 2**20
    entry = ("run.bat" if sys.platform.startswith("win")
             else binary.name if sys.platform == "darwin" else "run.sh")
    print(f"packaged  {dest}")
    print(f"  binary  {mib(dest / binary.name):6.1f} MB  {binary.name}")
    print(f"  libs    {lib_mib:6.1f} MB  {len(deps)} bundled, "
          f"{n_excluded} excluded as OS runtime")
    print(f"  font    {mib(dest / 'fonts' / SKIP_FONT):6.1f} MB  "
          f"subset to {len(charset)} chars "
          f"(from {mib(ROOT / 'fonts' / SKIP_FONT):.1f} MB)")
    print(f"  assets  {mib(dest / 'models') + mib(dest / 'sounds') + mib(dest / 'shaders'):6.1f} MB")
    print(f"archive   {archive}  ({archive.stat().st_size / 2**20:.1f} MB)")
    print(f"\nrun it:  {dest / entry}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
