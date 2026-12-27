# Testing Kinect: record, replay and report

How to check your own setup, make a log, record a session and play it back, tell a real fault from an ordinary difference, and send a report that helps. What the Kinect support does and how to set it up is in [kinect.md](kinect.md). The tools are in [tools/kinect/testkit](../tools/kinect/testkit); each explains itself with `--help`.

**A recording shows your room and everybody in it, like a video.** Never put one where the public can see it.

## 1. Check your own setup

1. Power the Kinect from its own supply and plug it into a USB port of its own. It needs most of a USB 2.0 bus: a webcam or a light gun camera beside it can leave one of them without room.
2. Install the udev rule from [tools/kinect/51-kinect.rules](../tools/kinect/51-kinect.rules), then unplug the Kinect and plug it in again.
3. Start a Kinect title with `allow_nui_initialization` on. The log says `Kinect: camera opened` when the sensor was found.
4. Stand 2 to 3 m away with your feet in view and no strong sunlight on you or the floor.

If the camera opened and the title still doesn't find you, that is worth a report. If it didn't open, the log says why.

## 2. Make a log

The log is a text file beside the emulator's program (`xenia.log`), or where `--log_file` says. A new start writes over the old one, so copy it before you start again.

For a Kinect fault, add these to the command line, or set them in the title's config file:

| Setting | What it adds |
|---|---|
| `kinect_timing_log=FILE` | when each frame passed each stage (CSV, times only) |
| `kinect_skeleton_log=FILE` | the joints of each player the title tracks (CSV, positions only) |
| `log_kinect=true` | every request a title makes of the camera, in full |

**`log_kinect` also saves pictures**: a few raw frames of what the camera sees, every 10 seconds, as `kinect_*.raw` in the `cache_host` folder. Delete those, and never send them along. The log itself holds no pictures, with or without it.

### What the Kinect lines mean

A line starts with its level (`!` error, `w` warning, `i` information), then the frame number after `f:`, then the thread. In the text below, N stands for a number.

