<h1 align="center">Kinect and Avatars for Xenia Edge</h1>

**Stand in front of a real Xbox 360 Kinect and play Kinect games on a PC.** The game sees you, follows your hands, aims the sensor's motor, listens to your voice, and puts your Xbox avatar on the screen.

This is a copy of [Xenia Edge](https://github.com/has207/xenia-edge), the Xbox 360 emulator, with Kinect for Xbox 360 and Xbox avatars added. The goal is one Kinect that works for every game: find out what the console does, do the same, and fix nothing for a single game.

> [!WARNING]
> **Very experimental.** It has been tested by one person, on Linux, with one Kinect: the first Xbox 360 model, 1414. Expect rough edges. It is not the official Xenia Edge, and no Xenia developer has reviewed the added work.

## Built on other people's work

Several people had each worked out different pieces of the same puzzle, in different places. Part of the reason for this copy is to put those pieces together in one spot, so nobody has to solve the same thing twice. None of it would exist without them, they are welcome to take anything from here, and anyone who wants to help is welcome to join in.

Here is what each one gave this build.

**[dcwestra](https://github.com/dcwestra/xenia-edge): the base everything stands on.** The first working Kinect here: the camera, the tilt motor, the microphones, Kinect ID and the system's Kinect boxes. Also the first Xbox avatars in games, the title keys file, the skeleton log and the game configs. See the [Kinect section](https://github.com/dcwestra/xenia-edge#kinect-for-xbox-360) of dcwestra's own fork, which has more that isn't here.

**[davicarlos](https://github.com/davicarlos), for [Kixenia](https://github.com/davicarlos/kixenia): how the console really does it.**
- From the [code](https://github.com/davicarlos/kixenia): avatar animations, avatar awards and the skeletons of props are ported. An avatar's height and weight, its seams, how random avatars are dressed, choosing which players a game follows, and the depth table follow it closely.
- From the [Kinect notes](https://github.com/davicarlos/kixenia/tree/main/docs/kixenia/kinect), above all the page on [Microsoft's Windows runtime](https://github.com/davicarlos/kixenia/blob/main/docs/kixenia/kinect/windows-runtime-1.8.md): the sensor's calibration, how the motor is read and stopped, the floor, and the color camera's settings.

**[Xenia](https://github.com/xenia-project/xenia), [Xenia Canary](https://github.com/xenia-canary/xenia-canary) and [Xenia Edge](https://github.com/has207/xenia-edge): the emulator itself.** Years of work by many people. Without it there is no Xbox 360 to plug a Kinect into.

**[libfreenect](https://github.com/OpenKinect/libfreenect) by the [OpenKinect](https://openkinect.org) project: talking to the sensor.** The USB commands for the cameras, how the microphones are started, and the depth curve. Facts only, no code.

**[ryantimjohn](https://github.com/ryantimjohn/xenia-canary), for Xenia Canary: how games talk to the camera.** The [write-up of the Kinect's system calls](https://github.com/ryantimjohn/xenia-canary/blob/kinect/docs/nui.md) was used to check the camera requests here.

**[Velocity](https://github.com/hetelek/Velocity) by hetelek and its contributors: avatar item files.** How the files that hold avatar clothes and props are [laid out](https://github.com/hetelek/Velocity/tree/master/XboxInternals/AvatarAsset). Facts only, no code in the work added here.

**Also used:** the Linux kernel's [driver for the Kinect's color chip](https://github.com/torvalds/linux/blob/master/drivers/media/i2c/mt9m111.c) and Micron's datasheet for it (what its settings mean), Microsoft's public [Kinect for Windows SDK 1.8](https://www.microsoft.com/en-us/download/details.aspx?id=40278) (what its driver sends the sensor), and [stb_image](https://github.com/nothings/stb) by Sean Barrett (reading pictures).

Licenses and the finer detail: [Credits and sources](docs/kinect.md#credits-and-sources). If something is missing or wrong, please say so and it will be put right.

## What has worked

**Played at a TV with a real Kinect**, some of them on builds from the days before this one:

Fruit Ninja Kinect, Kinect Sports, Kinect Joy Ride, Kinect Adventures!, Dance Central, Dance Central 3, Just Dance 2019, The Gunstringer, Fantasia: Music Evolved

**Beyond the games:**

- Your own avatar in games, and the console's own Avatar Editor to change it
- Being recognized by your face, in Fruit Ninja Kinect and The Gunstringer
- Voice commands, in a quiet room
- The Xbox 360 dashboard, with voice
- The Kinect Guide: hold your left arm out and down in a game, as on the console, and a menu opens. Go back to the game, leave it, look at your achievements, sign in or run the Kinect Tuner, all by hand

## What doesn't work yet

- **Only the 1414 Kinect.** The slim model (1473) isn't supported, and neither is the Xbox One Kinect.
- **Linux only** with a real Kinect. Not on Windows or macOS.
- **Kinect ID setup** can fail at its last step, and games don't always know a face that was saved.
- **Voice** hasn't been tried with loud music or other people talking.
- **Two players signing in** as themselves hasn't been tried.
- **No on-screen keyboard,** so making a profile needs a real one.
- **Unplugging the Kinect** during play isn't noticed. Restart the game.
- **Dance Central 2 and 3** need a [title keys file](#title-keys-file) that you supply.

The whole list is on the [issues page](https://github.com/MMagTech/xenia-edge/issues), and smaller faults are under [Known problems](docs/kinect.md#known-problems).

## Try it, or help

- **Set it up:** [Kinect for Xbox 360](#kinect-for-xbox-360), further down. There are no ready-made downloads of this copy yet, so you [build it yourself](docs/building.md). Clone this copy (`git clone https://github.com/MMagTech/xenia-edge.git`), not the one that page names: Xenia Edge itself doesn't have this work, and neither do its downloads.
- **What changed, version by version:** [CHANGELOG.md](CHANGELOG.md)
- **What was checked, and how:** [docs/kinect.md](docs/kinect.md)
- **Test it, even without a Kinect:** [docs/kinect-testing.md](docs/kinect-testing.md). A drawn person can stand in for you.
- **Change something:** [how to help](.github/CONTRIBUTING.md). AI tools start with [AGENTS.md](AGENTS.md).
- **What would help most:** another Kinect, a second player, other games and graphics cards, a real Xbox 360 to compare with, and someone who knows Windows.
- **Found a Kinect or avatar fault?** Report it [here](https://github.com/MMagTech/xenia-edge/issues), never to Xenia Edge.
- **Everything else about the emulator:** [Xenia Edge's own page](https://github.com/has207/xenia-edge#readme) has its downloads, its questions and answers and its Discord.

**Made with AI.** The Kinect and avatar work was written with an AI coding assistant, Anthropic's Claude, and directed and tested by people with their own Kinects and games. The commits say so.

## Kinect for Xbox 360

This copy plays Kinect games with a real Kinect for Xbox 360 (model 1414) on Linux. Kinect games find the players themselves, with code on the disc. The console only hands them the camera's pictures and a few services, and that is what is added here: the depth and color cameras, the tilt motor, the light, the microphones, Kinect ID, the system's Kinect boxes with a hand cursor, and the Xbox avatars games show for their players. What each game does, and what is still missing, is in [docs/kinect.md](docs/kinect.md).

### What you need to supply

This copy contains no games, no Microsoft files and no keys. Kinect games run without most of the extras below. Each one only turns on what stands beside it.

| You bring | Where it comes from | What it turns on | Without it |
|---|---|---|---|
| Kinect games | Your own discs | Playing them | Nothing to play |
| The Xbox 360 system files | Microsoft's own system update, free. In the emulator: `Tools` > `Install System Files` > `Download & Install...` | The Xbox 360 dashboard by hand and voice, the Avatar Editor, Kinect ID setup (saving your face), and the Kinect Tuner's background noise and calibration card parts | Games still play, started from the emulator's own list |
| The Kinect's microphone firmware | The same system update, see step 4 of [Setting it up](#setting-it-up) | Voice commands | Everything but voice |
| An avatar pack | Many Kinect game discs carry one. The first such game you start installs it for all the others | Your avatar in games | Avatars stay empty |
| A title keys file | Not included, and we can't say where to get one. See [Title keys file](#title-keys-file) | *Dance Central 2* and *3* | Those two stop at the loading screen |

### Setting it up

1. Plug the Kinect in with its power and USB adapter. `libusb-1.0` must be installed; most distributions have it.
2. Give your user access to the sensor with the udev rule in [`tools/kinect/`](tools/kinect/). The file says how to install it. Then unplug the Kinect and plug it in again.
3. Copy the game's config from [`game-configs/`](game-configs/) into your Xenia `config/` folder. It turns on `allow_nui_initialization`, and `allow_avatar_initialization` where a game shows avatars. Both are Xenia Edge's own settings and off by default: until Kinect is turned on, games are told there is none. For a game without a config there, set them yourself.
4. For voice commands the Kinect's microphones need its audio firmware, which is not on game discs. Download the Xbox 360 USB system update from Microsoft (`SystemUpdate_17559_USB.zip`) and set `kinect_audio_firmware_path` to the file `$SystemUpdate/FFFE07DF00000001` in it. The sensor forgets the firmware without power, so it is sent again whenever a game first listens.
5. Stand 2 to 3 m in front of the sensor, with your feet in view.

Settings:

- `kinect_tilt` (on): lets games move the tilt motor.
- `kinect_record_path` and `kinect_playback_path`: record what the sensor sees to a file, and play it to a game later without a sensor. A recording shows your room and everybody in it, like a video.
- `kinect_microphone` (`auto`): `off` hides the microphones from games.
- `kinect_microphone_gain` (8): makes the Kinect's microphones louder. They come off USB quieter than games expect.
- `kinect_sensor_echo_cancellation` (off): has the Kinect take the sound being played out of what its microphones hear, as on the console. Nothing permanent is written to the Kinect.
- `log_kinect`: logs what games ask of the camera and the Kinect services. It also saves pictures of what the camera sees, as `kinect_*.raw` in the cache folder.
- `avatar_asset_pack_path`: the system's avatar package (`FFFE07DF00000002` from a disc's `$SystemUpdate` folder), for avatar games whose disc has none.

### Title keys file

Some games hand the console a key, then decrypt their own data with a different key that the console's hypervisor makes from it. How the hypervisor does that isn't known, so Xenia can't. *Dance Central 2* works this way for its music. Without the right keys its menu music never decodes, and it stays on its loading screen.

**This copy doesn't include these keys or say where to get them.** If you have them, list them in a title keys file and Xenia uses them when a game sets one. Whether you may obtain and use them depends on the law where you live.

- **Where:** `keys/title_keys.toml` in your Xenia storage folder (on Linux, usually `~/.local/share/Xenia/keys/title_keys.toml`), or any file named by the `title_keys_path` option.
- **Format:** TOML, with one `[[title_key]]` entry per key:

  ```toml
  [[title_key]]
  set = "000102030405060708090A0B0C0D0E0F"  # the key the game hands the console
  use = "F0E0D0C0B0A090807060504030201000"  # the key the console uses instead
  ```

  Each value is the key's 16 bytes as 32 hexadecimal digits, first byte first, with no spaces or `0x`. Upper and lower case both work. The values above are placeholders. *Dance Central 2* needs four entries.
- **Finding a game's `set` values:** when a game sets a key the file doesn't list, the Xenia log shows the value, for example `XeKeysSetKey: the title set key 0xE0 to 000102…, which the title keys file doesn't list.`
- **Checking the file:** the log says how many keys Xenia read from it, and names the line of any entry it couldn't use.
- Xenia reads the file the first time a game sets a key, so restart Xenia after changing it.
