# Reinforcement-learning environment (branch `rlgym`)

Goal: RL-trained bot skills that beat the stock Wii AI. This is phase 1: a fast, scriptable,
headless game with a control/observation bridge and a Gymnasium environment built from
RLGym-style parts, proven end to end with a random policy and a small PPO run.

Model: [RLGym](https://rlgym.org). Its environment is assembled from configuration objects: a
TransitionEngine (steps the game), a StateMutator (resets or changes the state), an ObsBuilder,
an ActionParser, a RewardFunction, DoneConditions (termination and truncation) and an optional
Renderer. Rocket League training is fast because the engine is RocketSim, a standalone headless
copy of the game's physics: no renderer, no real-time clock, many copies at once, and resets that
are just "set this state". Here the engine is the game itself, so the same ideas become: no
renderer (`--no-video`), a clock that skips the time the game only waits (fast mode), many
processes, and per-episode resets inside a running match.

| RLGym | here |
|---|---|
| TransitionEngine (RocketSim) | wiiboot headless + `src/swbf3_rl.cpp` bridge, lockstep over shared memory (`tools/swbf3gym/env.py`) |
| StateMutator | `StateSetter` (`components.py`): `RandomGoalSetter`, `CommandPostGoalSetter`. No teleport yet (below) |
| ObsBuilder | `GoalObs`, `SoldierListObs` |
| ActionParser | `MoveParser`, `DiscreteMoveParser`, `SoldierParser` (move, look, fire, alt fire, jump, crouch, sprint, melee) |
| RewardFunction | `GoalProgressReward`, `FacingReward`, `CombinedReward` |
| DoneCondition | `GoalReachedCondition`, `AgentDeadCondition` (termination), `TimeoutCondition` (truncation) |
| Renderer | none; a run with `WIIKIT_HIDDEN=1` and video on writes frames with `--dump` |

## Quick start

```bat
:: build as in the README (tools\run.bat once makes deps\, build\recomp, the base run folder)
py -3.13 -m venv ..\rlvenv
..\rlvenv\Scripts\python -m pip install numpy gymnasium stable-baselines3
..\rlvenv\Scripts\python -m pip install torch --index-url https://download.pytorch.org/whl/cpu
..\rlvenv\Scripts\python tools\swbf3gym\probe.py            :: control check: moves the player, prints where it went
..\rlvenv\Scripts\python tools\swbf3gym\train_ppo.py random 600
..\rlvenv\Scripts\python tools\swbf3gym\train_ppo.py ppo 24000 4
```

Runs go to `<work>/rl_runs/<name>/` (outside git): a copy of the base NAND, fonts and keys, a
junction to the base's `extract/` (read only), a copy of `wiiboot.exe` (so the build can relink
while runs go on), `log.txt` (wall-clock-stamped output) and `cmd.txt`. The base is
`<work>/recomp/run` (`BF3RL_BASE`), the output `BF3RL_OUT`, the exe `BF3RL_EXE`. Every process
is started with `CREATE_NO_WINDOW` and `--no-video --no-audio`: no window, no audio device. Only
the PIDs the env started are ever killed.

## 1. Headless

* `--no-video` (wiikit's own): no window, no GL. The command processor still parses the FIFO (the
  game's FIFO bookkeeping needs it) but decodes no vertices or textures; draw-done is raised at
  once; EFB peeks and copies to RAM read nothing. SWBF3 boots, plays menus and plays a match this
  way. `--no-audio`: no audio device; the AI DMA is still paced by the (guest) clock, so AX keeps
  mixing into nothing.
* `WIIKIT_HIDDEN=1` (new, `video.cpp`): with video on, the window is created hidden; frames still
  render and `--dump DIR --dump-every N` still writes PNGs. Used to look at the spawn flow.
* `SWBF3_RL` runs disarm `hwGpuHangCheck`'s 0.5 s reset (a headless run has no GPU to hang; a long
  frame-end wait there is the host or a paused agent).

## 2. Fixed step, uncapped time: the guest clock

wiikit's guest time was the host's steady clock. Now it is `GuestClock` (`os.cpp`, in
`patches/wiikit-local.patch`; every device timing in `hw.cpp`/`ios.cpp` and the time base use it):

