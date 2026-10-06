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
