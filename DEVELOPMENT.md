# Developing Fair Profile

A ViceHook plugin (one `.asi`, C++) for GTA VI 1.0.2.1 story mode. It holds back each Criminal Profile penalty for one
frame, looks at the victim, and then drops the penalty or lets the game score it.

What players see, the rules and the settings are in [README.md](README.md). This file describes version 0.5.4.
"Unverified" means nobody has confirmed it in the game.

## Source map

| File | What it does |
|---|---|
| `src/fairprofile.cpp` | Everything: event table, settings, hooks, decisions, watching people nearby, log, `DllMain` |
| `src/events.inc` | The game's 563 events and weights, generated. Don't edit by hand |
| `src/files.h` | Files next to the `.asi`, with wide paths of any length |
| `src/menu_switch.h` | On/off switches in ViceMenu and Kerosene. Generic: it knows nothing about this mod |
| `src/kerosene_off.h` | Kerosene's Off switch. Kerosene only tells the addon to stop, and says nothing at all at a start while it's off; ViceHook runs our script on. So the script asks this file, which looks in Kerosene's own `settings.ini` at the start (`addons_enabled`, `addon_disabled`). The same file in all three mods (Street Names, Fair Profile, Bumper Stickers) |
| `FairProfileEvents.txt` | The source of `events.inc`. Also the format of the optional override file |
| `tools/events_to_inc.py` | `python tools/events_to_inc.py FairProfileEvents.txt src/events.inc` |
| `sdk/` | ViceHook's SDK and import library, Kerosene's addon header, and their licences |

## How it works