* **fast mode** (`WIIKIT_FAST=1`, or the bridge's `fast` flag): when the guest only waits, guest
  time jumps to the next device event (VI retrace, decrementer, IPC reply, DVD/ARAM/AI DMA end)
  instead of the host sleeping. Two waits count: the OS idle loop (`ppc_idle`, generic) and, for
  SWBF3, the frame-end spin `hwWaitGpuPosition` (803F2110), which polls `hwGetTimeSeconds`
  (803EFDB8) until the retrace callback moves the GP breakpoint: an override marks the spin and
  each poll there lets the clock jump (`os_guest_spin_wait`). The clock is kicked once per skip.
* **pause** (`os_clock_pause`): the bridge stops guest time while the agent chooses an action, so
  Python's latency never becomes game time.
* **rate** (`WIIKIT_FAST_SCALE`, default 1): guest seconds per host second while the guest
  computes. Below 1 a slow frame still ends before the next retrace (a fixed 1/60 s step on a
  loaded host). Measured worse overall (below): left at 1.
* `SWBF3_SCRIPT` now runs on guest time, and with `SWBF3_SCRIPT_FRAMES=1` (the env sets it) on game
  frames (60 per "second"), so a stalled game thread delays the menu walk instead of desyncing it.

The game's step: menus run at 60 frames a second; in a Tatooine conquest match a frame of this
`-O1` build costs about 15-16 ms of host CPU, so one instance runs at about 60 game frames per
game second (the game's own dt 1/60) when it has a core to itself. When a frame takes longer than
a field (a loaded host), the game takes 2 fields for it, as on the console: dt is then 1/30.

### Measured (2026-12-07, 16 threads, -O1 build, other lanes' wiiboots running on the same machine)

| setup | game s / wall s | env steps/s (4 frames each) | game frames per game s |
|---|---|---|---|
| frontend menus, fast, 1 instance | 4.7 | - | 60 (engineTick 3.5 ms/frame; the rest skipped) |
| match, real-time clock, 1 instance | 1.0 | - | ~55 |
| match, fast, lockstep, 1 instance (probe, random policy) | 1.04-1.15 | 13-17 | 50-60 |
| match, fast, 4 instances at once | 1.0 each | 10-12 each, ~44 total | 40-48 |
| match, fast, 8 instances at once | 0.91-0.95 each | 3.6-6.3 each, ~41 total | 15-25 |
| match, fast, rate 0.25, 1 instance | 1.0 | 15 | 60.0 (fixed) |
| match, fast, rate 0.25, 8 instances | 0.25-0.45 each | 3 each | 44-60 |

So in a match the game is CPU-bound near real time per instance: fast mode removes the waiting,
not the work. Throughput comes from parallel instances (about 4-6 per 16 threads here, saturating
at ~40-45 steps/s, ~170 game frames/s in total). Where a match frame goes (`SWBF3_RL_PROF=1`, ms
per frame, real clock): engineTick 18-20, of which the frame-end wait 6 (now skipped), engineTick
part 8037E1EC 3.5-4, the game update callback (it times itself at 807E2BA4) 4-7, the rest
unprobed. Next for speed: `-O2`/LTO/PGO from the perf lane (`build/m4`, `SWBF3_OPT`), and skipping
the guest's own rendering work in headless runs (the display-list building in engineTick's
render half is game code that runs even with `--no-video`).

## 3. Reset

* **Hard reset** (process start to a controllable soldier): the env starts wiiboot with the
  frame-timed walk title → profile → Play → Arcade → Instant Action → Tatooine, Conquest, the
  panel defaults → PROCEED (`launch.TATOOINE`), waits for the level load line, then presses A
  (every second frame of 0.5 s) through the faction, class and spawn screens until the bridge
  reports the local player on foot. Measured: level load at 74-77 s, controllable at 85-88 s wall
  (about 80 s of guest time), real-time clock (fast mode is turned on only once the agent plays:
  fast mode during the menus desynced the walk once, and a skipped wait during a level load can
  trip the hang check). Choosing another map/era/mode is a different walk (`_TATOOINE` in
  `launch.py`); the old PC-port harness `swbf3-revival/tools/autotest/bf3gym.py` has the row
  layout of the map list.
* **Episode reset** (in the running match): the state setter picks a new goal; a dead agent is
  respawned first (A pulses on the spawn screen while stepping). 0.1 ms when alive.
* **Freezes in a match**: `step()` catches the bridge timeout (no observation for 60 s), kills that
  process, returns `truncated` and boots again on the next `reset()`. Not exercised yet (no in-match
  freeze happened after it was added).
* **Boot freezes**: about 3 of 18 boots froze when 4-6 instances started together (none of 5 at
  one at a time); the env kills such a process (no frame for 30 s) and boots again (3 tries).
  Stacks of two frozen processes: the game thread inside the AI interrupt in `__AXSyncPBs`
  (804AEEC4) walking an AX voice list that no longer ends; and every guest thread parked in
  `OSLoadContext` after a decrementer reschedule (a lost baton in wiikit's thread switch). Both in
  the frontend's anim-stream wait. With the three A2 stream overrides off one of six still froze.
  Not fixed here: for the audio and runtime lanes.

### Save states (investigated, not built)

Guest RAM (MEM1 24 MiB + MEM2 64 MiB) is a flat host mapping and copies in a few ms. What is
not in it: each guest thread runs on its own host thread, and a parked thread's state is a host
C++ call chain of recompiled functions (return addresses, spilled registers on the host stack)
plus its `PPCContext` copy; the runtime's device state (`hw.cpp` DMA/AI/VI registers and
deadlines, `gx.cpp` FIFO/held bursts/texture cache, `ios.cpp` open files and queued replies,
`wpad.cpp`, the AX mixer) is spread over C++ objects; and host file handles. Restoring into a
fresh process would need every guest thread re-created at the same host call depth, which this
runtime cannot do. Options, in order of promise: (a) **in-match state setting** (teleport, health,
weapon) by game calls from the bridge: the RocketSim-style answer, needs the soldier body's
transform (below); (b) a **fork server**: Linux `fork()` of a process parked at a quiescent point
(all guest threads in `OSLoadContext`, clock paused) copies everything, but only the forking host
thread survives in the child, so it would need the runtime to re-spawn its host threads from their
`PPCContext`s, which requires guest threads parked only at `OSLoadContext` (true at a frame
boundary); (c) CRIU-style process checkpoint on Linux. None on Windows.

## 4. The bridge (`src/swbf3_rl.cpp`)

`SWBF3_RL=NAME`: shared memory `Local\swbf3rl_NAME` (layout `RlShared`, mirrored by ctypes in
`tools/swbf3gym/bridge.py`, version 1, 8 KiB). Everything runs on the game thread from the
`inputHW_PollControllers` override (once a frame); guest functions are called with a copy of the
registers, interrupts off and the stack pointer lowered.

Lockstep: the agent sets `lockstep`, `frame_skip`, `fast`. Every `frame_skip` frames the game
writes the observation, bumps `seq_obs`, pauses guest time and spins until the agent writes
`seq_act = seq_obs`; then the actions apply for the next `frame_skip` frames. Round trip measured
well under the frame cost (13-17 steps/s at 4 frames a step is the game's speed, not the bridge's).

**Observed per soldier** (`RlSoldier`): prop, player-table slot, player data, input mapper,
position, facing, velocity (from position, per step), health component values and flags, alive,
local player, AI label, flags. What is verified and what is not:

| field | source | status |
|---|---|---|
| local player | the `CBFPlayerProp` (`CBFPlayerProp::Tick` 80163AA0 lists them) with an input mapper (`*(pd+0x70)+0x4EC` of its slot `*(prop+0xE4)+0x10 ^ 0xABCDABCD` in `CPlayerMgr` `*(8076A030)`+0xF0) | verified |
| position | `prop+0x1B0` (3 floats) | verified by driving: moveFB/moveLR move it 4-5 m/s, back is opposite |
| facing | `*(prop+0x108)+0xA0` is the soldier's left on the ground plane; forward = (-z, y, x) of it | verified against moveFB/moveLR directions |
| on foot | its mapper read `moveFB` within 8 frames (spawned, not on a spawn screen) | verified |
| health | `sub_80013C24(prop)` ('hlth' component): +0x80, +0x8C, flags +0x40 (Kill sets 0x200) | read; values (1.6/2.3) not understood: not health in hit points |
| bots | AI states that set a label (`8000772C`): state+0xB4 = C (`CBFAIHumanStateMachineComponent`), C+4 = T, T+0xF0 position | partial: 31 AI entries listed with their state labels ("Traversing on foot", "Going to Base_CP", "Strafing Run - gunship", ...); about 10 have plausible map positions, about 15 pass the filter with (0,0,0)-ish positions and 6 are garbage/NaN (flag 0x4 only). Labels usable, positions not yet: the body is not T |
| team, weapon, target, visible enemies | | not found yet: -1. Visible enemies can be computed in Python from positions (FOV + range), as an approximation |
| command posts | `command_post_prop` tick (801736B0): 5 on Tatooine | listed; position from its transform unverified |
| events | `CHealthComponent::Kill` (8007E910), `CSpawnProp::DoSpawn`/`ForceSpawn` counts | counted |

Bots are not `CBFPlayerProp`s: `CPlayerMgr::GetNthActivePlayerOrBot` returns, for them, 0x140-byte
objects with no player data (their label text and a timer inside), and `CBFPlayerProp::Tick` ticks
only the player. `bf_client_prop::vf10` (8011AA10) did not tick in a match.

**Actions** (`RlAction`, 8 agent slots): `slot` = player-table slot to drive, -2 = the local
player, -1 none. The input mapper's reads for that soldier are answered from the action:
`CPlayerInputMapper::GetFloat` (801331F8) for `moveFB`, `moveLR`, `lookLR`, `lookUD`,
`aimReticuleX/Y`; the mapper's button read (800FD568) for `weaponFire`, `secondaryFire`, `jump`,
`crouch`, `playerSprint`, `fireMeleeWeapon`, `use`, `zoom`, `reload` (bits `B_*`). These are the
names the game's `controls.res` binds, so the agent plays through the same inputs as a human, at
the same layer for any soldier that has a mapper. `wii_buttons` are raw Remote buttons for menus
and the spawn screen. Measured: moveFB/moveLR drive the soldier; turning is not working yet (the
Wii turns the view with the pointer at a screen edge, `screenMappedAiming`; lookLR and the
reticule at 1 did not turn it); fire/jump not yet checked in a fight.

Only the local player has a mapper (`SWBF3_RL_LOG` lists every mapper read: one mapper), so
**per-bot control is phase 2**: bots are driven by their AI brain (`npc_brain_bf`, action classes
`moveactionclass`/`shootactionclass`, the human AI state machine), not by inputs. The plan there:
override the brain's outputs at the action-class layer (the move action's target and the shoot
action's fire decision) for chosen bots, or give a bot a mapper (the 4 local-player slots of
split screen exist in the table).

