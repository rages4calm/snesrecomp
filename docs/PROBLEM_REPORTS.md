# Problem reports

A player finds a bug on a phone, a Steam Deck or a computer you do not have.
With this on, they press one key, write what is wrong, and get **one zip** to
send you. You open it on your own computer at the same moment of the game.

## Turning it on in a game

```c
#include "problem_report.h"

static void report_extra(SnesReport *r) {       /* optional */
  char t[64];
  snprintf(t, sizeof t, "map %02X, party level %d", g_ram[0x1E], level());
  snes_report_add_text(r, "where.txt", t);      /* becomes game/where.txt */
}

static const SnesProblemReportTitle kReports = {
  .send_to = "Carl on Discord",                 /* "Send this one file to ..." */
  .extra = report_extra,
};
/* in SnesDesktopHostGame */
  .problem_report = &kReports,
```

That is all: no file to create, nothing for the launcher to do. The player gets

- a **REPORT A PROBLEM** row in the in-game settings menu (`settings_menu`),
  which works with a controller or on a phone;
- the key **F9** (`[KeyMap] ReportProblem`). A key `config.ini` already uses for
  something else stays with that;
- a **RECORD FOR REPORTS** switch, on unless the player turns it off
  (`[General] ProblemReports = 0`). Off, a report still holds the save state
  and the picture, not the seconds before.

The note can be typed, or picked with a controller, mouse or finger; five
buttons write a whole sentence. Reports go to `reports` in the game's data
folder, and only the newest ten stay. The last screen names the file and opens
its folder. On Android 10 and later it copies the file to Downloads and opens
the share sheet; on older phones the file stays in the app's own folder.

A match over the network cannot be reported from inside it.

## What is in the zip

| File | What |
|---|---|
| `report.txt`, `report.json` | the note, game, version, system, time |
| `picture.png` | the game's picture, without the menu |
| `state.sav` | a save state of the moment |
| `before.sav`, `inputs.txt` | 15 to 30 seconds earlier, and every button since |
| `clip/f000.png` ... | up to the last 3 seconds, every second frame |
| `settings.txt` | `config.ini` without names, paths, tokens or controller ids |
| `log.txt` | the host's log, with folders, the user name and IPv4 addresses removed |
| `game/...` | what the game's `extra` added |

Never the ROM. The states do hold a copy of the game's memory, so ask for
reports by private message, not as a public attachment. The last screen tells
the player so; `.note` puts another sentence there for a title that takes them
some other way. Nothing is sent by the game: the player sends the file.

The log and settings are cleaned by rule, so a detail nobody thought of could
still be in them. The note is the player's own words, unchanged.

## Opening one

```
python tools/open_report.py REPORT.zip                          what they wrote
python tools/open_report.py REPORT.zip --game GAME.exe          the moment itself
python tools/open_report.py REPORT.zip --game GAME.exe --before the seconds before, with their buttons
python tools/open_report.py REPORT.zip --game GAME.exe --check  no window: pictures of both
```

Give `--rom` when the game's folder has no `rom.cfg`. The game runs in a folder
of its own, so your saves and settings are untouched. On Windows, dropping a
zip on `tools/open_report.cmd` does the second line; it asks for the game once
and remembers it.

`--check` also says whether playing the buttons again ended with the same
memory as the player's. If not, `state.sav` is still exact; the replay differs
when the game was built from different code, or when something other than
buttons changed the game (a cheat, a setting, a script).

Save states open across systems: every saved structure was compared between the
Windows x64 and Android arm64 compilers and has the same layout (Linux and macOS
follow the same rules as Android). A state from a build with the other
DSP-1 choice (`docs/DSP1_IMPLEMENTATIONS.md`) is refused, as always.

## Cost

Super Mario World on a desktop CPU, unpaced, four runs each way: 0.7% (about
0.01 ms a frame). Memory: up to 24 MB of pictures and two save states (1.2 MB
each there). Recording never changes the game: every frame's memory was the same
with it on and off. Nothing is written to disk until the player saves a report.
Not measured on a phone.

`SNESRECOMP_PANEL_SCRIPT` drives the panel in a headless run (`K<code>` types
a character); see [Title UI hooks](TITLE_UI_HOOKS.md).
