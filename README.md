# Deadlock Movement for Skyrim SE/AE

An SKSE plugin that brings Deadlock-style movement to Skyrim: dashes, slides, advanced jumps, air dashes, stamina charges and a small perk tree.

Built on CommonLibSSE-NG. Tested on Skyrim Anniversary Edition 1.6.1170.

## Features

| Move | Default key | What it does |
|---|---|---|
| **Dash** | Left Shift | Quick dash in your WASD direction (forward if none). Costs 1 stamina charge. |
| **Air dash** | Shift in the air | Straight, faster dash in the air with no falling while it lasts. |
| **Slide** | Crouch while running / sprinting / dashing | Slide that keeps your momentum, with friction. Slopes speed you up going down (from 5°) and slow you down going up (from 15°). Press crouch again to stop. |
| **Dash-slide** | Crouch during or right after a dash | Turns the dash into a slide that keeps most of its speed. |
| **Advanced jump** | Jump 0.30–0.55 s after a ground dash | Launches you forward and up, faster than a dash. Costs 1 charge. The stamina pips turn blue while the window is open. Other jumps are blocked until the dash animation ends (or you slide). |
| **Slide-jump** | Jump while sliding | Jumps carrying the slide's speed. |
| **Double jump** | Jump in the air | Extra jump that turns you toward the direction you're pressing. Costs 1 charge. |
| **Slide-hop** | Land holding crouch | Landing fast while crouched goes straight into a slide. |
| **Climb-slide** | Hold crouch toward the ledge as a climb ends | With [SkyParkour](https://www.nexusmods.com/skyrimspecialedition/mods/132292) installed, finishing a climb or vault while holding crouch and moving forward launches a slide at full speed. |

- **Stamina charges:** 3 charges by default, each refills in 2.5 s, shown as pips on the HUD.
- **Ground magnetism:** keeps you on the ground while sliding or dashing over bumps and down slopes, and while walking on flat ground or downhill.
- **Particle trails:** dashes leave a trail; slides leave a grey trail.
- No dashing while crouched or sliding.
- Sliding unarmed with fists raised lowers the fists for the slide and raises them again afterwards.

### Perk tree

Cast the lesser power **Deadlock Movement Perk Tree** (added to you automatically) to open the tree. It uses your normal perk points and has no level requirements.

| Perk | Effect |
|---|---|
| **Extra Stamina** (root) | +1 stamina charge. |
| **Stamina Mastery I** | +1 stamina charge. |
| **Stamina Mastery II** | Charges refill 50% faster. Dashes, advanced jumps and slides are 25% faster. |
| **Kinetic Dash** | Each advanced jump makes your attack and casting animations 30% faster for 10 s. |
| **Arcane Surge** | Each advanced jump restores 50 magicka and makes spells 30% cheaper for 10 s. |
| **Frost Surfer** (after Arcane Surge) | Frostbite leaves ice patches on the ground. Sliding on them doubles slide speed with no slowdown (capped at 2× base slide speed). During Arcane Surge, Frostbite costs no magicka. |

Buffs don't stack. Triggering one again refreshes its duration.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- [Custom Skills Framework](https://www.nexusmods.com/skyrimspecialedition/mods/41780) (for the perk tree)

Optional:
- [SkyParkour v3](https://www.nexusmods.com/skyrimspecialedition/mods/132292) for climb-slides. SkyParkour's own crouch slide and landing roll are turned off automatically, because they clash with this mod's slide. Set `DisableSkyParkourSlide = false` to keep them.
- [Open Animation Replacer](https://www.nexusmods.com/skyrimspecialedition/mods/92109), if you want to add your own slide or air-dash animations. During a slide the plugin sets the player's `Variable10` actor value to 1, and during an air dash it sets it to 2. Use it as an OAR condition.
- A dodge behavior mod, if you want dash animations. Put its animation events in `DashEventForward`, `DashEventBack`, `DashEventLeft` and `DashEventRight` in the INI.

## Installation

1. Install the archive with Mod Organizer 2 or Vortex and enable `DeadlockMovement.esp`. It is ESL-flagged, so it doesn't take a load-order slot.
2. **In Skyrim's Controls menu, move "Run" off Shift** (to Caps Lock, for example). Otherwise Shift will also toggle walk/run.
3. Launch the game through SKSE.

Everything can be tuned in `SKSE/Plugins/DeadlockMovement.ini`. Each key is commented. Any `SKSE/Plugins/DeadlockMovement_*.ini` file is read after it and overrides only the keys it contains, so patches can change a few settings without replacing your INI. Set `DebugLog = true` to write a detailed log to `Documents/My Games/Skyrim Special Edition/SKSE/DeadlockMovement.log`.

## Building from source

You need:
- Visual Studio 2022 with "Desktop development with C++"
- Git, CMake 3.25+ and Ninja
- [vcpkg](https://github.com/microsoft/vcpkg), with `VCPKG_ROOT` set

```powershell
git clone --recursive https://github.com/magnusgabriel13/DeadlockMovement.git
cd DeadlockMovement
cmake --preset release
cmake --build --preset release
```

The DLL ends up in `build/release/dist/SKSE/Plugins/`. `tools/make_esp.ps1` regenerates `dist/DeadlockMovement.esp`.

The repository also has a GitHub Actions workflow (`.github/workflows/build.yml`) that builds the DLL on every push.

### Code layout

- `src/Movement.cpp`: hooks the Havok character states (on ground, jumping, in air) and replaces the output velocity while a move is active. It also handles stamina, slides, slopes and ground magnetism.
- `src/Perks.cpp`: perk tree effects.
- `src/Fx.cpp`: particle trails.
- `src/HUD.cpp`: stamina pips.
- `src/Sneak.cpp`, `src/Input.cpp`: input hooks.
- `src/Settings.cpp`: INI reader.

## License

[GPL-3.0](LICENSE). CommonLibSSE-NG is MIT-licensed.