Discovery tools kept in the bridge: `SWBF3_RL_LOG=1` (mapper reads, input names, soldier and
object-graph dumps with class names from vtables), `SWBF3_RL_SCAN=1` (memory diff of MEM1 while
the agent moves), `SWBF3_RL_PROF=1` (frame cost), `tools/swbf3gym/find_fields.py`.

Hooks this adds (`config/swbf3-hooks.txt`): 8000772C, 801331F8, 80009D98, 800FD568, 8015BDE0,
80163AA0, 801736B0, 8007E910, 8030E7D8, 8030EA48, 80165AC8, 8011AA10, 803F2110, 803EFDB8, and
the profiling set 8037E370, 8037E1EC, 803B5D44, 803D34FC, 803EA5B8, 80380A28, 803CBF84, 803DA4F4,
803A94B8. **Merge note:** `origin/fixes` also overrides 8000772C (its bot probe) and lists it:
when the branches meet, keep one hook line and call both bodies from one override.

## 5. The Python package (`tools/swbf3gym/`)

* `launch.py`: run folders, the staged exe, the frame-timed menu walk, `Proc` (one PID, log).
* `bridge.py`: the shared-memory mirror and lockstep (`wait_obs`, `release`).
* `components.py`: `GameState` and the RLGym-style parts listed above.
* `env.py`: `Swbf3Env(gym.Env)`: boot (with retries), respawn, lockstep `step`.
* `probe.py`: drives the player with fixed inputs and prints the result (the control check).
* `train_ppo.py`: `random` smoke test and the `ppo` sanity run (stable-baselines3).
* `find_fields.py`: looks for position/facing/team words in `SWBF3_RL_LOG` dumps.

