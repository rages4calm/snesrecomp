# Marks: from "that looked wrong" to a proven fix

For whoever tests a port. While playing, one key keeps the moment something
looks wrong. The same moment can then be played again on any build, so the mark
that shows the bug in the old build is also the test of the fix in the new one.

It works in every game built with this toolkit's desktop host; the game needs no
code for it. It is off for players: nothing creates the switch, and
`tools/package_game.py` refuses a release that contains it.

## Marking

Make an empty file `diagnostics/on.txt` beside the game's program, and start
the game.

| Key | What it does |
|---|---|
| **B** | Keeps this moment. "MARK 3" shows for a moment; play goes on. Works over the settings menu too |
| **N** | A line of text for the last mark (marks first when there is none yet) |
| **,** (comma) | A text about the last mark for a colleague or an AI agent, on the clipboard and as `mark-...-prompt.md` |

While marking is on the game does not see these three keys. A title that
handles them itself in `handle_event` comes first.

Each mark is one file, `diagnostics/mark-<date>-<time>-<n>.zip`, in the format of
a [problem report](PROBLEM_REPORTS.md#what-is-in-the-zip): a save state, the
picture, the last 3 seconds, and the game up to two minutes earlier with every
button since. `tools/open_report.py` opens it like a player's report. The note
of **N** is `mark-...txt` beside it; keep the two together.

`SNESRECOMP_MARKS=<folder>` switches marking on without the file and keeps the
marks there. `SNESRECOMP_MARK_AT=<frame>,<frame>` marks by itself, for headless
runs. A [Lua script](LUA_TCP.md) marks with `client.mark("what is wrong")`, so a
robot player leaves the same files a person does.

### Leaving marks out of a build

`-DSNESRECOMP_ENABLE_MARKS=OFF` builds a game without them: B, N and comma go to
the game, and neither `diagnostics/on.txt` nor the variables above do anything.
Players' problem reports stay. The default is `ON`. Use it for a game that must
not carry the keys at all, or that has marks of its own. CMake remembers the
choice per build folder, so a tester's copy with marks needs its own folder.

## Playing a mark again

```
python tools/replay.py MARK.zip --old OLD.exe --new NEW.exe --rom ROM --to FOLDER
```

Both builds play the same buttons, hidden and without sound. A player's report
works the same way, and so do released builds. The last line is the answer:

| Answer | Meaning |
|---|---|
| `only the picture differs` | The game did the same on every frame. The change is in the drawing and nowhere else |
| `the game parts at frame N` | The game itself went another way there; both sides are listed. The buttons may not fit any more after it |
| `nothing differs` | The bug is not in these seconds, or both builds have it |

`FOLDER/compare.png` shows the old picture above the new one where they differ
most. It also says whether each build **plays as recorded**: the recording has a
check of work RAM for every second. A build that leaves the recording long
before the moment has not shown you the bug.

```
python tools/replay.py MARK.zip --new GAME.exe --rom ROM --to FOLDER --middle
```

runs one build in 4:3 and wide at the same time. The middle of the wide picture
must be the console's own, dot for dot.

What the replay cannot know: buttons after the moment (those held there stay
held), and anything besides buttons that changed the game, such as a cheat.
After a state load, a rewind, a reset or a script's write to memory the two
minutes start again.

### What a game can add

`--title FILE` names a JSON file for what differs between games. All of it is
optional.

```json
{
  "names": "names.txt",
  "scratch": [["1E00", "2000"]],
  "settings": {"Gameplay.KeysShown": "3"},
  "env_prefix": "MYGAME",
  "shapes": {
    "4:3":  {"width": 256, "settings": {"Widescreen.Enabled": "0"}},
    "21:9": {"width": 448, "settings": {"Widescreen.Enabled": "1", "Widescreen.Shape": "21:9"}}
  }
}
```

- `names`: work RAM by name, one `hex-address hex-size name` per line, so that an
  answer reads `map 12>13` instead of `$0C99 12>13`. `scratch`: addresses not
  worth showing, such as the stack.
- `settings`: `Section.Key` values for every run, for example to hide a message.
- `shapes`: the picture shapes `--shape` and `--middle` can name. Without it they
  are `4:3` and `wide`, which set `[Graphics] Widescreen`.
- `env_prefix`: the title's environment variables, left out of the runs.

For the place in the game, add it to the zip from the title's
[`extra`](PROBLEM_REPORTS.md#turning-it-on-in-a-game) function.

## Keeping a fixed mark as a check

```
python tools/marks.py --store FOLDER --rom ROM add door MARK.zip --exe FIXED.exe --covers src/widescreen.c
python tools/marks.py --store FOLDER --rom ROM run --exe NEW.exe --since v0.5.7
```

`add` keeps the mark and the fixed build's pictures; look at them once. `run`
plays the marks again and says `right`, or `CHANGED` with a picture. With
`--since` it plays only the marks whose files changed since that version.

## Keep them private

Marks, replays and the store hold save states and pictures of the game. Keep
them out of git and send them only by private message.

## Credits

Built from Breath of Fire II's playtest keys and robot tools
([rages4calm/BreathOfFire2SNESRecomp](https://github.com/rages4calm/BreathOfFire2SNESRecomp)).
Proving a fix with the report itself is an idea from Lejiww's
[Triforge](https://github.com/Lejiww/Triforge); none of its code is used.
