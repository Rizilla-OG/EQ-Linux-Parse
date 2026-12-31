# EQ-Linux-Parse

[![Build](https://github.com/Rizilla-OG/EQ-Linux-Parse/actions/workflows/build.yml/badge.svg)](https://github.com/Rizilla-OG/EQ-Linux-Parse/actions/workflows/build.yml)

A log parser and overlay for **EverQuest** that runs natively on Linux. It reads the
log EverQuest writes while you play and gives you damage, healing and tanking meters,
an overlay that sits on top of the game, trigger alerts that talk to you, timers for
your buffs and the mobs' spells, and a history of every fight you've had.

It works on Live and the TLP servers, alongside EverQuest running under Proton or Wine.

![EQ-Linux-Parse: the main window with the DPS meter and alert overlays](docs/assets/img/hero.jpg)

**[Website](https://rizilla-og.github.io/EQ-Linux-Parse/)** ·
**[Wiki](https://github.com/Rizilla-OG/EQ-Linux-Parse/wiki)** (setup and guides) ·
**[Discussions](https://github.com/Rizilla-OG/EQ-Linux-Parse/discussions)** (questions, ideas, trigger packs)

*Every name in the screenshots comes from a made-up demo log (`docs/demo/`).*

## Why this exists

If you play EverQuest on Linux, you've probably tried to get EQLogParser or GINA going
under Wine. The meters usually work after some fiddling. The parts you actually want
on a raid night are the hard part: an overlay that stays on top of the game without
stealing your clicks, and triggers that speak out loud. Those need .NET, Windows
speech voices, and window tricks that Wine only half supports, and getting all of it
working at once, then keeping it working after an update, takes a lot of patience.

EQ-Linux-Parse skips all of that. It's a native Linux program: the overlay is a real
always-on-top window that lets clicks through when it's locked, speech comes from
Piper (natural) or espeak-ng, and sounds play through PipeWire. It reads the same
trigger packs your guild already shares, so you don't have to start over.

## What it does

**Meters**
- Damage, healing and tanking for every fight, with each player's abilities a click
  away. Melee and its crits, flurries and ripostes; spells, DoTs, damage shields, heals
  and overhealing; misses, dodges, parries, blocks; deaths and resists.
- Every mob gets its own fight, so a boss never gets mixed in with the trash around it.
- Pets' damage counts for their owners, while the hits a pet takes and its deaths stay on
  its own row. Warders are known by name, and any other pet is picked up the first time its
  owner does `/pet who leader`. It's remembered for good after that. Until then a summoned
  pet shows as "Name (pet)", not as a player. A charmed mob counts for whoever charmed it.
- Classes are worked out from the spells people cast (and songs, backstabs, `/who`...),
  then shown as colors and tags. Set **Class tags** to **Icons** (Settings > General, or the
  Overlay menu) and EverQuest's own class picture sits beside the tag: still in the main
  window, moving in the overlay. The pictures are read from your own EverQuest folder; none
  of EverQuest's art comes with EQ-Linux-Parse. No picture, and you get the text tag.
- Ctrl- or Shift-click fights to see them as one parse. DPS only counts the time spent
  fighting, and a fight's clock starts at the first hit on the mob, so the walk between
  pulls and the pull itself don't drag it down. As in EQLogParser, **DPS** is over each
  player's own fighting time and **SDPS** over the whole fight; the overlay shows either.
- Harm Touch, Mana Burn and Life Burn are marked by the name (HT, MB, LB), and a player's
  breakdown counts Ripostes, Flurries, Rampages, Double Bow Shots and the rest.
- The numbers are checked line by line against EQLogParser's, on real logs.

| Healing | Tanking |
|---|---|
| ![Healing](docs/assets/img/healing.png) | ![Tanking](docs/assets/img/tanking.png) |

**Digging into a fight**
- **Charts** of damage, healing or damage taken over a fight, and hit sizes.
- **Timeline** of every spell, song, discipline and death, player by player.
- **Hits & deaths**: who died, what killed them and the 20 seconds before it, and failed
  feign deaths for monks (a mob's mass feign doesn't count), and who broke a mez ("Mez broken: Bob 2").
- **Casts**: who cast what and how often, and what got interrupted or fizzled. **Mobs** shows the
  same for the mobs, so you can see whether the boss's heals were stopped.
- **NPCs** (each mob's avoidance, resists, who hurt it most, and which of
  your spells by resist type landed or got resisted).
- **Disciplines**: everyone's, how long each was up and their DPS while it was, as green
  bands on the DPS chart too.
- **Fight replay**: play a fight back second by second at up to 10× speed. See the meter
  as it was then (by player or by ability: "Punch (Melee)", "Arc of Storms (DD)"), who cast
  what and when, and what each player did every second. You can jump to each death, boss
  cast or one of your disciplines.
- **Damage kinds**, grouped like EQLogParser: melee, direct damage, DoT, proc, bane, damage
  shield, reverse damage shield. A player's breakdown shows each and can add them up by kind,
  plus how much of the fight they spent swinging.
- **Export replay**: save a replay as one web page anyone can open in a browser, offline,
  with nothing to install. Good for dropping in Discord.
- **Fight report**: save one fight, or a whole night picked together, as one web page: damage,
  healing and tanking with charts and breakdowns, casts and interrupts, and every death with the
  20 seconds before it. Opens in any browser, offline.
- **Post to Discord**: the fight's damage table as a picture, to your parse channel's webhook.
- **By raid group**: damage, healing and tanking added up by raid group, each opening to its
  players. `/who raid` in game (or `/outputfile raidlist`) tells it the groups.
- **Knows who's who**: players, pets and one-word mobs are told apart from the log; right-click a name
  to fix one by hand.
- **Best second and busy time**: the most anyone did in one second, and how much of the fight they
  were at it.
- **Zone picker**: one zone's fights, or the whole night there as one parse.
- **By pull**: one row in the fight list for a boss and its adds; the arrow shows each mob.
- **Search** the fight list by mob name, then "kills" to combine every kill of one boss.
- A **log window** with chat by channel, a search of the whole log, loot, `/random` rolls, and your
  coin splits added up by mob, zone or day.
  Right-click any line to make a trigger from it.

| Fight replay | An exported replay in a browser |
|---|---|
| ![Replay](docs/assets/img/replay.png) | ![Exported replay](docs/assets/img/replay-export.png) |

| A fight report in a browser | Casts, interrupts and fizzles |
|---|---|
| ![Fight report](docs/assets/img/fight-report.png) | ![Casts](docs/assets/img/casts.png) |

**Overlays**
- A small see-through DPS meter on top of the game. Lock it and your mouse goes
  straight through to EverQuest. It disappears between fights.
- An Alerts window for trigger text and timer bars, extra named alert windows ("Raid
  calls"), and floating combat text.
- A Discord voice window: the avatar and name of whoever is talking in your voice
  channel pop up over the game. Needs the Discord desktop app.
- **Discord Rich Presence**: your Discord profile shows your character, class and a line
  you pick: average DPS or heals over your last 30 fights, the zone, this fight's DPS or
  your own text, with the mob in front while you fight.

**Triggers and timers**
- Triggers in the same style as GINA and EQLogParser: plain text or regex, codes like
  `{S}`, `{N>=50}` and `{TS}`, text on screen, speech, sounds, countdown timers with
  warnings, variables and conditions, even Discord webhooks.
- **Import** EQLogParser packs (`.tgf`) and GINA packages (`.gtp`) as they are, and EQ Nag
  shares (`.nag`).
- Buff timers are triggers, as in EQLogParser: the **Buffs** tab of the trigger editor makes one
  for any buff in the game's spell file (a bar as long as the spell lasts, a "fading" warning, ended
  by the wear-off line or your death), so they can be changed, shared and exported like any other.
  Buffs already up get their bars back after a restart; the bars can be hidden while the warnings still speak.
- A **melee range coach** says "too far" when your swings keep failing for range.
- Your own spells on other people and mobs get bars (one per target), "worn off" alerts and recast timers.

![The trigger editor](docs/assets/img/triggers.png)

**Things other parsers don't do**
- **Spawn timers** that learn each named's respawn from your kills.
- **Experience and AA rates**, and when your next AA should come.
- A **raid night report**: attendance (who joined and left when, linkdeads), loot by kind
  (given, off raid targets, rolls), `/random` rolls, kills and deaths, on one page. Paste it
  into Discord or post it to a webhook as one message with a .txt file per part. If you
  camp or crash and come back within 30 minutes, the raid carries on; a raid roster dump
  (`/outputfile raidlist`) fills in whoever was in before you joined.
- **Raid records**: the fastest kill and top DPS on every raid target, from a built-in list
  of 412 raid targets, Classic through Seeds of Destruction.
- A **death recap** that pops up when you die.
- **Personal bests** on every named, shown live while you fight it.
- **Boxing**: your triggers run on your other characters' logs too, and their fights
  can join your parse, each counted from their own log.

## Install

**We recommend building it yourself.** It only takes a minute or two, and it's good Linux
practice not to run programs you didn't build or can't check, from us or anyone else.
The whole source is here to read.

You'll need a C++17 compiler, CMake 3.20 or newer, and the development packages for
SDL3, PCRE2, zlib, libzip and X11 (libX11, libXext). On Arch or CachyOS:

```sh
sudo pacman -S --needed cmake sdl3 pcre2 zlib libzip libx11 libxext
git clone https://github.com/Rizilla-OG/EQ-Linux-Parse
cd EQ-Linux-Parse
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/eqlp_tests tests/fixtures      # optional: run the tests
./build/eq-linux-parse
```

**Or the quick way:** download `EQ-Linux-Parse-x86_64.AppImage` from the
[releases page](https://github.com/Rizilla-OG/EQ-Linux-Parse/releases). Check it against the
SHA-256 checksum in the release notes, then run it:

```sh
sha256sum EQ-Linux-Parse-x86_64.AppImage     # compare with the release notes
chmod +x EQ-Linux-Parse-x86_64.AppImage
./EQ-Linux-Parse-x86_64.AppImage
```

It's a single file with everything inside, and it runs on nearly any distro from the last few years
(it's built on Ubuntu 22.04). It's **beta** software for now.

**Arch, CachyOS, Manjaro and friends:** an AUR package is ready to go, and will be published once the
AUR reopens after its malware incidents. Until then, `tools/update_install.sh` builds the same
package from this source and installs it with pacman (menu entry included; `sudo pacman -R
eq-linux-parse` removes it).

Dear ImGui is included in `thirdparty/imgui`, unmodified. To make the AppImage yourself, install podman
and run `tools/make_appimage.sh`.

The [wiki](https://github.com/Rizilla-OG/EQ-Linux-Parse/wiki/Installation) has more,
including other distributions.

## Automatic builds

Every change pushed here is built by [GitHub Actions](https://github.com/Rizilla-OG/EQ-Linux-Parse/actions/workflows/build.yml)
(the badge at the top shows how the last one went). Each build:

1. builds SDL3 and EQ-Linux-Parse inside Ubuntu 22.04, the same way `tools/make_appimage.sh` does;
2. runs the whole test suite;
3. packs the AppImage and keeps it with that build, so you can try the newest code without building it.
   Open a run on the [Actions page](https://github.com/Rizilla-OG/EQ-Linux-Parse/actions/workflows/build.yml)
   and download it under **Artifacts** (you need to be signed in to GitHub).

When a version is tagged (like `v0.1.1`), the same build puts the AppImage and its SHA-256
checksum on that version's [release](https://github.com/Rizilla-OG/EQ-Linux-Parse/releases).
The workflow is `.github/workflows/build.yml`, and it's short enough to read.

## Getting started

1. Type `/log on` in EverQuest.
2. Start `eq-linux-parse`. It finds your newest log in Steam's EverQuest folder on its
   own; **File > Open log...** picks any other. It reads the last 128 MB of your log
   when it starts, which takes about two seconds.
3. Play EverQuest windowed or borderless so the overlays can sit on top of it.
4. Drag the overlays where you want them, then choose **Overlay > Lock in place**.

Every setting lives in **File > Settings...**. On Wayland desktops the app quietly uses
XWayland for its windows, because Wayland doesn't let a window stay on top or place itself.

### A voice for your alerts

The first time you start it, a short setup window offers to download **Piper** (a natural
voice) for you in one click, about 90 MB. You can open it again any time from **File > Setup**,
or run `eq-linux-parse --fetch-voice`. To do it by hand instead:

- **Piper** sounds natural. Download `piper_linux_x86_64.tar.gz` from
  [rhasspy/piper](https://github.com/rhasspy/piper/releases) and unpack it to
  `~/.local/share/eq-linux-parse/piper`. Then grab a voice (for example
  `en_US-amy-medium.onnx` and its `.onnx.json`) from
  [piper-voices](https://huggingface.co/rhasspy/piper-voices) and put both in
  `~/.local/share/eq-linux-parse/voices/`.
  If Piper complains "Phonemes must be one codepoint", open the voice's `.onnx.json` and
  delete the keys longer than one character from `phoneme_id_map`.
- **espeak-ng** is tiny and robotic: `sudo pacman -S espeak-ng`.

Press **Say hello** in Settings > Voice to try it.

## Where your stuff is kept

| What | Where |
|---|---|
| Settings, triggers, pets, classes, spawn timers | `~/.config/eq-linux-parse/` |
| Fight history (a file per day), log archives, Piper and voices | `~/.local/share/eq-linux-parse/` |
| Discord voice sign-in | `~/.local/state/eq-linux-parse/` |
| Discord avatars | `~/.cache/eq-linux-parse/avatars/` |

It's all plain text, so it's easy to back up or share.

Nothing leaves your computer: no accounts, no telemetry, no update checks. The only
exceptions are a webhook you set up yourself and the Discord features you turn on.

## Command line

```
eq-linux-parse [--log FILE] [--player NAME] [--import PACK] [--replay N]
               [--shot DIR] [--fight N] [--fights 1,2,3] [--day YYYY-MM-DD] [--zone NAME]
               [--tab N] [--person NAME] [--records] [--report-text]
```

`--shot DIR` draws every window to PNG files without opening them (that's how the
screenshots are made). `--report-text` prints the newest night's raid report. `eqlp_dump LOG` prints every fight in a log as text. The
[wiki](https://github.com/Rizilla-OG/EQ-Linux-Parse/wiki/Command-Line) lists every option.

## Thanks

- [EQLogParser](https://github.com/kauffman12/EQLogParser) by kauffman12. Its feature set
  was the bar to reach, and its trigger format and GINA mapping are what this follows. Its
  results on the same logs are what the parsing is checked against, line by line.
- [GINA](https://eq.gimasoft.com/gina/) by Gimasoft, for the `.gtp` trigger format and
  the timers, spoken alerts and shared packs raiders have relied on for years.
- [EQ Nag](https://github.com/guildantix/eq-nag) by guildantix, for the `.nag` trigger format
  and how its triggers behave, read from its source.
- [Discover](https://github.com/trigg/Discover) by trigg, for showing how a Linux overlay
  signs in to Discord's voice RPC.
- [EQProgression](https://www.eqprogression.com), whose raid guides gave the list of raid
  targets, Classic through Seeds of Destruction ([Allakhazam](https://everquest.allakhazam.com)
  for Legacy of Ykesha).
- [Dear ImGui](https://github.com/ocornut/imgui), [SDL](https://libsdl.org),
  [PCRE2](https://www.pcre.org) and [Piper](https://github.com/rhasspy/piper).
- @flarisk7513, for the raid logs that the parser and the raid tools were tested
  against.

EverQuest is a trademark of Daybreak Game Company. This project isn't made or endorsed
by Daybreak.

## License

MIT, see [LICENSE](LICENSE). Dear ImGui (in `thirdparty/imgui`) is MIT licensed too.