### Toy task and results

"Move to a goal": a goal 6-12 m away at a random bearing on the ground plane; observation: the
goal and the agent's velocity in its own frame (/20 m, /10 m/s), distance, heading, last action;
action: continuous `(moveFB, moveLR)`; reward: metres closed per step + 5 on arrival (1.5 m);
episode: arrival, death, or 150 steps (10 s of game time at frame_skip 4).

Random policy (600 steps, 1 instance): 4 episodes, 1.04x real time, 13 steps/s, episode reset
0.1 ms, boot to first observation 87 s.

PPO sanity run (`train_ppo.py ppo 24000 4`: stable-baselines3 PPO, MLP, 4 instances in parallel, 24k
steps = 96k game frames, 1259 s wall, ~19 steps/s in total including the 4 boots), then 20 deterministic
episodes each with a fresh eval instance:

| policy | mean return (m closed on the goal in 150 steps) | goals reached |
|---|---|---|
| PPO, trained | 3.20 | 0 / 20 |
| random | 0.14 | 0 / 20 |
| stand still | 0.00 | 0 / 10 |

The pipeline learns (return 20x the random policy; policy std 1.0 -> 0.89) but does not solve the task.

**Oracle check** (afterwards, one boot: a scripted policy that pushes the stick straight at the goal in the
agent frame, logging every step) found an env bug: the observation's lateral axis was mirrored. Calibration
(8 steps at full stick each way, 3 rounds): `moveFB`=+1 walks along the reported facing (0.7-2.1 deg off),
-1 the opposite (177-180), `moveLR`=+1 walks +105..111 deg (atan2(z, x)) from it, -1 at -107..-110; the old
`to_local` called -90 deg "right". Fixed (`components.to_local`, with an assert). PPO above was trained
with the mirrored axis (a consistent remap, so still learnable, but its 20 evaluation goals are not
comparable with later runs). With the fix the oracle reaches 2 of 5 goals (in 14 and 20 steps); in the
other 3 it walks at the goal until it stops dead (position change ~0 for 100+ steps, alive and on foot):
level geometry, since the goals are random points on a plane in a town with buildings. Mid-match death was
not involved (no respawn in any episode; the local flags stayed alive/on-foot). So the env is correct and
the toy task is partly unsolvable as set. Next for it: a goal setter that samples only reachable ground
(recorded positions of soldiers or the nav mesh), re-train, and a teleport setter once the body
transform is writable.