| Line | Meaning |
|---|---|
| `Kinect: camera opened` | The sensor was found and may be used |
| `Kinect: no Kinect for Xbox 360 camera found, or no permission to open it (USB 045e:02ae needs a udev rule granting access)` | Not plugged in, no power, or the udev rule is missing |
| `Kinect: can't claim the camera: ...` | Another program has it |
| `Kinect: calibration: projector N cm, ...` | The sensor's own calibration was read, which its depth is worked out with |
| `Kinect: depth and color stream started` | Pictures are on their way to the title |
| `Kinect: titles hear the ...` | Where voice comes from |
| `Kinect: title asks 0xNN ... Answered: ... (honoured)` | A request of the title's and its answer. `honoured` was done by the sensor, `software` was done for it, `fixed` always gets the same answer, `dropped` was accepted and nothing was done. Each kind is shown the first times and when it changes |
| `Kinect: requests this run: ...` | How many of each, when the sensor stops (and once a minute before that) |
| `Kinect: title sends its face color settings now (change N): flags N, window N at N, N` | The title began taking pictures of a face (`face`) or stopped (`normal`), as it does for each player it enrolls or looks for by face. Between a `face` line and the next `normal` line each picture has one second, see [kinect-console.md](kinect-console.md#color-settings-0x23-0x24). The first line of a run only says which set the title began with. `other` means the request named neither set, or both |
| `Kinect: a color buffer has waited N ms for a frame (long wait N this session; ...). Color window ...` | With the face window on or asked for, the title has had no color for half a second. The rest says where color is held up: `sensor frames left out` counts frames that came but didn't fit the settings, and a view or exposure `on its way` means the color chip is still changing |
| `Kinect: color handed to the title after a wait of N ms (long wait N this session, ...). Color window ...` | A wait of over half a second has ended, with the window on or off. With the window on, a wait near a second can make a face check fail |
| `Kinect: no color frame for N ms ..., starting color again (time N this session). ...` | A warning: the color camera stopped sending whole frames, and its stream was started again. The counts after it tell a camera that sent nothing from one whose frames were damaged or left out |
| `XamNuiCameraElevationSetAngle(N): N to the sensor` | The title asks the motor to tilt to the first angle. The second is what was sent, with the sensor's own lean taken off |
| `XamNuiCameraRememberFloor: the camera is N mm above the floor and N degrees up by it, N by gravity` | The title found the floor. The two angles should be close |
| `XamApp: NUI identity match for N ...: ... answered N` | The title asked whose face it sees. The answer is a slot from 0 to 7, `FFFFFFFE` for nobody known, `FFFFFFFD` for can't tell yet |
| `NUI identity: tracking ID N is in slot N already` | A player signed in, and the title had learned their face by itself: that slot is now their profile's, and nothing is asked of the title. The line `slot N is now ...` comes next |
| `NUI identity: asking the title to enroll tracking ID N ...`, then `enrollment of tracking ID N finished: 00000000` | A player signed in whose face the title has in no free slot: it is asked to learn it. All zeros is success |
| `NUI identity: slot N is now N` | That player is signed in. **The long number is the profile's ID** |
| `NUI identity: the title's frames don't have tracking ID N as user N` | A player signed in, and half a second later the title still didn't have them as that user. Everyone was told all the same |
| `NUI identity: the title recognized N, user N, in slot N` | The title knew a face saved with a profile, so nobody was asked who they are |
| `NUI identity: N is no longer user N, slot N is free again` | That profile signed out, or was put at another place |
| `XamNuiIdentityGetSessionId from N` | The title's identity code asked for the session number. The address it asked from tells what it had just done: a title asks from the same few places each time |
| `XamUserNuiGetUserIndex(slot N): user N`, `XamUserNuiGetEnrollmentIndex(user N): slot N` | The title's identity code asked who holds a player slot (`nobody's` for no one), or which slot a user holds (`no slot`) |
| `XamApp: NUI data N read, version N, N bytes, room for N` | The title read its saved identity data, or a face saved with a profile. 0 bytes means there is none. **A long first number is the profile's ID** |
| `XamApp: NUI identity service operation N, N bytes in, ...` | What was read goes through the system on its way to being compared, once for its size (`size only`) and once for the data |
| `undefined extern call to N NAME` | The title called a system function the emulator doesn't have |
| `Unimplemented XAM message app=N, msg=N` | The same, for a message to the system |
| `==== CRASH DUMP ====` | The title crashed |
| `==== FATAL HOST CRASH: ... ====` | The emulator itself crashed |

Lines that could come many times a second are shown the first times (20 or 200 of them) and then one in 50 or 100, so a line missing late in a long log doesn't mean it stopped happening.

`WARNING: Imported kernel function NAME is unimplemented!` lines at the start only list what a title could call. They matter if a call follows.

## 3. Record

```
tools/kinect/testkit/record.sh --build ~/xenia/xenia_edge --title ~/games/game.iso \
  --name bowling --seconds 180
```

It says what it is about to do, asks, checks that the disk has room (about 22 MB for each second), and runs the title in a window for you to play. The recording is `kinect-tests/recordings/bowling.kinrec` in your home folder: depth, color, and the angle the motor was at. It holds no sound and no button presses.

Builds without the setting `kinect_test_record_motor` can't play a recording that holds the motor's angle. To compare with such a build, record with `--no-motor`.

The run gets a storage folder of its own with a new profile, so your saves are not touched. To begin with your own profile, give `--seed` a folder: the run gets a copy of it.

What makes a recording useful for many tests: walk in from the side, stand still for a few seconds, raise each hand, reach forward, wave, crouch, turn, walk out and come back. Two people one after the other is worth more than one for long.

If you use controllers and something behind the window reacts to them too, put `pad-hold --` in front of the command.

## 4. Replay

Titles that need a Kinect start only with the Xbox 360 system update in the storage folder. Install it once in a storage folder kept for tests (`Tools` > `Install System Files`), and give each run a copy of that folder with `--seed`, and `--profile NAME` for a new profile. `run-title.sh` says so when it is missing.

```
tools/kinect/testkit/run-title.sh --build ~/xenia/xenia_edge --title ~/games/game.iso \
  --playback ~/kinect-tests/recordings/bowling.kinrec --seconds 180
```

The title runs off screen, without sound or network, and sees the recording as if it were the Kinect, over and over. Its folder in `kinect-tests/runs` has the log and the measurements. No screenshots are taken, because a title can show the camera's picture; `--pictures` allows them, for recordings nobody is in.

With `--script FILE` a controller is played from a file too, to get a title past its menus ([example-input.txt](../tools/kinect/testkit/example-input.txt) explains the file). `--script` alone, without a Kinect, does for the Avatar Editor and other titles that need none. `--shots marks` takes a screenshot at each mark in the file.

Sound is a separate file. Started with `--kinect_microphone_playback_path=FILE`, the emulator gives titles that recording in place of the Kinect's microphones, over and over: a WAV file of four channels, 32-bit, 16 kHz. Spoken commands can be tried this way with nobody in the room. A spoken word put in all four channels is enough for "Xbox" to be heard in the console's dashboard. A computer's voice over an even hiss is turned down more often than a person's.

### No Kinect, or no recording: a drawn person

`stand-in` makes a recording with one or two drawn people in it. The game's own tracking takes them for real ones. All it needs is a C++ compiler:

```
c++ -std=c++20 -O2 -Wall -o stand-in tools/kinect/testkit/stand-in.cc
./stand-in person.kinrec
tools/kinect/testkit/run-title.sh --build ~/xenia/xenia_edge --title ~/games/game.iso \
  --playback person.kinrec --pictures --shots 30,60 --seconds 90
```

The person sways, points, circles a hand and swings both arms, for 30 seconds, over and over. `--players 2` draws two people and `--players 0` an empty room. A second takes about 22 MB, as in any recording.

- **To work a menu,** say what the hands do in a file and give it with `--moves`: wave, point at a place, make the Guide gesture. [example-moves.txt](../tools/kinect/testkit/example-moves.txt) explains it.
- **To see how well a hand is tracked,** `--joints FILE` writes where the head and hands really were. The run's `skeleton.csv` has where the game saw them. No recording of a real person can tell you that.
- **Pictures are fine here** (`--pictures`), and such a recording can be shared: nobody real is in it.

It is a person made of simple shapes in a plain room, with no face, hair or clothes. It shows whether a game starts, finds somebody and follows them. It can't be recognized by face, and good tracking of it doesn't prove good tracking of you. The game's tracking runs on the graphics chip, so on a slow computer it drops many frames and loses the person now and then: that is the computer, not the build.

### What a replay can show

- whether the title starts, finds a player, signs them in and runs without a crash or a new kind of fault
- how many frames the title answered with skeletons, how fast, and with what pauses
- how much of the time it really saw the hands
- which tilt angles it asks for

### What it can't show

- **Tilting, really.** The pictures were taken already, so nothing moves when the title asks. A title that keeps on tilting because each move changes what it sees only shows with a real sensor. A replay shows which angle it picks first.
- **More than who was there.** One recorded person says nothing about two.
- **Whether it is better to play.** Nobody answers what the title shows, so it mostly sits in its menus. The player in the recording doesn't react.
- **The sensor and USB.** Cameras starting, the real microphones, the light and lost USB packets need the real thing.

A change to any of these needs a person in front of a Kinect.

## 5. Worse, or only different?

Two runs of one build on one recording don't come out the same. The recording starts at a slightly different moment of the title's loading, and from there on everything shifts. So:

```
tools/kinect/testkit/compare.sh --name floor-fix --rounds 3 \
  --build old=~/xenia/old/xenia_edge --build new=~/xenia/new/xenia_edge \
  -- --title ~/games/game.iso --playback ~/kinect-tests/recordings/bowling.kinrec --seconds 180
```

It runs the builds in turns, waits for a quiet computer before each run, and writes a report. Read it in this order:

1. **Hard faults decide.** A crash, a run that ended early, or a kind of fault in the log that the old build doesn't have is a real difference, even in one run. Find out why.
2. **Then look at the numbers once.** The report says for each whether the two builds' runs overlap. Overlapping means that no difference was shown. Standing apart in three runs or more is a reason to read the logs, not yet a verdict.
3. **Don't run it again until you like the answer.** If the first look leaves a question, decide what would settle it and do that one run.

How frames are counted matters. A frame is **lost** only if no answer ever came: frames handed to the title minus skeletons it answered with. An answer that comes just after the next frame was handed over is late, not lost. Counting those as lost makes a build look many times worse than it is. `pauses` counts the times no answer came for more than 70 ms, two frames and a little; that is what a player could notice.

Numbers from two different computers, or from a computer that was doing something else, can't be compared.

## 6. The standard check

For every new build, a small fixed set of titles, the same each time. About six are enough: some from 2010 and some late ones, because each disc carries its own version of the tracking software, and at least one that shows avatars. Each runs once on a recording for about four minutes. The build passes when every title

- starts and runs to the end,
- doesn't crash, and
- shows no kind of fault the build before didn't have.

The numbers aren't judged here. A longer list isn't better: it takes longer, gets run less, and the titles after the sixth seldom find anything new.

On a computer that somebody also uses, run it under the guard, which stops the test when it is told to, and only the test:

```
tools/kinect/testkit/guard.sh --process '^steam$' -- tools/kinect/testkit/compare.sh ...
```

## 7. Before a fix is offered

- **The cause is known**, not guessed: what a console does here, and what the emulator does instead. A setting that happens to help in one title is not a fix.
- **It was seen to fail and then to work**, with the same input, on two builds that differ in this change and nothing else.
- **The standard check passes** with it.
- **A person played it**, if it touches tracking, tilting, sound or anything else a replay can't show.
- **It is one change in one commit**, without test settings. The ones used here (`test_input_script`, `kinect_test_profiles`, `kinect_test_match_nobody`, `kinect_test_record_motor`) are in commits of their own, marked `[Test]`, and do nothing unless they are named.
- **The text says what was not tested**, and on which computer the rest was.

## 8. Report a fault

This fork takes faults of **Kinect and avatars only**. Anything else goes to [Xenia Edge](https://github.com/has207/xenia-edge), the emulator it is built on.

First try the same thing on a build of Xenia Edge itself, if you can. If the fault is there too, it isn't from this fork's changes. If it is only here, one of our changes may have caused it, and it is ours to look at. Say which, or that you couldn't try.

**Always send the log.** Look through it first. Your user name is taken out of paths, but it can hold

- your profile's name (gamertag) and its ID, a number of 16 letters and digits,
- the names of your folders and game files, and
- the name of your microphone.

Replace what you don't want seen. The two CSV files hold only times and the positions of joints, and help with anything about tracking.

**Screenshots:** only if they don't show the camera's picture of you or anybody else.

**A recording: only if you want to, and never in public.** It holds the camera's pictures of your room and the people in it, faces included. Nobody needs one to look at a report. Don't attach it to an issue and don't link to it there. If somebody asks for it and you agree, and everybody in it does, send it to that person alone.
