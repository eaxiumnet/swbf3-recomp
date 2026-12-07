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
| 1 | Spawn map (IA, both renderers, both aspects) | The map panel is a large empty white rectangle; only labels such as "STAR II" draw | `ia_gl_169/frame_004800`, `ia_gl_43b/frame_008520` | open: renderer (likely a render-to-texture / EFB copy the map is drawn into) |
| 2 | In-match radar, bottom right | Only the markers draw (player arrow, blue squares); the radar backdrop is missing | `ia_gl_169/frame_005760`, `qa/squares_zoom.png` | open: renderer, probably the same cause as #1 |
| 3 | Scoreboard | "Hold" is drawn over "Rebellion"; the right header shows "OLD"; long names wrap onto a clipped second line (Sienna, Ereen, Canis) | `ia_gl_169/frame_008040` | **fixed** (the overlap): the pause scoreboard's layout (`ingame.war`) has two text boxes, `ingm_DC_text22/23`, whose only text is `STR_HOLD` ("Hold"); nothing sets or hides them, so they draw over the team tab headers (traced with `SWBF3_FONTLOG=1`). The same data draws the same on a console, so this is an original layout leftover; override 80287608 skips those two boxes (`run_l1/qa/score/frame_010200`). Left as is: the wrapped long names (the game's own font and cell width) and the unselected tab's empty header |
| 4 | Main menu help line | Clipped: "START OR RESUME A SINGLE PLAYER STO…", "CUSTOMIZE YOUR GAMEPLAY PREFERENCE…" | `options` run (main menu frames) | open: original strings; probably also clipped on the console (font metrics) |
| 5 | Options > Sound | Shows "OUTPUT: MONO" while the output is stereo (measured L-R/L = 0.39; SYSCONF `IPL.SND=1`) | `options` run (Sound page) | **fixed**: the page callback 800D86E8 never sets its OUTPUT toggle (`comm_MC_tggl21`; on save it is looked up and dropped), so it showed entry 0. Override 800D86E8 sets entry 1, STEREO, after the page fills (`run_l1/qa/sound/frame_001740`) |
| 6 | Transition into a match | One fully grey frame | `ia_gl_169/frame_001320` | minor |
| 7 | In match, top right | Translucent grey band (x 765-1218, y 55-92 at 1280x720) left by the [ART] overlay; see below | `qa/art_compare.png`, `qa/art_bench_ref.png` | open |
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

## Fix list

1. **#1 and #2, spawn map and radar:** find the texture-copy / render-target
   path these panels use. This is renderer work and the highest player impact.
2. **#7, [ART] band:** find which HUD element owns the panel at that position
   (for example with a write-watch on its draw list), then hide or fill it.
3. **#5, MONO label:** fixed (override 800D86E8). The toggle is display only on
   the Wii: the output is the system setting (SYSCONF `IPL.SND`, stereo).
4. **#3, scoreboard overlap:** fixed (override 80287608).
5. **#4 and #8:** check against the console; leave them if they are original.

Cheap fixes done in this pass: #10 (hint glyph). The rest need investigation
rather than a string or config change.
