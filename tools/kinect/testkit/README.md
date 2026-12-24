# Kinect test kit

Small tools for testing Kinect titles on Linux: record what the Kinect sends, play it back to two builds, and see what differs. The guide is [docs/kinect-testing.md](../../../docs/kinect-testing.md); read it first, above all the part about recordings, which show your room and everybody in it.

Each tool says how it is used with `--help`.

| Tool | What it does |
|---|---|
| `record.sh` | Records the Kinect's pictures while a title runs. Warns, asks, and checks the disk first |
| `run-title.sh` | Runs one title for a set time, off screen or in a window, on a new storage folder, with a recording, the real Kinect, an empty room, a scripted controller or none of them |
| `stand-in.cc`, `stand-in-body.h` | Makes a recording with a drawn person in it, for testing with no Kinect and nobody in the room |
| `example-moves.txt` | What a drawn person's hands do, explained |
| `compare.sh` | Runs the same thing on two or more builds in turns, then reports |
| `report.py` | The report by itself, for any run folders |
| `guard.sh` | Runs a test and stops it when a command of yours says so or a program starts |
| `lock.sh` | One Kinect, one run at a time. The tools above use it by themselves |
| `pad-hold.c` | Holds every game controller for one program, so that what is behind its window hears nothing |
| `kinect-light.c` | Sets the light on the Kinect's front, for after an emulator that was killed |
| `example-input.txt` | A scripted controller's file, explained |

## What they need

- Linux with `bash`, `python3` (nothing beyond its standard library) and util-linux (`flock`, `setsid`).
- To run off screen: [gamescope](https://github.com/ValveSoftware/gamescope) and `bwrap` (bubblewrap).
- To build the C files: `cc -O2 -Wall -o pad-hold pad-hold.c` and `cc -O2 -Wall -o kinect-light kinect-light.c -lusb-1.0`.
- To build the drawn person: `c++ -std=c++20 -O2 -Wall -o stand-in stand-in.cc`. It needs nothing else, and works on macOS too.
- For the scripted controller and the profiles made for a run: a build with the `[Test]` commits this kit comes with. Without them the tools say what is missing.

## Not tried yet

The tools were tried off screen, with a scripted controller in the Avatar Editor and with a drawn person in 4D5308C9 and 58410B79. Not tried yet in this form: recording from a real Kinect, comparing two different builds, and running in a window. If one of them fails for you, that is worth an issue.

Everything the kit writes goes to `kinect-tests` in your home folder, or where `KINECT_TESTS` says, readable by you alone.

The kit has no games, no system files and no recordings, and none may be added to it.
