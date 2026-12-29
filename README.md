# Fair Profile

![Fair Profile: knock out snitches without a criminal profile penalty](docs/title.jpg)

A [ViceHook](https://github.com/0x000NULL/vicehook) plugin for GTA VI story mode that makes the Criminal Profile
fairer:

- **You can stop snitches.** Knocking out (or hitting, or shooting without killing) someone who is calling the cops on you doesn't
  count. **Killing them still does**, and so does hurting anyone else, as in the game. Want it easier? Turn off **Snitches only** and
  nobody who survives counts.
- **Bikers are exempt (you can turn this off).** No penalty for hitting or running over someone who was riding a bicycle, e-bike, scooter,
  mobility scooter or motorcycle, even if it kills them.
- **ACAB (off unless you turn it on).** Killing cops costs nothing either.
- **No sudden whole-tier drops for nothing.** The game can also take you down a whole tier at once. That only counts if a
  penalty counted in the last 5 minutes. (Points a story script sets itself, with its own amount, aren't touched.)
- **Both of them.** When Jason and Lucia are together, the game gives the other one the same penalty. What doesn't count for one
  doesn't count for the other.
- Everything else is unchanged, and rewards always go through.

**Version 0.5.4.** Tested in game: knockouts, non-lethal shots and hits (snitches included) and biker hits are dropped, also
when the biker was thrown off first; other kills still count; penalties and rewards that count changed the score by their weight (a story script can give an amount of its own instead). With
ACAB on, killing a patrol cop costs nothing; with it off, the usual points. The three switches: in four mixes, with people alive, on
the phone and dead, cops, and someone on an e-bike, every decision was right. The whole-tier rule hasn't come up in a test yet. It also runs on larp-more-better 0.9.1, with VISE 1.1.0. Made for GTA VI 1.0.2.1 (Xbox Series build) on PC under larp and its
forks (VODKA, larp-more-better). Not affiliated with Rockstar Games or Take-Two.

## Install

You need [ViceHook](https://github.com/0x000NULL/vicehook/releases/latest) 0.10.1 or newer (or VISE). Kerosene and ViceMenu installs already
have ViceHook. Close the game first.

**Easiest:** download [`fair-profile-0.5.4.zip`](https://github.com/DarthPotato/fair-profile/releases/latest) and drop it, still zipped, onto
`install.bat` in the ViceHook folder you unzipped (ViceHook 0.30 or newer).

**By hand, one file:** open the zip and copy `asi\FairProfile.asi` into

- your launcher's `mods` folder, next to `ViceHook.dll`, or
- if you use VISE: its `plugins` folder, next to `vise_core.dll`.

**Remove:** delete `FairProfile.asi`, or run `install.bat -RemoveMod fair-profile`.

## Settings

Switch them in game: **ViceMenu > Plugins > Fair Profile** or **Kerosene > Addons > Fair Profile**. They're remembered. (The
ViceMenu page needs ViceHook 0.12 or newer; the file below works with any.)

Kerosene's own Off switch for the mod (Addon Settings) turns everything off: the game then counts as it always did.

| Switch | In `FairProfile.ini` | At first | What it does |
|---|---|---|---|
| ACAB | `acab` | off | On: killing cops costs nothing. It covers everyone in the game's police group; undercover or story cops outside that group count as usual. |
| Snitches only | `snitches_only` | on | On: only people who are on the phone, or were in the last two minutes, are free to knock out. Hurting anyone else counts, as in the game. Off: nobody who survives counts. |
| Bikers are free | `bikers_free` | on | On: hitting a biker never counts. Off: it does, as in the game. |

Without a menu: `FairProfile.ini` appears next to the plugin the first time you play. Write `yes` or `no` behind a setting and save
the file: it counts within a few seconds, also while you play. A file from an older version gets the new lines at the next start.

## How it works

Every change to Jason's or Lucia's profile goes through one function of the game (at `0x14451CE00` in 1.0.2.1:
character, event, victim), which the scripts reach through native `0x708516B9C4A33070`. The plugin hooks it. A
penalty (an event with a negative weight in the game's story `temperamenttuning.zmt`, whose 563 events and weights
are built into the plugin; lines of a `FairProfileEvents.txt` beside it replace or add single ones) is held for one frame; then the plugin looks at the victim and either drops it
or hands it back to the game, which scores it exactly as it would have. `FairProfile.log` (next to the plugin) lists
the events it sees and what it decided, and how the score changed. (Several changes within a second can be one line.)

The research behind it: [gta6-mod-research](https://github.com/DarthPotato/gta6-mod-research) (Criminal Profile).
The score itself, its tiers and the natives that read it were documented by
[Kerosene's research](https://github.com/ACDevkit/Kerosene/tree/main/research/temperament).

## Changes

- **0.5.4:** a penalty that counts at the same moment as another is no longer forgotten by the whole-tier rule. With ACAB on, a cop who was hit twice and then disappeared is still a cop.
  A switch that couldn't be saved is saved later, and isn't undone by the next one. A settings file that another program is using is read once it's free. Kerosene's Off switch really turns the mod off.
  Shorter help lines, so they fit in ViceMenu.
- **0.5.3:** with Jason and Lucia together, one that didn't count could swallow the partner's loss for one that did, right before it
  (a pedestrian and then a biker, say). Now the partner loses exactly what they should. A typo in the settings file no longer
  switches something on or off. Kerosene no longer switches the mod off after a few reloads. Safer with other mods and with the game's own threads, also when mods are reloaded while you play.
- **0.5.2:** much lighter: it used to look at everyone nearby at once, several times a second, which could stutter in busy places or
  with more mods installed. Now it's a few people per frame. Two new switches: Snitches only, and Bikers are free.
  **Snitches only is on at first**, so knocking out people who aren't on the phone counts again; turn it off to have it as before.
  A penalty that doesn't count no longer reaches the partner either. Works in folders with any letters in their name (a user name in another alphabet, say), tells you when a setting can't be
  saved, leaves another mod's hook on the same function alone when plugins are reloaded, and stays off when the game's code isn't what it expects.
- **0.5.1:** the ACAB switch in ViceMenu and Kerosene, no whole-tier drops for nothing.

## Build

Working on the code? Read [DEVELOPMENT.md](DEVELOPMENT.md) first.

`build.bat` (MSVC 2022 Build Tools, x64) builds `build\FairProfile.asi` from `src\fairprofile.cpp` against the
ViceHook SDK in `sdk\`. `tools\events_to_inc.py` turns `FairProfileEvents.txt` into `src\events.inc`.

## License

MIT (LICENSE). The ViceHook SDK in `sdk\` is MIT (`sdk/LICENSE-ViceHook`); its `natives.h` is adapted from the GTA VI
NativeDB (CC BY 4.0), see `sdk/NOTICE-ViceHook.md`. Kerosene's addon header in `sdk\kerosene` is MIT (`sdk/kerosene/LICENSE`). `FairProfileEvents.txt` and `src/events.inc` hold event ids and
weights read from the game's tuning file.
