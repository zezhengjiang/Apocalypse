# fonts/

| file | size | notes |
|---|---|---|
| `NotoSansCJKsc-Regular.otf` | ~16 MB | UI font (menu + HUD + district banner + toasts) — the face the game loads |
| `NotoSansCJKsc-Bold.otf`    | ~17 MB | bundled alongside for emphasis use (not loaded yet) |

Both files are **Noto Sans CJK SC**, the Simplified-Chinese face of
Noto Sans CJK — a modern geometric CJK sans, bundled as **standalone OTFs**
(SFML loads `.ttc` collections unreliably, so the system
`/usr/share/fonts/noto-cjk/NotoSansCJK-*.ttc` stays only a runtime fallback
candidate in `game_assets.cpp`).

## License & source

- **License:** SIL Open Font License 1.1 (OFL) — safe to bundle/redistribute.
- **Source:** official `notofonts/noto-cjk` repository, static OTFs:
  - <https://github.com/notofonts/noto-cjk/raw/main/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf>
  - <https://github.com/notofonts/noto-cjk/raw/main/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Bold.otf>
- **Downloaded:** 2026-10-03, byte-for-byte the upstream files (no subsetting,
  no modification) — cmap ≈ 44.8k codepoints.

## Replaces

`SarasaGothicSC-{Regular,Bold}.otf` (2026-09 subsets of Sarasa Gothic) —
removed 2026-10-03 in the font-replacement batch: the UI now uses the
Noto Sans CJK SC modern geometric sans instead of the mono-heavy Sarasa look.

## Why completeness still matters

An earlier version of this directory was an aggressive subset (~82 KB, only
the ~100 characters the UI happened to use *at the time*). It silently broke
the moment new text was added: tofu boxes for the 25 district names, 暂停菜单
的「返回主菜单」, English `Main Menu`/`Quarantine Zone`. Full upstream files
are large on purpose — completeness beats size.

## Verifying

```bash
uv run --with fonttools python3 tools/check_font_coverage.py
# → exits 1 if any string literal in src/ lacks a glyph in the Regular face
```

(coverage script points at `fonts/NotoSansCJKsc-Regular.otf`;
fontTools via `uv run --with fonttools` or `uv tool install fonttools`)

## The repo stays full; the release package does not

There are now two faces of this font and they are deliberately different:

| where | size | why |
|---|---|---|
| `fonts/NotoSansCJKsc-Regular.otf` (this repo) | 15.7 MB | full upstream, byte-for-byte — the lesson above |
| inside a release tarball | ~0.3 MB | subset to what the build can print |

The package is subset at **packaging time** by `tools/make_portable.py`,
never here. The character set is `check_font_coverage.py::iter_ui_chars()` —
the very scanner the `font` gate runs, imported rather than copied — plus
safety ranges for text that only exists at runtime (digits, punctuation,
fullwidth marks), all intersected with the source font's cmap.

Why the asymmetry, if the gate now exists? Because the two failures are not
the same size. A glyph missing from *this* directory is a tofu box a player
sees in a build that was never re-checked; a glyph missing from a *package*
is caught before the tarball exists — the packager re-reads the subset and
refuses to ship if any requested character lost its glyph. One is a defect
in the tree, the other a step that cannot complete.

`NotoSansCJKsc-Bold.otf` is not shipped at all: nothing in `src/` loads it
(see the table above), so it would be 16 MB of dead weight.
