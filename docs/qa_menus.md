# QA pass: menus, HUD and screen layout

Walked on build 1c4a972 (plus origin/master merged afterwards), 1280x720,
`WIIKIT_NOFOCUS=1`, minimised window, scripted input. Screenshots are not in
git (game images); they live under `SWBF3_work\recomp\qa\<run>\frame_NNNNNN.png`
(frame number = guest frame at 60 Hz), with contact sheets `sheet_NN.jpg` in
each run folder.

| Run | What it covers |
|---|---|
| `options` | title, main menu, every Options page (Game, Controls, Sound, Video), Training list |
| `play` | Instant Action setup, Galactic Conquest, Multiplayer, loading screens |
| `story` | Story campaign screen, Prologue loading, cutscenes with subtitles |
| `ia_gl_169`, `ia_vk_169` | Instant Action match at 16:9, GL and Vulkan: spawn map, HUD, pause, scoreboard |
| `ia_gl_43`, `ia_gl_43b` | the same at 4:3 (`--aspect 4:3 --window 960x720`), Death Star II Heroes vs Villains |
| `hint_hoth` | Hoth hero prompt (button glyph check) |
| `art_none`, `art_noop`, `art_repoint` | the [ART] grey band, three variants (below) |

## Widescreen

The game supports 16:9 natively. It reads the Wii aspect setting through
`SCGetAspectRatio` (called from `engineEntry` 80357E64 and the wrapper
80405C9C), and wiikit already writes SYSCONF `IPL.AR=1` (16:9) by default. The
window and presentation follow `--aspect 16:9|4:3`, and the size comes from
`--window WxH` (`tools/run.ps1 -Window`) or `--fullscreen`.

- **16:9:** the 3D view, HUD and menus are correct on both GL and Vulkan, with
  no stretching. The game lays its HUD out for 16:9 itself, so nothing extra
  is needed. GL shows thin black bars top and bottom, which come from the
  456-line VI picture.
- **4:3:** `--aspect 4:3` gives the console's 4:3 layout, which is also correct.

## Findings

| # | Where | Problem | Ref | Status |
|---|---|---|---|---|
| 1 | Spawn map (IA, both renderers, both aspects) | The map panel is a large empty white rectangle; only labels such as "STAR II" draw | `ia_gl_169/frame_004800`, `ia_gl_43b/frame_008520` | open, not a renderer bug: see "Spawn map and radar" below |
| 2 | In-match radar, bottom right | Only the markers draw (player arrow, blue squares); the radar backdrop is missing | `ia_gl_169/frame_005760`, `qa/squares_zoom.png` | open, same cause as #1 (below) |
| 3 | Scoreboard | "Hold" is drawn over "Rebellion"; the right header shows "OLD"; long names wrap onto a clipped second line (Sienna, Ereen, Canis) | `ia_gl_169/frame_008040` | **fixed** (the overlap): the pause scoreboard's layout (`ingame.war`) has two text boxes, `ingm_DC_text22/23`, whose only text is `STR_HOLD` ("Hold"); nothing sets or hides them, so they draw over the team tab headers (traced with `SWBF3_FONTLOG=1`). The same data draws the same on a console, so this is an original layout leftover; override 80287608 skips those two boxes (`run_l1/qa/score/frame_010200`). Left as is: the wrapped long names (the game's own font and cell width) and the unselected tab's empty header |
| 4 | Main menu help line | Clipped: "START OR RESUME A SINGLE PLAYER STO…", "CUSTOMIZE YOUR GAMEPLAY PREFERENCE…" | `options` run (main menu frames) | open: original strings; probably also clipped on the console (font metrics) |
| 5 | Options > Sound | Shows "OUTPUT: MONO" while the output is stereo (measured L-R/L = 0.39; SYSCONF `IPL.SND=1`) | `options` run (Sound page) | **fixed**: the page callback 800D86E8 never sets its OUTPUT toggle (`comm_MC_tggl21`; on save it is looked up and dropped), so it showed entry 0. Override 800D86E8 sets entry 1, STEREO, after the page fills (`run_l1/qa/sound/frame_001740`) |
| 6 | Transition into a match | One fully grey frame | `ia_gl_169/frame_001320` | minor |
| 7 | In match, top right | Translucent grey band (x 765-1218, y 55-92 at 1280x720) left by the [ART] overlay; see below | `qa/art_compare.png`, `qa/art_bench_ref.png` | **fixed**: the debug text overlay (803AE054) still drew each [ART] line's 20 % black box with the text emptied; override 803AE054 skips the overlay (below) |
| 8 | Story campaign screen | Description bar is empty | `story` run | probably original; unconfirmed |
| 9 | Multiplayer | One "SPLIT SCREEN" item in a mostly empty box | `play` run | expected (no online) |
| 10 | Hint prompts | `[holocronSwitcherOn]` drew nothing | `hint_hoth` | **fixed** (1c4a972): the prompt now shows the 1 button, e.g. "Play as Pilot Luke? (1) to accept" |
| 11 | Hint prompts | `[evasive]` and `[toggleFlyMode]` have no Wii rule | - | left blank on purpose (docs/controls.md) |

These looked correct:

- **Options pages:** Game options, Controls (including the Wii-specific items),
  Sound and Video.
- **Frontend:** the Training list, Galactic Conquest, and faction/character
  select.