## Next phases

1. **Bodies and teams**: find the bots' body props (a component's owner, the class behind
   `C+4`), team (the AI group's `CAIGroupBF::Team` 80058CD0 per bot), weapon and target, health in
   hit points; then teleport/health setters (state mutators) via the body's physics component.
2. **Per-bot control** at the brain → action layer (above), so a policy plays chosen bots while
   stock AI plays the rest; self-play needs it.
3. **Speed**: `-O2`/LTO/PGO build, guest render skip in headless runs, idle-skip in loads, more
   instances per host; a Linux build for fork-server resets.
4. **Infantry**: aim (turning via the pointer edge), strafe, cover, grenades; reward from kills
   (the Kill hook) and damage dealt.
5. **Pilot dogfighting** (`CBFAIPilotState` and `GetVehicleDriveInputs`, hooked already):
   space battles, lead and evasion.
6. **Saber duels** (`jedi_component_bf`, the motion queries already answered from PC actions).
7. **Self-play leagues** with past checkpoints; **difficulty tiers** by checkpoint and by action
   noise/reaction delay.
8. **Deployment**: export the policy to ONNX and run it inside wiiboot with ONNX Runtime from the
   same bridge points (the census in, the mapper overrides out), no Python at play time; one
   policy per difficulty tier, chosen in the game's own difficulty setting
   (`difficulty_mgr_bf`).
