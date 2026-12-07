# Deadlock Movement - Default Animations Patch

Gives Deadlock Movement the same animations the author uses: TK Dodge dodges on dashes and SkyParkour's slide on slides.

The patch contains **no animation files**. It is a single INI that tells Deadlock Movement which animation events to send. The animations come from the mods below, which you install yourself.

## Requirements

- [Deadlock Movement](https://github.com/magnusgabriel13/DeadlockMovement) 0.1.0 or newer
- [TK Dodge RE](https://www.nexusmods.com/skyrimspecialedition/mods/56956)
- [TK Dodge Animation Pandora Fix Patch](https://www.nexusmods.com/skyrimspecialedition/mods/111788), loaded after TK Dodge RE
- [SkyParkour v3](https://www.nexusmods.com/skyrimspecialedition/mods/132292)
- [Pandora Behaviour Engine](https://www.nexusmods.com/skyrimspecialedition/mods/133232) (or Nemesis)

## Installation

1. Install the requirements above.
2. Install this patch with Mod Organizer 2 or Vortex.
3. Run Pandora (or Nemesis) with **TK Dodge**, **SkyParkour 1st Person** and **SkyParkour 3rd Person** ticked.
4. Play.

You don't need to edit any INI or change SkyParkour's MCM. Deadlock Movement turns off SkyParkour's own crouch slide and landing roll automatically, because they clash with its slide. Climbing and vaulting keep working.

### Optional: TK Dodge's own dodge key

TK Dodge RE's DLL adds its own dodge on Left Alt, which works alongside Deadlock Movement's dash. If you only want Deadlock Movement's dash, hide SKSE/Plugins/TK_Dodge_RE.dll: in MO2, open the Data tab, right-click the file and choose Hide. In Vortex, delete it from the mod folder. The dodge animations keep working, because they come from TK Dodge's behavior files.

## How it works

Deadlock Movement reads DeadlockMovement.ini first, then any DeadlockMovement_*.ini. This patch's INI only changes the animation keys, so your own settings are kept.

- **Dash:** sends TKDodgeForward (and the other directions). TK Dodge's behavior plays the dodge.
- **Slide:** sends SkyParkour_Slide when the slide starts and SkyParkour_SlideStop when it ends. SkyParkour's behavior plays its slide.

Uninstall the patch to go back to plain Deadlock Movement.

## Credits

TK Dodge RE by Tktk1, Maxsu and contributors, TK Dodge Animation Pandora Fix Patch by XingSkyrimSE, SkyParkour v3 by Tsptds. All animations belong to their authors and are not included here.

## License

GPL-3.0 (see the LICENSE file).