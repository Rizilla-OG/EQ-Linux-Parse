# EQ-linux-parse

A native Linux log parser for **EverQuest** (Live and TLP servers). It follows your
`eqlog_<Name>_<server>.txt` as you play and shows damage, healing and tanking per
fight, an on-top overlay, GINA/EQLogParser-style triggers with speech, timers for
mob spells and buffs, and a history of every fight.

Written in C++ with SDL3 and Dear ImGui. Runs next to EverQuest under Proton or Wine.

![Damage](docs/screenshots/main-damage.png)

*Screenshots use a made-up demo log (`docs/demo/`); every name in them is invented.*

**[Website](https://rizilla-og.github.io/EQ-Linux-Parse/)** · **[Wiki](https://github.com/Rizilla-OG/EQ-Linux-Parse/wiki)** (guides) · **[Discussions](https://github.com/Rizilla-OG/EQ-Linux-Parse/discussions)** (questions, ideas, trigger packs)

## Features

**Parsing**
- Melee (with crit, flurry, riposte, rampage... tags), misses, parries, dodges and blocks, spell
  damage, DoTs, damage shields (yours and mobs'), heals with overheal, deaths, resists.
- One fight per mob, ended by its death or 15 s of quiet; a boss is never mixed into the
  trash around it. While several mobs are being fought, the view combines them
  ("Overlord Vexxa +2").
- Pets count for their owners: warders by name, other pets once someone does
  `/pet who leader` (remembered for good).
- Player classes, worked out from the spells people cast (and songs, backstabs,
  frenzies, `/who`...), shown as colors and tags. Right-click a name to set it by hand.
- Single-word NPC names ("Bronus") are told apart from players.

**Views**
- Damage, Healing and Tanking tables with a per-ability breakdown for anyone you click.

  | Healing | Tanking |
  |---|---|
  | ![Healing](docs/screenshots/main-healing.png) | ![Tanking](docs/screenshots/main-tanking.png) |

- **Overlay**: a small see-through meter that stays on top of the game. Lock it and
  mouse clicks pass straight through to EverQuest.

  ![Overlay](docs/screenshots/overlay.png)

- **Fight history**: every fight is kept, one file per day. Pick a day, then Ctrl- or
  Shift-click fights to combine them; DPS is over the time actually spent fighting.

  ![Combined fights](docs/screenshots/combined.png)

- **Share**: *Copy for chat* puts a one-line summary on the clipboard, sized for EQ
  chat (`/rs` then Ctrl+V), in a format you can change. *Copy table* copies every
  column for a spreadsheet; *Copy image* copies the table as a picture.

**Detail views** (fights in the open log)
- **Charts**: damage, healing or damage taken per second across a fight, and a hit-size
  chart. **Timeline**: every spell, song, discipline and death per player.
- **Hits & deaths**: who died, what killed them and a 20 s recap; anyone's hit log.
- **Casts**: who cast what and how often. **NPCs**: each mob's avoidance, resists,
  taunts and what hurt it. Healing and Tanking breakdowns show who healed whom and
  who hit whom.
- **Log window**: chat by channel, a search of the whole log file, loot and `/random`
  rolls. **File > Archive old log** compresses the old part of the log.

**Alerts**
- **Triggers** in the GINA / EQLogParser style: plain text or regex with `{C}` `{S}`
  `{S1}` `{N}` `{N>=50}` `{TS}` codes, a required line before, text on screen, speech
  (Piper or espeak-ng), sound files, priorities, lockouts and countdown timers with
  warnings and early enders.
- **Import** EQLogParser packs (`.tgf`, `.tgf.gz`) and GINA packages (`.gtp`). A folder
  tree with on/off boxes, search, "find triggers for this zone", and *Test on my log*
  (every line a trigger would have fired on).

  ![Trigger editor](docs/screenshots/trigger-editor.png)

- **Mob spells, automatically**: any named mob that starts a spell is announced. The
  app learns how often each one casts from your log and shows a "next cast" bar.
- **Boxing**: run your triggers on other characters' logs too (Triggers > Characters),
  and add their fights to the parse, each from their own log.
- **Spawn timers** learned from your kills, **experience and AA rates**, a **raid night
  report** (copy or post to Discord), a **death recap** when you die, **personal bests**
  per named mob, and **recast timers** for your spells and disciplines.
  **Extra alert windows** for raid calls, **floating combat text**, trigger
  variables and conditions, and Discord webhooks.
- **Buffs**: "Aegolism fading" before a buff runs out, using EverQuest's own spell
  files, with the real length learned from your log (focus effects included). Your
  spells on others (mez, slow, buffs) get bars and "worn off" alerts.

  ![Alerts](docs/screenshots/alerts.png)

## Building

Needs a C++17 compiler, CMake 3.20+, and the development packages for SDL3, PCRE2,
zlib, libzip and X11 (libX11, libXext). On Arch / CachyOS:

```sh
sudo pacman -S --needed cmake sdl3 pcre2 zlib libzip libx11 libxext
git clone https://github.com/Rizilla-OG/EQ-Linux-Parse
cd EQ-Linux-Parse
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/eqlp_tests tests/fixtures      # optional: the test suite
./build/eq-linux-parse
```

Dear ImGui is vendored in `thirdparty/imgui` (unmodified, MIT licensed).

## Running

Start EverQuest with logging on (`/log on`), then start `eq-linux-parse`. It finds the
newest `eqlog_*.txt` in the usual Steam location
(`~/.local/share/Steam/steamapps/common/Everquest F2P/Logs`); **File > Open log...**
picks any other. On start it reads the last 128 MB of the log (EverQuest keeps
appending to one file forever), about two seconds.

**Overlays and Wayland.** The app runs through X11 (XWayland on Wayland desktops)
because Wayland lets a window neither stay on top nor place itself. Play EverQuest in
windowed or borderless mode so the overlays show over it. Use **Overlay > Lock in
place** once they're where you want them.

### Speech

*Triggers > Edit triggers...* has the voice picker and a *Say hello* button.

- **Piper** (natural voice): download `piper_linux_x86_64.tar.gz` from
  [rhasspy/piper releases](https://github.com/rhasspy/piper/releases) and unpack it to
  `~/.local/share/eq-linux-parse/piper`, then put a voice (for example
  `en_US-amy-medium.onnx` and its `.onnx.json` from
  [piper-voices](https://huggingface.co/rhasspy/piper-voices)) in
  `~/.local/share/eq-linux-parse/voices/`. Newer voice `.json` files list multi-letter
  phonemes the 2023 Piper binary rejects ("Phonemes must be one codepoint"); remove the
  keys longer than one character from `phoneme_id_map` and it works.
- **espeak-ng** (robotic, tiny): `sudo pacman -S espeak-ng`.

Sound files play through `pw-play` (PipeWire).

## Where things are kept

| What | Where |
|---|---|
| Settings, triggers, pets, classes, learned mob spells, buff choices | `~/.config/eq-linux-parse/` |
| Fight history (one file per day), Piper and voices | `~/.local/share/eq-linux-parse/` |

All are plain text.

## Command line

```
eq-linux-parse [--log FILE] [--player NAME] [--import PACK] [--triggers] [--replay N]
               [--shot DIR] [--fight N] [--fights 1,2,3] [--day YYYY-MM-DD] [--tab N] [--person NAME]
```

`--shot` renders the windows to PNG and quits (used for these screenshots).
`eqlp_dump LOG` prints every fight in a log as text.

## Thanks

- [EQLogParser](https://github.com/kauffman12/EQLogParser) by kauffman12: the feature set
  this parser matched, its trigger format and pack import, and its GINA mapping.
- [GINA](https://eq.gimasoft.com/gina/) by Gimasoft: the `.gtp` trigger package format,
  and the trigger ideas (timers, spoken alerts, shared packs) raiders know it for.
- [Dear ImGui](https://github.com/ocornut/imgui), [SDL](https://libsdl.org),
  [PCRE2](https://www.pcre.org), [Piper](https://github.com/rhasspy/piper).

## License

MIT, see [LICENSE](LICENSE). Dear ImGui (in `thirdparty/imgui`) is MIT licensed too.