The game calls this score "temperament". The research, with addresses and events, is in
[gta6-mod-research](https://github.com/DarthPotato/gta6-mod-research), section "Criminal Profile".

### The two hooks

| | Main path | Amount path |
|---|---|---|
| Function in 1.0.2.1 | `0x14451CE00` (character, event, pointer to victim) | `0x14451CE40` (character, event, float amount) |
| Native | `0x708516B9C4A33070` | `0x4049F64BD9922282` |
| Amount | The event's weight in the tuning file | Given by the caller |
| Used for | Almost every action by the player | Story scripts, and the copy for the partner |
| Found by | Its first 15 bytes, which must occur exactly once in `.text` | Its native's handler. 14 functions share its first bytes, so a plain pattern isn't enough |
| Our function | `hooked` | `hooked2` |

- The addresses assume an image base of `0x140000000`. The plugin searches; it doesn't use fixed addresses.
- `findAmountPath` looks for the instruction that loads the native's id. Just before it is the call to the function.
- `hookAt` writes a 14-byte absolute jump over the first 15 or 17 bytes. Those bytes hold no relative addresses, so a plain
  copy works as the trampoline.
- On another game build (`getGameVersion()` isn't `1794606036`), both functions must be found and be `0x40` apart. Otherwise
  nothing is hooked.
- On the known build, if only the amount path is missing, the plugin runs with the main hook alone.

### From event to decision

1. `hooked` runs inside the game's native call. Calling natives there isn't safe. It only copies the call into a queue
   of 512. Rewards and neutral events go straight on to the game. Penalties are held.
2. The plugin's script fiber (`scriptMain`) empties the queue in its next frame. `judge` calls `exemption`, which looks at
   the victim with natives.
3. If the penalty counts, `handBack` calls the same native again, with `g_replayer` set to its thread. The game then scores it itself, with
   its own rules. The final amount isn't always the weight, so don't add points yourself.
4. If it doesn't count, nothing is called. Both outcomes are noted with `rememberDecided` for the partner's copy.

The game runs its scripts on several threads, also while the plugin's own fiber runs (ViceHook's `main.h` says so). `g_lock` guards
both queues, `g_counted` and `g_decided`. Take the time inside it when you compare with a time another thread wrote: taken before, it can be the older one, and
the difference is then 49 days. Hold it for a few copies only: never around a native, a `WAIT` or the game's own function.
If it is full, the penalty goes through unfiltered and the log says so.

### Order of the rules in `exemption`

1. No victim: it counts.
2. The victim is gone or isn't a ped: only the memory of riders (and of cops, with ACAB on) can free it.
3. A rider, with "Bikers are free" on: free, even if dead.
4. Alive, with "Snitches only" off: free.
5. Alive, and on the phone now or within 2 minutes: free.
6. A cop, with ACAB on: free. A cop is anyone in relationship group `COP` (`0xA49E591C`).
7. Anything else counts.

The event can't tell these cases apart. From reading the game's scripts: they have no special case for a snitch, and only two
events are for riders. So the mod decides by the victim, not by the event.

### Whole-tier drops

Four events have weight 0 but take away a whole tier: `6D9937B9`, `2EA3ED76`, `414F429C`, `A884AB67`. One was seen five
seconds after a dropped non-lethal hit. They only count if a penalty counted for that character in the last 5 minutes. What
triggers them isn't known.

### The partner's copy

When Jason and Lucia are together, the game sends the same event for the other one 0.04 to 0.16 s later, through the
amount path. `hooked2` drops one copy for each dropped penalty, if it comes within 1 second. Other calls pass.

If one penalty counted and another of the same event was dropped within that second, the first copy is taken for the counted
one's, whichever came first. In four logs none of 100 dropped penalties was ever copied, against 67 of 122 counted ones, so the
game probably only copies what it scored itself. If a test in game confirms that, all of this can go.

### People nearby

A rider who was knocked off, or a snitch who put the phone away, must still be known when the next hit comes. `watchPeds` keeps
three memories of 256 peds: riders, cops, callers.

- It lists people with an itemset and `_GET_ENTITIES_NEAR_POINT`. It doesn't use ViceHook's `worldGetAll`: that copies the
  whole ped storage each time, and it returned -1 under VISE 0.9.7. VISE 1.0.0 has it, but there one call took 20 to 120 ms. Don't go back to it.
- It looks at no more than 6 people a frame, and stops after 0.1 ms.
- When natives are slow (over 0.04 ms a person) it changes from `kQuick` (150 m, new list after 0.5 s) to `kSlow` (90 m, 1 s,
  0.2 ms a frame).
- Bikes are known by the 64-bit model key (`kRiderModels`, 28 models). The SDK's `Hash` cuts it to 32 bits, so
  `modelKey` calls the native itself.

### A loaded save

There is no event for it. If a score changes more than 2 seconds after the last event, the plugin assumes a save was loaded and
clears the times at which penalties counted (`saveLoaded`). Not while an event that went through is still waiting in a queue: that one may be what changed the score. One that is held, or was
dropped, can't be.

### Kerosene's Off switch

Both hooks ask `kerooff::isOff()` themselves, so it counts from the next call on: they pass everything on and queue nothing. The hooks stay in. The script notices a
moment later (`switchedByKerosene`), watches nobody while it's off, and forgets what counted before: another save may have been loaded meanwhile.

## Build

Needs Visual Studio 2022 Build Tools with the x64 C++ tools. `build.bat` calls `vcvars64.bat` at the default Build Tools path;
change that line for another edition.

- `build.bat` makes `build\FairProfile.asi`.
- `build.bat measure` also logs the cost of a frame every 10 seconds. Don't release that build.

## Tests

**This repo has no tests.** The maintainer has two private ones:

- An offline test. It includes `fairprofile.cpp`, links a fake `ViceHook.dll` and builds a fake game image in memory. It covers
  the hooks going in and out, another mod's hook on top or just before, unknown builds, four threads sending penalties at once, all 128 mixes of switches and victims, the partner's
  copy in every order, a penalty that counts while another is judged, a loaded save against an event that is still waiting, Kerosene's Off, taking the hooks out 300 times while three threads call them, the settings file, a folder with non-Latin letters, and natives that take 25 us.
- A plugin for the running game. It submits real penalties for chosen people and compares the score with what it should be.

If you change the hooks or the rules, write tests like these first. They could be added to the repo.

### In-game checklist

Use a copy of a save. The tests lower the score. `FairProfile.log` shows every decision.

1. The log says `hooked the scoring function ... and the amount path too`, and `ViceMenu page: added`.
2. Defaults, without an INI: a hit on someone not on the phone counts. Someone on the phone is free. A kill counts, also of
   someone on the phone.
3. A biker is free: riding, thrown off first, and killed.
4. ACAB off: a killed cop costs points. On: nothing.
5. Snitches only off: anyone who survives is free.
6. Bikers are free off: a biker counts.
7. Each switch in ViceMenu and in Kerosene: it is saved, and the other menu follows.
8. Change the INI while playing: a message appears within about 10 seconds.
9. Jason and Lucia together: a dropped penalty reaches neither. A counted one reaches both.
10. Reload the plugins (Insert in ViceHook): `hooks taken out`, then hooked again.
11. The frame cost in a busy street, over several starts of the game (see Performance).

## Files it writes

All next to the `.asi`.

| File | Format |
|---|---|
| `FairProfile.ini` | Section `[FairProfile]`: `acab`, `snitches_only`, `bikers_free`, each `yes` or `no`. `1`, `true` and `on` also mean yes. |
| `FairProfile.log` | Text, always added to, never shortened |

- `FairProfileEvents.txt` is only read, and only if it exists. Lines are separated by tabs, as in the repo's copy. A line replaces
  or adds one event. Broken lines are skipped.
- The INI is checked every 10 seconds, and every second while another window is in front.
- A file that can't be opened, or has none of the lines, is looked at again: another program may just be writing it. A menu choice that couldn't be saved (`unsaved`) is
  tried again every time the file would be looked at, unless the file has a new value for it.
- The file is held open while its lines are read (`readLines`), so no other program can take it in between.
- Missing lines are added at the start, so files from older versions show new settings.

## Launchers and script hosts

- The `.asi` imports `ViceHook.dll`. Version 0.10.1 is the minimum. Newer functions must be looked up with `GetProcAddress`.
- **ViceMenu:** the page needs ViceHook 0.12 or newer. Older ones only have the INI.
- **Kerosene** finds the plugin through three exports at the end of `menu_switch.h`. It may ask for a setting before the script
  has started, so `settingGet` reads the file itself. Its items may only be changed on its own fiber. That is why a change waits in
  `g_keroWant` until the next tick.
- **VISE** has its own ViceHook bridge. The `.asi` goes into `plugins`, not `mods`.
- 0.5.3 was tested in game on VODKA with VISE 0.9.9: 27 checks of the switches with people, cops and riders, alive and dead, all right, and six
  reloads without a fault. On larp-more-better with VISE 0.9.9: 21 cases right, 0 wrong, one reload (people, cops, bikers; not tried there: people on the phone, cops with ACAB on). 
- Again on 2026-12-25, VODKA 0.9.2, Kerosene 0.15.0, together with our other mods. VISE 1.0.0: 14 cases right, 0 wrong, one reload.
  ViceHook 0.34.0 without VISE: 18 right, 0 wrong, one reload. On both, people on the phone who survive a hit weren't around to test.
- 0.5.4 on 2026-12-26, VODKA, copy of a save. Kerosene 0.15.0 with ViceHook 0.34.0: update from 0.5.3 while playing with the settings kept, 24 cases right, 0 wrong (12 not possible:
  mostly nobody riding), off and on in Kerosene, still off after a reload and after a restart. Kerosene 0.13.5 with ViceHook 0.15.0: start, off, reload, on. That penalties count
  as in the game while it's off, and two at the same moment, was only tested offline.
- 0.5.4 again the same day, copies of a save, with our other mods and three to four plugin reloads each, off and on in Kerosene. VODKA with ViceHook 0.35.0 and
  Kerosene 0.15.0: 35 cases right, 0 wrong. larp-more-better 0.8.1 with VISE 1.0.1 and Kerosene 0.15.0: 21 right, 0 wrong. VODKA with VISE 0.9.9 and Kerosene 0.13.1: 26 right, one
  not counted as a result: the person on the phone was removed by the game at the moment of the hit ("victim gone"), and such a penalty counts.

## Performance

- 0.5.1 cost 2.4 to 5.2 ms a frame in some starts of the game, with hitches of 15 to 39 ms. It made about 1,000 native calls in one
  frame, four times a second.
- Under ViceHook 0.31 one native takes 1 to 25 us, depending on that start of the game. The cause is a memory check inside
  ViceHook ([issue 99](https://github.com/0x000NULL/vicehook/issues/99)).
- 0.5.2 measured 0.02 to 0.03 ms on a fast start and 0.15 ms on a slower one. The offline test gave 0.12 ms with 25 us natives.
- 0.5.3 on 2026-12-25: 0.02 to 0.05 ms a frame on VISE 1.0.0 (most 0.84 ms in one frame), 0.12 ms on ViceHook 0.34.0 in a slow start, with 19 to
  22 us a native (most 0.76 ms).
- 0.5.4 on 2026-12-26, ViceHook 0.34.0 and 0.15.0: 0.06 to 0.12 ms a frame, 7 to 9 ms once at the start, when it hooks.
- Rule: spread every loop over people across frames, and stop by time, not only by count. One quick run proves nothing.

## Known limits

- A score changed by another mod's menu looks like a loaded save. A whole-tier drop in the next 5 minutes can then be forgiven.
- When VISE reloads the plugins, penalties held in that one frame are let go, and one itemset is never freed.
- After loading a save within two seconds of an event, with an event before the next look at the scores (a second), or one with the same scores, a whole-tier drop in the next 5 minutes can count
  for what happened before the load. People seen as bikers, callers or cops are remembered over a load too (two minutes).
- Someone who starts a call and is hit before the plugin looked at them (up to a second; longer in a crowd with slow natives) can count, if the call is over
  by then. The same for a biker who was thrown off that soon. A biker is remembered for up to 150 seconds, not 120.
- 100 events in one frame can take about 25 ms. Never seen in play.
- Penalties with an amount given by a script aren't filtered, except the partner's copy.
- Undercover or story cops outside the `COP` group count as civilians.
- The whole-tier rule never came up in a game test. Unverified.
- Only build 1.0.2.1 was ever tested.

## Traps

- Don't call natives inside `hooked` or `hooked2`.
- ViceHook runs the unload handler on the script thread, natives allowed. **VISE runs it on a thread of its own while the game goes on,
  refuses natives there and frees the DLL right after.** `decideRest` tries whether natives work (ViceHook's scripts can change threads, so the thread id says nothing). Writing all 16 bytes back at once
  isn't enough (VISE 1.0.0 runs it on the script thread too, by its notes; older ones are still around): the processor reads the jump and its address separately, and the offline test crashed on that. `writeCode` therefore puts
  a jump to itself at the door first, then the rest, then the door. Both hooks go in and out that way.
- The DLL may only go when nobody is in a hook: `takeOut` waits for `g_inside` to be 0. If that takes too long, the plugin stays in memory.
- An exception while hooking or while deciding the last penalties must not leave a jump behind: both are guarded, and `takeOut` runs after.
- Kerosene notices only once a second that an addon's DLL is gone, and calls its tick until then (seen in game on VISE 0.9.9: an access
  violation that Kerosene caught; it switches an addon off after a few). `menuSwitchLeave` takes the tick back before the plugin goes.
- Install the main hook first. An older version could leave the second hook in after a failed start; the next reload would have
  left a jump into unloaded code.
- Before taking a hook out, check that the jump is still ours. If another mod hooked on top, the plugin pins itself in memory and
  passes everything on (`g_off`). Fair Profile then needs a restart of the game.
- Never free the trampoline. A call may still be inside it.
- Use `files.h` for every file. ANSI paths broke the settings in folders with letters from other alphabets.
- Load the built-in events first. In 0.5.1 an old, partial override file replaced the whole table.

## Release steps

1. Change the version in `src/fairprofile.cpp`: the first line, the `loaded` log line, the start message and `kMenuMod`. In
   `README.md`: the version line, the zip name and Changes.
2. Run `build.bat` without `measure`, then the tests and the checklist, with that exact file.
3. Make `fair-profile-<version>.zip`. The maintainer's packaging script does this. It refuses a plugin that contains private paths,
   and writes a `.sha256` file. The zip holds only:
   - `vicemod.json`: `id` (`fair-profile`), `name`, `version`, `author`, `game_build` (`1.0.2.1`), `needs.vicehook` (`0.10.1`)
   - `asi/FairProfile.asi`
4. Release it on GitHub with the tag `v<version>`. For ViceHook's `install.bat`, a zip may hold only `vicemod.json`, `asi\`,
   `scripts\<id>\` and `data\`.
5. Never commit game files, saves or logs.

## Ideas dropped

- **Setting event weights to 0 in the tuning file.** It would apply to every use of an event, not only to snitches and riders.
  The file also sits in the same archive as the data Two-Car Garages changes.
- **Listing people with `worldGetAll`.** Too slow, and it doesn't work under VISE.
