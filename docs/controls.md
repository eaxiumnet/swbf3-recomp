# Controls (dev preview)

The game plays with a Wii Remote + Nunchuk. Input enters at the SDK's
KPAD/WPAD API (wiikit's `wpad.cpp` hooks `KPADRead`, `WPADRead`, the
connect/extension callbacks ...): SDL3's keyboard, mouse and pad state goes
straight into the game's KPAD reads; no Bluetooth stack runs. The Remote's
pointer is kept because the game aims with it (`aimReticuleX/Y` read
`pointerX/Y`) and its menus are pointer-driven. The PC's keyboard and mouse, or
an Xbox-style pad, stand in for them. Keyboard and mouse come from
`config/keys.txt` (wiiboot `--keys`, which `tools/run.ps1` passes). The pad is
mapped in `src/swbf3_layer.cpp` (`pad_main`).

## What the game does with each Wii button

These come from the game's own rules in `data/bf/templates/playercontrols.res`,
templates `playerInputMapper_consoleWiiBase`, `_consoleWii_2` and `_consoleWii`
(the default; `_consoleWiiABSwitch` swaps A and B on fixed guns only). On foot
unless a condition is given:

| Wii input | Action (rule name) |
|---|---|
| Pointer | aim (`aimReticuleX/Y`); the view turns when the pointer nears the screen edge |
| Nunchuk stick | move (`moveFB`, `moveLR`); vehicles: steer / pitch |
| B (trigger) | fire (`weaponFire`); fixed gun / vehicle: fire; melee weapon: swing / charge |
| A | jump (released quickly), stand, sprint (held 0.5 s); respawn, skip cutscene, menu select; fixed gun / vehicle: secondary fire; flying: up |
| C | secondary fire / grenade (`secondaryFire`), free look; Jedi: motion toggle; droideka: shield |
| Z | zoom (`weaponZoom`), lock target; vehicle: target |
| Minus | crouch / stand up (`getLower`, `getHigher`); droideka: roll mode; flying: speed up |
| Plus | pause menu, select toggle |
| 1 | awareness / holocron toggle |
| 2 | squad / misc menu (`miscMenu`); in a vehicle: switch seats |
| D-pad down | reload (`weaponReload`); use (near a prop); leave vehicle / gun / land |
| D-pad up | melee (`weaponMelee`); Jedi: lightsaber on; vehicle: bail out |
| D-pad right | swap carried weapon (held: weapon select screen); gun: zoom in |
| D-pad left | swap secondary (grenade type); gun: zoom out |
| Nunchuk / Remote tilt, swipes, rolls | lightsaber slices, rolls, fixed-gun zoom, flight roll: **not mapped** (see below) |

## Keyboard and mouse

Close to the PC game's own layout (`swbf3-revival/dumps/input/pc_bindings.tsv`:
Space jump, Shift sprint, X crouch, E use/reload, Ctrl zoom, Tab misc menu).

| PC | Wii | Does |
|---|---|---|
| Mouse (over the picture) | pointer | aim; push to the edge to turn |
| W A S D | Nunchuk stick | move |
| Left Alt (held) | stick at half travel | walk |
| Left mouse, Backspace | B | fire; back in menus |
| Right mouse | C | secondary fire / grenade |
| Space, Left Shift, Enter | A | jump / sprint (hold) / select in menus |
| Left Ctrl, middle mouse | Z | zoom, lock target |
| X, C | Minus | crouch |
| E, R, Down arrow | D-pad down | reload, use, leave vehicle |
| F, Up arrow | D-pad up | melee, lightsaber, bail |
| 1, Right arrow | D-pad right | swap weapon |
| 2, Left arrow | D-pad left | swap secondary |
| Q | 1 | awareness |
| M | 2 | squad menu, switch seats |
| P, Tab | Plus | pause menu |
| V, mouse back button | shake | Remote shake (unverified in game) |

Fixed by wiiboot: **Esc** opens wiiboot's own pause box, **F11** or
**Alt+Enter** toggles fullscreen (borderless, at the desktop's resolution),
F12 traces one frame's GX commands.

The pointer is absolute (the mouse's place over the picture), as on the Wii:
the game draws its own cursor and turns the view at the edges. wiikit's
relative mouse (`video_set_relative_mouse`) is not used yet: SWBF3 on the
Wii has no "look by motion" input to feed it into.

## Xbox pad (SDL3 gamepad)

wiikit sees an SDL gamepad as a Classic Controller. `config/keys.txt` sets
`Input = Pad` for it (no keys on the Classic) and `Face Buttons = Label`, and
the swbf3 layer plays it as the Remote + Nunchuk:

| Pad | Wii | Does |
|---|---|---|
| Left stick | Nunchuk stick | move |
| Right stick | pointer (centre = straight ahead, full tilt = edge) | aim / turn |
| RT | B | fire |
| LT | Z | zoom, lock |
| RB | C | secondary fire / grenade |
| LB | Minus | crouch |
| A | A | jump, sprint, select |
| B | B | back in menus (also fires) |
| X | D-pad down | reload, use, leave vehicle |
| Y | D-pad up | melee, lightsaber |
| D-pad | D-pad | weapon swaps, menus |
| Start | Plus | pause |
| Back / View | 2 | squad menu, switch seats |
| Guide | 1 | awareness |

While the pad is in use (and for 3 s after its last input) it owns the
pointer; then the mouse has it again. Rumble goes to the pad
(wiikit's `video_set_rumble` on channel 1). `SWBF3_NO_PAD=1` turns the
mapping off. Not yet tried with a real pad on the test PC (none attached):
the mapping is from the code, not from play.

## Not mapped yet

Motion: the Remote's and Nunchuk's tilt (`tiltZ`, `nunTiltZ`: flight roll,
fixed-gun zoom level, lightsaber yaw), swipes (`lSlice` ...: lightsaber
attacks; `B` still swings), rolls (`lRoll` ...: dodge rolls, flight
manoeuvres) and the Nunchuk throw (`throw`: throwing a carried item). Flying
vehicles steer left/right by tilt on the Wii, so they are hard to fly for
now. A later step can drive these from keys (wiikit has `Raise` / tilt and
shake) or from the right stick.
