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
Space jump, Shift sprint, X crouch, E use/reload, Ctrl zoom, Tab scoreboard / misc menu).

| PC | Wii | Does |
|---|---|---|
| Mouse (over the picture) | pointer | aim; push to the edge to turn |
| W A S D | Nunchuk stick | move |
| Left Alt (held) | stick at half travel | walk |

| Left mouse, Backspace | B | fire; back in menus |
| Right mouse | C | secondary fire / grenade |
| Space, Left Shift, Enter | A | jump / sprint (hold) / select in menus |
| Left Ctrl, middle mouse | Z | zoom, lock target |
| X | Minus | crouch |
| E, Down arrow | D-pad down | reload, use, leave vehicle; saber hero: block (held) |
| F, Up arrow | D-pad up | melee, lightsaber, bail |
| 1, Right arrow | D-pad right | swap weapon |
| 2, Left arrow | D-pad left | swap secondary |
| Q | 1 | awareness |
| Tab, M | 2 | scoreboard / squad menu (`miscMenu`), switch seats |
| P | Plus | pause menu (Esc is wiiboot's own pause box) |
| V, mouse back button | shake | Remote shake: saber-lock waggle (`gForce`); unverified in game |
| R + W/A/S/D | Nunchuk roll | dodge roll that way (hold the direction); in flight barrel roll (A/D) or U-turn (W/S) |
| G | Nunchuk throw | throw a carried item / thermal detonator (`throwSecondary`) |
| T | Nunchuk flick right | saber spin clockwise (`spinClockwise`) |
| B | Nunchuk flick left | saber spin counter-clockwise (`spinCounterClockwise`); drop a carried item (`dropSecondary`) |
| Z / C (held) | twist left / right | Remote + Nunchuk twisted a quarter turn: flight banking (`vehicleSteerLR`), zoom level, saber yaw |
| left mouse + fast mouse swing | Remote slice | saber slice in the swing's direction (`lSlice` ...) and `anySwipe` (combos: chain them) |
| right mouse (held) + fast mouse swing | C + Remote slice | Jedi: force-power motions (`jediMotionToggle` is C) |

Diagonals are normalised (W+D moves as fast as W: 0.71 on each axis; a pad's
stick is clamped to length 1 too): the backlog's W9.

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
| D-pad | D-pad | weapon swaps, menus; left/right also twist (flight banking) |
| B + left stick | Nunchuk roll | dodge roll / barrel roll / U-turn that way (B alone: Remote B) |
| B + D-pad left / right | Nunchuk flick | saber spin counter-clockwise (drop item) / clockwise |
| RT + fast right-stick flick | Remote slice | saber slice |
| RB (held) + fast right-stick flick | C + Remote slice | Jedi force-power motions |
| Start | Plus | pause |
| Back / View | 2 | squad menu, switch seats |
| Guide | 1 | awareness |

While the pad is in use (and for 3 s after its last input) it owns the
pointer; then the mouse has it again. Rumble goes to the pad
(wiikit's `video_set_rumble` on channel 1). `SWBF3_NO_PAD=1` turns the
mapping off. Not yet tried with a real pad on the test PC (none attached):
the mapping is from the code, not from play.

## Motion as PC actions

The game reads motion through its own detector (`inputHW_UpdateMotion`,
8046A8EC). Its results reach the controls as digital inputs that
`data/bf/templates/controls.res` names `motion(...)` and the DOL numbers in
its table at 8069AFE8 (`IN_MOTION_*` -> byte 0x48 + n of the controller
state). The swbf3 layer answers the detector's two queries from PC actions
instead of faking accelerations (overrides, switchable in
`config/overrides.txt`):

| Guest function | Answers | From |
|---|---|---|
| `inputHW_MotionQueryA` 8046AEE4, Remote id 0..3, 4 | slices `LSLICE`, `RSLICE`, `USLICE`, `DSLICE`; `anySwipe` (R1) | pointer swung fast with B held |
| `inputHW_MotionQueryA`, Nunchuk id 3 | `THROW` (and `DOWN`) | G |
| `inputHW_MotionQueryA`, Nunchuk id 0 / 1 | `LEFT` / `RIGHT` flicks | B / T; pad B + D-pad left / right |
| `inputHW_MotionQueryB` 8046AF8C, Nunchuk v 0..3 | `LEFT_ROLL`, `RIGHT_ROLL`, `UP_ROLL`, `DOWN_ROLL` | R + direction, pad B + stick |
| (KPAD) horizon, accelerations | `TILTZ`, `TILTZ1` (twist, about +-0.5 at a quarter turn) | Z / C, pad D-pad left/right |

A pulse holds for six polls (about 100 ms), as long as a real flick reads
(`SWBF3_PULSE_HOLD=N` changes it). Checked in a match: a dodge roll happens
with the stick held and the roll state given (no roll with the stick
centred, as with a real Nunchuk); the twist reaches `TILTZ`/`TILTZ1`
(+0.49 / -0.49). Not checked in play: slices (need a saber hero), the throw
(needs a carried item), flight (banking direction: if it is reversed, swap
Twist Left/Right in `config/keys.txt`). Not mapped: the Nunchuk's UP flick
(no rule of the game's Wii mapper reads it).

Test switches: `SWBF3_PULSE="T:Q:ID;..."` answers query Q (0 Remote
gesture, 1 Nunchuk gesture, 3 Nunchuk roll; 8 twist, 9 stick held) at T
seconds; `SWBF3_INPUTLOG=1` lists the device's inputs with their bindings
and logs the tilts.

## By activity

What the game reads, from its Wii rules (`playercontrols.res`), and the PC keys:

- **Lightsaber (melee weapon in hand):** attack / charge B (left mouse); slices: left mouse
  + a fast mouse swing (left, right, up, down); spins: T / B; block: E (held); ignite: F;
  lock on: Left Ctrl (Z), then Space jumps over the target; saber yaw: twist (Z / C).
  Force powers: hold right mouse (C, `jediMotionToggle`) and swing.
  Saber lock: shake (V, `saberLockWaggleForce`).
- **Throws:** G throws the grenade / carried item; B drops the carried item.
- **Evasion:** R + W/A/S/D: dodge roll that way (a direction must be held).
- **Flying vehicles:** pitch W/S (stick Y), turn A/D (stick X, `lookLR`), bank Z / C (twist,
  `vehicleSteerLR`), boost X (Minus), fire left mouse, secondary Space (A), target Left Ctrl,
  land / exit E, bail F; tricks: R + A/D barrel roll, R + W/S loop / U-turn.
- **Hero on foot (W8):** the move follows the hero's facing each frame (override 8014FC04,
  `melee_component_bf::vf43`); locked on, it still circles the target. Not tried in a hero
  match yet (switch it off in `config/overrides.txt` if it plays worse).
- **Scoreboard:** Tab (Remote 2, `miscMenu`); pause: P.

All of it is rebindable in `config/keys.txt` (`Action 1..4`, `Twist Left/Right`, `Shake` and
the Wii buttons).

## Button icons in hints

Hint strings name a control rule in brackets (`strings_global.bs`: "Play as %1?
[holocronSwitcherOn] to accept"), and `CPlayerInputMapper::GetButtonNumFromRuleName`
(8030676C) turns the rule into the button whose icon is drawn. The hero prompt is the
PS3/360 string; the Wii mapper has no `holocronSwitcherOn` (on the Wii the hero is taken
through the holocron switcher: 1, then A), so the icon was blank. Override 8030676C asks
again for `awarenessHolocronToggle` (the Wii's 1 button; Q on the keyboard) when that
name misses; it logs `hint: [holocronSwitcherOn] -> button N` the first time. Not yet
seen in play (the prompt needs a hero earned in a match). Two more tags have no Wii
rule and stay blank on purpose: `[evasive]` (on the Wii a Nunchuk roll: R + direction
here) and `[toggleFlyMode]` (hover mode hints).
