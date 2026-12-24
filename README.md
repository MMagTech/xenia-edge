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
- Holding out your left arm to leave a game, as on the console

## What doesn't work yet

- **Only the 1414 Kinect.** The slim model (1473) isn't supported, and neither is the Xbox One Kinect.
- **Linux only** with a real Kinect. Not on Windows or macOS.
- **Kinect ID setup** can fail at its last step, and games don't always know a face that was saved.
- **Voice** hasn't been tried with loud music or other people talking.
- **Two players signing in** as themselves hasn't been tried.
- **No on-screen keyboard,** so making a profile needs a real one.
- **Unplugging the Kinect** during play isn't noticed. Restart the game.
- **Dance Central 2 and 3** need a [title keys file](#title-keys-file) that you supply.

The whole list is on the [issues page](https://github.com/MMagTech/xenia-edge/issues).

## Try it, or help

- **Set it up:** [Kinect for Xbox 360](#kinect-for-xbox-360), further down. There are no ready-made downloads of this copy yet, so you [build it yourself](docs/building.md). The downloads linked below are Xenia Edge's own and don't have this work.
- **What changed, version by version:** [CHANGELOG.md](CHANGELOG.md)
- **What was checked, and how:** [docs/kinect.md](docs/kinect.md)
- **Test it, even without a Kinect:** [docs/kinect-testing.md](docs/kinect-testing.md)
- **What would help most:** another Kinect, a second player, other games and graphics cards, a real Xbox 360 to compare with, and someone who knows Windows.
- **Found a Kinect or avatar fault?** Report it [here](https://github.com/MMagTech/xenia-edge/issues), never to Xenia Edge.

**Made with AI.** The Kinect and avatar work was written with an AI coding assistant, Anthropic's Claude, and directed and tested by people with their own Kinects and games. The commits say so.

---

*Everything from here to "Kinect for Xbox 360" is Xenia Edge's own page.*

<p align="center">
    <a href="https://github.com/has207/xenia-edge/tree/edge/assets/icon">
        <img height="256px" src="https://raw.githubusercontent.com/has207/xenia-edge/edge/assets/icon/256.png" />
    </a>
</p>

<h1 align="center">Xenia Edge - Xbox 360 Emulator</h1>

Xenia Edge is yet another experimental fork of the Xenia emulator, originally based on [Xenia Canary](https://github.com/xenia-canary/xenia-canary). Edge builds have evolved far beyond Canary in many areas, starting from the UI and ranging to kernel emulation, networking, graphics backend features, JIT improvements, arm64 and macOS support, and many others. Exact differences are hard to pin down any longer due to how extensive they are and how much has been ported back into Canary over time to various degrees. In general Edge will run more games, and run them better, but this code is under active development and there are always regressions so YMMV.

## Compatibility

All known games should at least get to gameplay, render correctly, and run at their target framerates or better. Exceptions are tracked in the [wiki](https://github.com/has207/xenia-edge/wiki/Known-Compatibility-Issues).

Releases
--------
[Latest](https://github.com/has207/xenia-edge/releases/latest) ◦ [All](https://github.com/has207/xenia-edge/releases)

Live Sessions
-------------
[Live Sessions Dashboard](https://has207.github.io/xenia-edge/sessions/)

Discord
-------
Discuss issues and dev topics or find online matches in [Xenia Edge Discord](https://discord.gg/wBwSgHzne4)

FAQ
---

- Q: How to play Xbox Live games online?<br>
  A: Edge doesn't use Xbox Live servers, Edge instances find and connect to each other directly instead. Live multiplayer works on the local network and over the internet with the default settings and a signed-in profile, which games then see as connected to Xbox Live. Profiles made in Edge are Live-enabled, an older one needs ```Live Enabled``` checked in ```Profile/<your gamertag>/Edit...```. Public sessions show up in the game's own matchmaking for players anywhere, and the [Live sessions page](https://has207.github.io/xenia-edge/sessions/) (also under ```Help/Live sessions...```) and the players online count in the game library show which games people are playing right now. To play with friends, invite them from a Discord chat: with the Discord desktop app running and Discord Rich Presence turned on. If you already have friends to play with use your own server, or find people to play with in the [Xenia Edge Discord](https://discord.com/channels/1580815544154595380/1580816339029725404). The **+** button in the chat offers an invite while your session has room, private sessions included. Accepting starts the game on their end and joins your session, as long as the game is in their library and they have run Edge at least once. Edge asks your router to forward the ports it needs with UPnP. If two players still can't connect, the log says why, usually a strict NAT on one side that turning on UPnP on the router or forwarding a port fixes. To keep your sessions on the local network set ```network_live_local_only = true```. Live only connects Edge instances and can't reach real consoles, for those see System Link below.

- Q: Are Xbox Live parties and voice chat supported?<br>
  A: No, Edge doesn't emulate parties or voice, so neither party chat nor in-game voice chat works. Use Discord instead: a Discord call with the people you're playing with stays up across games the way party chat did, and you can invite them to your session from the same chat.

- Q: How to use System Link?<br>
  A: System Link works without any configuration with other Edge instances on the same network, using the default ```network_transport = "tunnel"```. If that's all you care about you can stop reading here. To play with real consoles, or System Link over the internet, you need [XLink Kai](https://www.teamxlink.co.uk/), which is the only way Edge can reach consoles. Run the Kai engine somewhere on your network, most likely the same PC you're running Xenia on, and set Network Mode to ```kai``` in the settings (```network_transport = "kai"```). For remote players, add each other as friends in the Kai Engine interface, or all join the same Kai arena for the game. On RGH/JTAG consoles you have to disable the Nova plugin in Aurora as that replaces normal System Link on the console. Kai can also run on another machine, which needs "Allow remote DDS connections" in its settings and ```network_kai_engine = $IP_OF_PC_RUNNING_KAI``` on every Edge instance, but again you don't *need* Kai for Edge-only play on one network. Shadowrun, Lost Planet Colonies, Aliens: Colonial Marines and Universe at War: Earth Assault can also play System Link with consoles and Windows PCs on the local network with ```systemlink_cross_platform = true```.

- Q: How to run original Xbox games?<br>
  A: OG Xbox games are supported in the same manner they are on a real console, more precisely an RGH/JTAG console, through ```xefu```. You will want to search for how to run them there, the same information applies here. Start [here](https://consolemods.org/wiki/Xbox_360:Original_Xbox_Games_Compatibility_List). In other words, you'll likely want the "patched" xefu builds that remove restrictions on what games they support. Keep in mind xefu is not a single executable but a "family" where ```xbox.xex``` is the console's dispatcher that selects the appropriately whitelisted ```xefuN.xex```. These have all been community patched to run other games, so you'll want to figure out how it's done on RGH/JTAG setups and mostly follow those instructions. Do not expect compatibility/performance to be quite as good as a real console quite yet, it is still a work in progress, but many games should be playable.

- Q: How to run Xbox Live Indie (XBLIG) games?<br>
  A: XBLIG titles require an XNA runtime and launcher. The launcher comes with the system files, which you can install with ```Tools/Install System Files```. As for the runtime, it's an update for the launcher and you will need to get it the same place you find XBLIG titles themselves. Install the update with ```Tools/Install Content...```. The titles are not proper game packages like everything else and instead install as DLC content for the launcher. You can install them the same way or add the packages where they are with ```File/Add Games...```. Either way each one gets its own entry in the game list and starts from there or from the dashboard's My Games.

- Q: I found some recommended Xenia settings for a game online, should I apply them in Edge?<br>
  A: No, don't do that. Edge will run best with default settings, with a few specific exceptions. The only things you should tweak, unless you know what you're doing, are resolution scale and the handful of other options presented in the Settings menu. Advanced settings are mainly for debugging and will likely cause issues. Settings from Xenia Master or Canary do not necessarily mean the same things in Edge and can cause problems when used without proper understanding.

- Q: Why are translations into language X so bad?<br>
  A: They're AI-generated, if you speak the language and want to help edit the relevant .po file in the assets directory and submit it. If you don't know how to use git then just open a bug and attach the fixed .po file. Best way to edit those is with a program called Poedit. Or just open a bug and tell me what translation is bad and how to improve it.

- Q: Should I use the Windows build with wine/proton on Linux?<br>
  A: The native build for Linux is quite competitive with Windows now and is recommended over wine/proton.

- Q: Why is macOS build not as capable as Windows / Linux?<br>
  A: macOS is the newest port, with a completely different CPU and GPU backends that have not had nearly the amount of testing of the other platforms. Many games will have issues on macOS that run and render fine on Windows and Linux. This is working as intended for now. No need to tell me about issues you find with the macOS port. I know.

- Q: Can you add ARM64 Linux or Windows builds?<br>
  A: Yes, and I choose not to, there is no need to send me PRs or requests for these builds. They will be made available when I'm ready to support them, in the meantime you can build from source if you really want to run them.
  
- Q: Will you accept donations of money or games/hardware for testing?<br>
  A: No, this project is strictly a hobby and I would like to keep it that way. I pay for all games/hardware I test out of my own pocket and do not want to receive any compensation for my work on Xenia.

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

### Limits

- Linux only, and only the first Kinect for Xbox 360 (model 1414). The Xbox One Kinect is not supported.
- The microphones skip the sensor's own processing unless `kinect_sensor_echo_cancellation` is on, which has not been tried in a loud room.
- More in [Known problems](docs/kinect.md#known-problems).
