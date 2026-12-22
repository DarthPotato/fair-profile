# Fair Profile

A [ViceHook](https://github.com/0x000NULL/vicehook) plugin for GTA VI story mode that makes the Criminal Profile
fairer:

- **Non-lethal is fine.** A penalty whose victim is still alive (knocked out, hit, shot but not killed) doesn't count.
  That covers bystanders who are calling the cops on you, drivers, anyone. **Killing still counts.**
- **Bikers are exempt.** No penalty for hitting or running over someone who was riding a bicycle, e-bike, scooter,
  mobility scooter or motorcycle, even if it kills them.
- Everything else is unchanged, and rewards always go through.

**Version 0.4.** Tested in game: knockouts, non-lethal shots and hits (snitches included) and biker hits are
dropped; kills and executions still count; every logged event changes the score by exactly its weight. A biker
knocked off and then run over later is covered with ViceHook 0.14 or newer. Made for GTA VI 1.0.2.1 (Xbox Series build) on PC under larp and its
forks (VODKA, larp-more-better). Not affiliated with Rockstar Games or Take-Two.

## Install

Needs **ViceHook 0.10.1 or newer** in your layer's mods folder
([releases](https://github.com/0x000NULL/vicehook/releases); Kerosene and ViceMenu installs already have it).

- **Easiest:** download `fair-profile-0.4.0.zip` from this repo's Releases, then run ViceHook's installer with it (from
  ViceHook 0.14's release zip, in a command prompt in its folder): `install.bat -Mod path\to\fair-profile-0.4.0.zip`. It puts
  the plugin into every launcher's mods folder it finds. `install.bat -RemoveMod fair-profile` takes it out again.
  Launchers on any drive are found, larp-more-better too (tested with ViceHook 0.30). If yours isn't, add
  `-ModsFolder <its mods folder>`.
- **By hand:** open the zip and copy `asi\FairProfile.asi` into your layer's mods folder, next to `ViceHook.dll`.
- **If you use VISE:** ViceHook's installer skips that launcher. Copy `asi\FairProfile.asi` into VISE's `plugins` folder
  (next to `vise_core.dll`) instead.

Then start the game (or press Insert to reload plugins). "Fair Profile 0.4: non-lethal hits and bikers don't count
against your profile" shows when it's on. To remove it by hand, delete `FairProfile.asi`.

With ViceHook 0.14 or newer, riders are remembered (for 2 minutes) from before a hit, so a biker thrown off before the game
scores the hit still counts as a biker. With older builds the plugin sees the victim from the hit on.

## How it works

Every change to Jason's or Lucia's profile goes through one function of the game (at `0x14451CE00` in 1.0.2.1:
character, event, victim), which the scripts reach through native `0x708516B9C4A33070`. The plugin hooks it. A
penalty (an event with a negative weight in the game's story `temperamenttuning.zmt`, whose 563 events and weights
are built into the plugin; a `FairProfileEvents.txt` beside it overrides them) is held for one frame; then the plugin looks at the victim and either drops it
or hands it back to the game, which scores it exactly as it would have. `FairProfile.log` (next to the plugin) lists
every event and decision, and each score change.

The research behind it: [gta6-mod-research](https://github.com/DarthPotato/gta6-mod-research) (Criminal Profile).
The score itself, its tiers and the natives that read it were documented by
[Kerosene's research](https://github.com/ACDevkit/Kerosene/tree/main/research/temperament).

## Build

`build.bat` (MSVC 2022 Build Tools, x64) builds `build\FairProfile.asi` from `src\fairprofile.cpp` against the
ViceHook SDK in `sdk\`. `tools\events_to_inc.py` turns `FairProfileEvents.txt` into `src\events.inc`.

## License

MIT (LICENSE). The ViceHook SDK in `sdk\` is MIT (`sdk/LICENSE-ViceHook`); its `natives.h` is adapted from the GTA VI
NativeDB (CC BY 4.0), see `sdk/NOTICE-ViceHook.md`. `FairProfileEvents.txt` and `src/events.inc` hold event ids and
weights read from the game's tuning file.