- **In match:** the pause menu and the in-match HUD text.
- **Story:** loading screens, and cutscenes with subtitles (letterboxed).

There were no placeholder or debug strings, no untranslated keys, and no typos
in our replaced strings.

The scripted A+B press on the title screen sometimes lands before the frontend
has loaded (about 2 runs in 7). That is a harness timing issue, not a game bug.

## [ART] band

The mods lane's community patch repoints the vtable word at 0x80662FB4 from
0x80080DEC to 0x80081494 and zeroes the two warning strings at 0x80702D18 (21
bytes) and 0x80702D30 (30 bytes).

- **Strings:** already blanked (they reappear with `SWBF3_ART_WARNINGS`).
- **Pointer:** tried both the repoint (`art_repoint`) and a no-op of 80080DEC
  (`art_noop`), compared with neither (`art_none`). The band is identical in
  all three, so the pointer is not what draws it. It looks like a HUD panel
  background whose contents are missing.

The repoint was therefore not kept as an override.

## Spawn map and radar (#1, #2): findings

Traced on GL with `WIIKIT_EFBDUMP` + `WIIKIT_DRAWLOG` (the drawlog now also
prints each draw's vertex colour, TEV stage 0/1, channel and used texture maps,
with "copy"/"tex" and found/MISSING), and `SWBF3_DVDLOG=1`. Runs in
`SWBF3_work\recomp\run_l1\qa\efb`, `radar`, `dvd`.

- **Not an EFB-copy problem.** The 448x448 copies are the glow chain; every
  EFB copy the frame samples is found. The scene copies (320x224, 640x448)
  are the post chain, sampled by full-screen quads.
- **Spawn-map box:** the panel is three draws at ndc (0.255, -0.3): an
  alpha-only write of the mask texture (`misctex/frontend/minimap_mask`,
  blend off, colour update off), a white untextured quad blended
  DSTALPHA / INVDSTALPHA, then the frame. Nothing is drawn into the box. The EFB
  is RGB8_Z24 (`bp 0x43 = 0x40`), so the mask is not stored and the hardware
  reads dst alpha as 1: the box is white on a console too (our blend follows
  that rule). With an alpha EFB the mask would clip a minimap drawn into it,
  but no minimap draw exists.
- **Radar:** the HUD sets a 112x112 viewport bottom right (EFB 499..611,
  287..399). Only one draw uses it: the markers (5 quads, `667FFF`). There is no
  backdrop, box or glass draw.
- **Cause: the per-level minimap is never loaded.** Each level's setup lists
  its minimaps under `minimapsets`. For example Kashyyyk lists
  `misctex/hud/kas_minimap;x,y;corners;uvs`, and `misctex/hud/*_minimap.wit`
  exist on the disc for every map. In a whole match no `*_minimap.wit` is
  opened. Only the icon atlas (`atlas/hud/minimap`) and
  `minimap_mask`/`map_box`/`map_bitmask`/`map_glass_effect` are opened.
  `CDrawAsBackgroundComponent::Serialise` (802BA75C) reads `minimapsets` last
  and drops the result. `GUI_Map_Rendering::vf05` (8027C99C) loads only the
  12-entry icon atlas. In r2.91120a the minimap is unfinished.
- **Fix (not done):** a native minimap. Parse `minimapsets` from the level's
  setup, load the textures, draw them in the radar viewport under the markers
  (position and rotation from the player) and into the spawn-map box. Hide
  the white quad while no minimap is drawn. This is a feature of a few days,
  not a QA fix.

## [ART] band (#7): found and fixed

`WIIKIT_EFBDUMP_EVERY=4` on an in-match frame shows the band appearing between
the radar markers and the frame's last full-screen quad. It is one draw: an
untextured triangle strip of 4 at ndc (0.197, 0.904), colour `00000033` (black,
20 % alpha), no texture, blend SRCALPHA/INVSRCALPHA (`cm F4AD`). This is the
background box of the [ART] debug text. The strings are blanked, so the text is
gone but the box stays. None of `gfxDrawQuadGradient`, `gfxDrawCapQuad`,
`gfxDrawQuadUV` or `gfxDrawQuadUV2` draws it (logged by caller), and the [ART]
text does not go through `fontDraw` either. It is the engine's debug text
overlay, 803AE054. Its only caller is 80380A28, from `engineTick`, and it
draws its queued lines with `fontPrint` directly, each on a black box. The
override skips the overlay unless `SWBF3_ART_WARNINGS=1`. A/B on the Play
menu (frame 1500, `run_l1\qa\fe_on` / `fe_off`): the same picture, two
draws fewer (1110 against 1112), and the `00000033` box is gone. A full
match draws its menus, HUD, hints and spawn map as before (`run_l1\qa\art_on`).

## Fix list

1. **#1 and #2, spawn map and radar:** the minimap is never loaded, so this is
   a feature to build (a native minimap), not a renderer fix. See below.
2. **#7, [ART] band:** fixed (override 803AE054).
3. **#5, MONO label:** fixed (override 800D86E8). The toggle is display only on
   the Wii: the output is the system setting (SYSCONF `IPL.SND`, stereo).
4. **#3, scoreboard overlap:** fixed (override 80287608).
5. **#4 and #8:** check against the console; leave them if they are original.

Cheap fixes done in this pass: #10 (hint glyph). The rest need investigation
rather than a string or config change.
