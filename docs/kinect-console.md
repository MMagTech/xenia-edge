# How the Xbox 360 runs a Kinect

A reference for the code that stands in for the console: the Kinect, and the avatars Kinect games show. What works here and how to help is in [kinect.md](kinect.md).

## How we know

- **Games**: the Kinect library inside six games, read in a decompiler. Below they go by title ID.

  | Title ID | Game | Library version |
  |---|---|---|
  | 4D53093B | Kinect Joy Ride | 11775 |
  | 58410B79 | Fruit Ninja Kinect | 20500 |
  | 4D5309DF | The Gunstringer | 20764 |
  | 373307D2 | Dance Central 2 | 20764 |
  | 4D5308C9 | Kinect Sports | 21076 |
  | 373307D9 | Dance Central 3 | 21173 |

- **xam**: the system layer, from Microsoft's public system update 2.0.17559.0. An address with no other name beside it is in this xam.
- **Windows**: Microsoft's public Kinect for Windows SDK 1.8, whose driver runs the same camera.
- **Kixenia**: davicarlos's published notes and code ([Kixenia](https://github.com/davicarlos/kixenia), notes under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)). What is marked Kixenia below is theirs, shortened and in our words. We have not read the kernel ourselves, so everything about it is theirs. They also published many of the xam functions below before us; we read those again in xam.
- **Measured**: on one Kinect, model 1414.

Nothing comes from a development kit, and no code of Microsoft's or a game's was copied. What our code owes to other projects is in the [credits](kinect.md#credits-and-sources).

## The layers

```
Game, with its own copy of the Kinect library
  body tracking, hand cursor, face comparison, when to tilt
    |  XamNui* functions, and numbered messages (0x2B0xx, 0x2C0xx)
xam: motor and floor, "who is this?", sign-in, the system's screens
    |  requests to the camera and motor drivers
Kernel: camera driver, motor state, depth table
    |  USB
Kinect: depth and color pictures, microphones, motor, accelerometer
```

Body tracking is in the game, so an emulator doesn't track anybody. It has to hand the game the same pictures, at the same moments, with the same answers.

## Camera requests

Everything goes through `PsCamDeviceRequest`, by number. All six games carry the same ones.

| Code | What it does | Here |
|---|---|---|
| 0x00 | State: 0 absent, 2 streaming, 4 ready, 5 stopping | Answered, without 5 |
| 0x1B, 0x02 | Start and stop the streams | Start is done. Stop is accepted, and the streams go on until the game ends |
| 0x05 | Hand over an empty buffer for a depth or color frame | Done |
| 0x0D | The sensor's version | The sensor's own. Left at 0.0 if it didn't give its matching |
| 0x0E, 0x0B | Matching color to depth, from the sensor: newer and older form | 0x0E: the sensor's own. 0x0B: left as it was, see below |
| 0x0F | Change how long the camera takes for a frame | Accepted, nothing sent |
| 0x18 | The table from raw depth to millimeters | Done, from the sensor's calibration |
| 0x19 | Timing figures the game steers by | The frame period only |
| 0x1E, 0x21 | About packed depth | Dropped. The frames are handed over unpacked |
| 0x23, 0x24 | Send the color settings, and read back those in use | Done, with `kinect_color_exposure` |

Source: games. The emulator's log says for each request what the game asked and what it was answered.

### Distance (0x18)

The table has 8192 entries, one for each raw value a sensor could give. Only 1 to 2047 are filled.

- **The formula.** With the sensor's reference distance, baseline and pixel size it gives a distance `z` for the raw value. Two corrections follow: `mm = ((z - Bs) / As - B) / A`. `As` and `Bs` are the sensor's own correction, `A` and `B` come from its calibration. Only distances above 800 and below 4000 mm are kept, cut down to whole millimeters; the rest are 0. Source: Kixenia, for the kernel at 0x8014E330.
- **The sensor's own correction** is a small file in the sensor's flash, at 0x3E00. xam reads it when the sensor starts (0x817FCA90, by `XamNuiGetDepthCalibration` at 0x816F9990) and gives it to the driver with request 0x28. The console's calibration card step is what writes such a correction.
- **The calibration card's pair in force** comes back from the driver with request 0x2C (`XamNuiGetLoadedDepthCalibration`, 0x817FCB40). We answer with the pair stored on the sensor, or 1 and 0 when it has none.
- **A pair put in force without storing it:** xam's export 0x86C (0x817FCAE8, which the export table wrongly calls `XamNuiIdentityGetQualityFlagsMessage`) sends request 0x28 with two floats and writes nothing to the sensor. The calibration card program applies 1 and 0 before it measures and puts back the pair it read at start when it leaves. We hold such a pair in the emulator only: the depth table (0x18) and 0x2C use it until another is applied or the emulator closes. A scale outside 0.5 to 1.5 is taken as 1 and 0, as for the stored pair.
- **The lens numbers** (`XamNuiGetCameraIntrinsics`, 0x816F9B90) are request 0x2E with selector 0x100: four floats, the focal length across and down and the picture's center. The console's driver answers from a fixed table of its own, the same for every sensor; its values are not known. The calibration card finds the card in the 640x480 color picture with them, and it measures with the color window on (the middle 640x480 of the sensor's full 1280x960 picture), where the color camera's published nominal focal length is 1062.3 pixels (531.15 at 640x480, doubled). We hand color over as the sensor sends it, so we give 1062.3 and the center 320, 240. Where color is enlarged to lie on depth's picture instead (by 1 / 0.915, see the next section), the focal length grows with it, and we give 1161.0.
- **Storing the card's result:** `XamNuiStoreDepthCalibration` (0x816F9A50) deletes the sensor's file at 0x3E00, writes a 0x38-byte record (16-bit 0x001A, 32-bit 0, then the 0x30 bytes the card hands over, of which only the scale and offset are kept) and puts the pair in force at once (0x817FCA90). We keep the pair in a file on the computer instead, `nui/depth_calibration.system.bin` under the content root, put it in force the same way and again each time the sensor opens, and `XamNuiGetDepthCalibration` answers from it. Nothing is written to the sensor. The card counts a negative answer as a failed save (0x9BD19408), so success is the driver's status with 0x10000000 set, as xam answers.
- **The color window** is 640x480 of the sensor's full-resolution picture, at 30 frames a second, as titles get it on the console. Here the color chip is told to read only that part of its pixels at full detail (see the color settings below). The calibration card passes its nearest target with an enlarged window, but not the farther ones.
- Microsoft's Windows driver makes the table with the same curve and the same limits, but without the two corrections. So that part of the formula rests on Kixenia alone.

### Matching color to depth (0x0D, 0x0E, 0x0B)

A game asks the version first. From 5.1 it asks 0x0E and gets the sensor's own curves; our 1414 says 5.1.4. Below that it asks 0x0B. Source: games (4D5308C9 at 0x82A059F8), measured.

- The frame width those curves use is 1280. Source: measured over 200 frames. Kixenia's notes say 640.
- The last value a game reads of the 0x0B answer ends at 0x1076. It is on the game's stack, so writing more would crash the game. Source: 4D5308C9 at 0x82A051D8.

This code reads the sensor's version and its 29 words of matching at the start, answers 0x0D and 0x0E with them, and hands color over as the sensor sends it (`kinect_color_matching`, on by default). With the color window on, the view the color chip sends is the window itself, so nothing is resized. Without the sensor's numbers (a sensor that doesn't give them, a recording made before they were kept), with `kinect_mirror`, or with the setting off, 0x0B, 0x0D and 0x0E are answered with success and nothing is written, and the color picture is enlarged (by 1 / 0.915) and moved by one fixed amount instead.

### Frame timing (0x19, 0x0F)

Left alone, depth and color drift against each other by about 31 us a frame. Games steer both, so that frames arrive at one moment between two screen refreshes. Source: games (58410B79 at 0x821BCD60), measured.

| Figure in 0x19 | Meaning |
|---|---|
| 0 to 3 | Color: normal time for a frame, shortest, longest, step |
| 5 to 8 | Depth: the same. A step of 0 turns the steering off |
| 10 | Tolerance: further off is put right at once |
| 11 | Finer tolerance: past this, drift back a step at a time |
| 12, 13 | Two delays, added: how long a change takes to show |

What the console puts in them is not known. This code fills in figure 8 alone, with the length of a frame, and doesn't steer.

On Windows the same change is camera command 0x22 with three values: units, stream (0 color, 1 depth), and 1 for the next frames only or 0 to keep. The time is a base plus the units times a step, and the camera gives both when asked (command 0x16, parameter 6). Source: Windows, measured.

**A trap for anyone who adds it.** The game times frames with its own clock when it gets them. If one arrives more than twice the tolerance late, the game takes the camera to be running at the wrong speed and changes it for good.

### Color settings (0x23, 0x24)

One request sets the exposure, the gains, the area where brightness is measured, and a "window" used for the face. Numbers are fixed point, 16 bits before the point and 16 after.

| Offset in 0x23 | Meaning |
|---|---|
| +0x1C | Which are set: bit 0 the exposure time, bits 1 to 3 the three gains |
| +0x30 | Exposure compensation. Dropped here |
| +0x34 | 1: the camera exposes itself. 0: as the game says |
| +0x3C to +0x48 | The area where brightness is measured |
| +0x4C to +0x54 | The three gains |
| +0x58 | Exposure time in milliseconds |

Source: games, Kixenia.

- 0x24 gives back the exposure and gains the camera really uses.
- Every color frame carries the number of the settings it was taken with. Most games drop frames with the old number, for up to five frames. Source: games (58410B79 at 0x821CFA08 and 0x821BFCD8).
- **A picture of a face has one second.** Read in the console's Kinect ID setup, whose identity code is the kind games carry. It keeps a second set of color settings for pictures of a face, with the window on the head and the exposure set by hand. The top two bits of the flags at +0x1C say which set a 0x23 carries: 0x80000000 that one, 0x40000000 the one for all other times. For each picture it sends one 0x23 and waits at most one second, counted from that request, for the answer, two color frames taken with the new settings (it drops the first) and a new depth frame. If the second runs out, the job ends with the error 0x80070015 and the player is given up: the setup shows its failure page, and nothing tries again. The setup's code makes no allowance for a camera that pauses, so here the color stream must never pause. A stopped one is looked for the moment its time is up, but even then it can cost the picture: finding it takes half a second or more, starting color again takes time too, and the title then needs two more frames. Source: the Kinect ID setup in the same system update as xam (0x92190D68, 0x921970D0, 0x9219719C, 0x92199EA8).
- The face window is a zoomed part of the picture: games tag every color frame with it and drop frames from an old one, and Microsoft's public `NUI_IMAGE_VIEW_AREA` has the same three values (Kixenia reads it as the area where brightness is measured). Titles still get 640x480 frames at 30 a second with it on, which the camera's own 1280x1024 mode (10 a second) can't give, and the console's driver writes the color chip's read area and read mode (Kixenia). The chip can read a 640x512 part of its pixels at full detail at 30 frames a second, and move it between frames (measured). This code does that: the part follows the window, changes are held with the chip's sync bit so they land between frames, frames from before a change are left out, and the chip is put back to the whole picture when the window turns off and when the sensor stops. Titles ask the window and an exposure in one 0x23, and an exposure written to the chip before a frame shows the new view often leaves the sensor sending no color at all until its color stream is started again (measured, 28 of 40), so the exposure waits for that frame. `kinect_full_detail_window` turns it off; it is not used while recording, since recordings hold the whole picture. What the console writes to the chip for it exactly is not known.
- An exposure can be longer than a frame. At 100 ms the color camera gives 10 pictures a second, and depth stays at 30. Source: measured.
- **An exposure set by hand needs the chip's own white balance off too** (bit 1 of 0x106, beside bit 14, its own exposure). With it on and the window at full detail, the chip had its own shutter and gains back within a second after 10 of 10 changes, though they read back right at first; with it off, after none of 9. Pictures of a face are taken that way, so they came out with another brightness than the title had settled on. Source: measured. What the console's driver writes there for an exposure set by hand isn't known.

**What the console's driver writes to the color chip** (a Micron MT9M111) each time color starts. Source: Kixenia; the names are from Micron's datasheet and Linux.

| Register | Value | Meaning |
|---|---|---|
| 0x021 | 0x8000 | Read mode. After power-on it holds 0x8400, which gives 15 pictures a second and not 30 (measured) |
| 0x106 | 0x7482 | Operating mode |
| 0x153 to 0x158 | 2B1E 6247 9E80 C6B8 E1D5 EB10 | The tone curve |
| 0x226, 0x227 | 0x730C | Brightness is measured from 0.1 to 0.9 of the picture |

The driver also writes two flicker periods, 0x257 and 0x258. This code leaves those out: with them a dim room gave 12 pictures a second (measured).

## Tilt motor and floor

- **Reading it.** The console reads the motor about every 15 ms in the background, and gives games the newest reading and two averages. Source: Kixenia (kernel at 0x80156454 and 0x801578F0), xam.
- **"Floor forgotten"** is bit 0x10 of the tilt status. It is set whenever the sensor starts, and cleared only when a game remembers a floor with its "reset" argument. Source: 0x816FAA60, 0x816FA5E8, 0x816FA618, and the sensor's start at 0x817FABA8.
- **Starting the sensor empties the remembered floor** and the gravity kept with it, so a floor from an earlier game is gone. Source: 0x816FA5E8.
- A game that sees the bit may tilt all the way down to find the floor again (58410B79 at 0x821D10C0).
- A motor event sets it too, by bit 0x2 of what the motor reports, and wipes the floor. What that event is on a 1414 is not known, so this code leaves it out.
- **What a game is told, with a floor remembered.** The accelerometer, filtered and gravity readings are not the sensor's own. xam turns them by the rotation that carries the gravity kept with the floor onto the floor's normal, scales them to 819 a g and cuts them down to whole numbers. Filtered and gravity both come from the sensor's filtered reading. The status also carries the gravity kept with the floor, turned the same way. A game works the camera's angle out from these and compares it with the floor it saw, and 58410B79 aims the sensor again when they differ by more than 2 degrees. With no floor the readings go through as they are. Source: 0x816FAA60 and 0x816FA478.
- **What is sent to the motor.** The angle a game asks for, less an offset that xam works out from the same two directions. The offset is in radians but is subtracted from degrees with no conversion, so it only decides whether cutting the number down drops one degree. Source: 0x816FA0D0.
- **Bit 0x4 of the motor state** is set for every motor code but stopped and moving. On a 1414 that is probably the motor at its limit (a guess). Source: 0x816FAEB8.
- **Stopping the motor** also tells the game's own tilt code, with message 0x2B009. Source: 0x816FA520.
- **Aiming by the game's own code.** Three requests go through xam to the Kinect library in the running game: find the angle (0x2B005, from 0x816FA3B8), 0x2B00A (0x816FA418) and 0x2B00B (0x816FA338). The game's code does the work and reports back.
- Two places where we differ, knowingly: xam gives not-a-number readings when the cosine of the two directions comes out above 1, which takes the two within about 0.03 degrees of each other, and we hold it at 1; and our bit 0x1 comes from the sensor's own "moving" report, as what xam's flag word means on a 1414 is not known.

### The Kinect Tuner

- The Tuner is a program of the console's. It asks the running game's Kinect code to find the floor and the best angle, and takes the first report (`Guide.NuiTroubleshooter`, same update, at 0x90112AA0).
- It saves the result in console setting 7/9, `XCONFIG_CONSOLE_NUI` (0x90113020). That is 0x1C bytes: flags (0x2 the angle was found by the Tuner, 0x8 the chat microphone is off), at +4 a distance in mm, at +8 the angle in degrees. Layout: Kixenia. `XamNuiIsChatMicEnabled` answers TRUE unless flag 0x8 is set, or when the setting can't be read (0x816F9E90); `XamNuiEnableChatMic` changes the flag only if the setting could be read (0x816F9ED8).
- A game reads the setting when it starts. 58410B79 uses the distance if it is 500 or more, and 1800 if not (at 0x821D0F00).
- The dashboard's Settings > Kinect > Kinect Tuner, and a game's own Tuner entry, call `XamShowNuiTroubleshooterUI`. The Tuner's background noise test and the calibration card are the dashboard's add-ons `dash.NuiTroubleshooter.lex` and `dash.FieldCalibration.lex`. The Tuner opens one by writing launch data of kind 0x3F with its name at +0xC (0x90112320 to 0x90112350), then hands it to the running dashboard with notification 0x80040016 (user << 16 | kind), or launches the dashboard with it (0x901113E8).
- The Tuner's own screens can't run here. When the player's system files hold the dashboard and the add-ons, our `XamShowNuiTroubleshooterUI` shows a menu of what can run (the play space step, the background noise test, the calibration card) and opens an add-on the same way.
- **How loud the four microphones are.** The sound part's listening thread (0x9CB5E080 in `Dash.NuiTroubleshooter.lex` 17559) reads the four raw microphones (`XamVoiceGetMicArrayAudioEx`) and puts their loudness on a scale of its own, 20 x log10 of the part of full scale, plus 105 (0x9CB5DFC0 the peak, 0x9CB5E020 the average). The background noise test takes 100 readings, 50 ms apart, and fails when more than 10 have a peak over 60, which is -45 dB below full scale. Speech has to average between 55 and 85. Measured on a 1414 in a quiet room of a normal house: peaks of -50 to -63 dB as the Kinect sends them over USB, so games get them as they are. Until 2026-12-25 they were made 8 times louder (18 dB), and such a room was too noisy for the Tuner.
- **What the calibration does for a game.** Games take their own sound out of the microphones themselves, and load the calibration for it (`MicArrayCalibrate.data`, or `MicArrayCalibrateLowLatency.data`). 373307D9 has it at 0x8284FCD8 and its echo step at 0x82853300, 400 ms long. Measured inside that game: without the calibration it takes away nothing (0.0 dB) of its own music.
- **The microphone calibration** (the sound part's third step, 0x9CB6B780) asks the microphone array's device door (`McaDeviceRequest`) three things. Request 0, the array's state, one word back at +4: it goes on only with 2. Request 0xC, the name of the running firmware, 0x50 bytes at +0x14: it goes on only with "Audios" (xam does the same, 0x81983900). Request 0xE, a message for the firmware's audio processing (address at +0x14, size at +0x18): the calibration it measured, 0x64014 bytes, message number 0. The console keeps it as `MicArrayCalibrate.data`. We answer all three and keep the calibration on the computer.
- **Sending the calibration to the sensor.** The console does it each time the sensor starts, just before its own echo client registers: at most twice, and it goes on without it if that fails (0x817F9550, called from the sensor's start at 0x817FABA8; `XamNatalDeviceAudioCalibrate`, 0x817F8DE8). The sensor only keeps it in working memory: in its audio firmware (`audios.bin` 2.1.810) commands 0x133, 0x134 and 0x135 fill a buffer (0x81F20, 0x82000, 0x81FE0), the message's handler (0x84F30) copies it into working arrays, and no call from any of them leads to the flash driver (0xA2EA0). We can send it the same way when the microphones open (`kinect_send_microphone_calibration`, off). On a 1414 the sensor took it and its four microphones went on without a loss, but its processed mix still stopped after 11 windows of 16 ms, as it does without one (5 to 11).
- **The sound being played, for echo cancellation.** Titles capture each played frame themselves (`XAudioCaptureRenderDriverFrame`), which we answer: one frame a tic, each frame once and in order, after a wait that is the same at every start (`AudioCaptureQueue`), since a calibration made in another run counts on that. Answering with the frame played last, as this code did until 2026-12-25, repeated 10 to 47 of 100 frames and left as many out. xam also has a client of its own that captures every frame and turns its 6 channels of 256 samples into integers for the audio driver (0x817F91C8, 0x817F9078). At 16 bits that is 3072 bytes every 5.33 ms, exactly what the sensor's speaker endpoint takes in that time, so this is most likely what the sensor cancels from its processed mix. The kernel's side isn't read. We send silence there, or with `kinect_sensor_echo_cancellation` the frame of each tic, every 5.33 ms, as 16-bit samples running on from one packet to the next (128 packets hold three frames).
- **Why the processed mix stops.** The sensor's microphone endpoint asks to be read once every 2 ms, one packet each time (`bInterval` 5, 524 bytes), so 8 packets per 16 ms window. The four raw microphones take all 8. The mix and its status packet need 2 more, and come from the same pool of 30 buffers in the audio firmware (0x811A0). With 2 left over each window, the pool runs dry after 11 windows, which is where the mix stopped in most runs. Test noise at the speaker endpoint in place of silence changed nothing. Linux reads at the rate the endpoint asks for, and a program can't raise it. Confirmed on a 1414 with a test tool: with the interval changed to 0.5 ms (`bInterval` 3) in the copy of the firmware loaded into the sensor's working memory, the mix came in every window for three runs of 8 s, with sound in it, and no window was lost. `kinect_sensor_echo_cancellation` (off) does the same when it loads the firmware, only in the version this was read in (2.1.810; 0x82324, 0xE5C17026 to 0xE5C12026), and titles then get the mix as it is: the firmware sets its level itself, so `kinect_microphone_gain` would clip it. In Dance Central 3 it came in every window for 45 s, and the title asks for it beside the four microphones. Whether it then leaves out the sound being played hasn't been measured. How the console reads this endpoint isn't known.

## Is the Kinect there?

- `XamNuiGetDeviceStatus` gives one code each for the camera, the motor and the microphones, and flags. Ready is 0 for each and flags 3. Absent is 0xC000009D for each and flags 0. Source: 0x817FC990, 0x817FC750. "Ready" on its own is flag 2 (0x817F9988).
- **Notice 0x60019** carries the same flags. xam sends it once at every game's start. Source: 0x816A94E0. During play it sends 0 about three seconds after the Kinect is lost, 1 while it starts, 3 when it is ready. Source: 0x817F96A8 and 0x817FBB68.
- **The Troubleshooter** opens by itself when a game starts its Kinect code (message 0x2B003) and flag 1 is missing, or flag 4 or 0x40 is set, unless the game says not to with 0x40000000. The game runs on behind it. Source: 0x816F9D7C.
- **When the Kinect is lost**, every waiting frame buffer comes back with an error, and the state (0x00) is 0 until the Kinect is back, then 4. The game sets everything up again by itself. Source: games. The console's exact error code is not confirmed. This code does none of this during play.
- **The sensor's serial number** is twelve characters and a zero (0x817F99A0). We give twelve zeros for every sensor, because the real one would let a game tell one person's Kinect from another's. The calibration card reads it itself, through the first model's device door (`DetroitDeviceRequest`, request 0x770D4, 16-bit characters; source: Kixenia), and gets the same zeros there. The newer model's door (`McaDeviceRequest`) is not answered yet; we report every sensor as the first model.
- `XamNuiGetFanRate` writes nothing when the fan can't be read (0x816F9BF0). We always answer that way.

## Settings a game reads (0x2C00C)

A game asks the system for a setting by name, and gets text back in a buffer it provides. xam has five of the names, all about faces, and not others: 58410B79 asks for 19, and newer games ask for some no xam ever had.

- **xam empties the buffer before it looks the name up**, whatever it then answers. A name it doesn't have gets the error 0x80151802 on a console that isn't on Xbox Live, with the buffer left empty. Source: 0x8180DB88 and 0x81699FD8.
- **Why a game needs that.** Some games ignore what the read returns and parse whatever text the buffer holds. 58410B79 reads five face settings in a row into one buffer that it clears once. If the system leaves the buffer as it was, the next setting reads the one before. Source: 58410B79 at 0x821C71F0.
- **xam's own five** are answered on a console that isn't on Live too. `NuiV1FaceLoRes` and `NuiV1UpFaceLoRes` are `0.0343,0.0397,0.042,0.039,0.037,0.001`. `NuiV1FaceHiRes` and `NuiV1UpFaceHiRes` are `0.038,0.0397,0.042,0.039,0.038,0.001`. `NuiIdCfgVer` is `2`. Source: the table at 0x8160DB9C.
- **What the numbers are.** Distances between two face prints, lower meaning more alike. The first three are the limits for "surely", "clearly" and "maybe" an enrolled player. The fourth is the limit up to which a player is taken for the owner of a face saved with a profile. Games have the same numbers built in, but for the fourth: 0.037 and 0.038 where the system says 0.039. Source: 58410B79 at 0x821C7658, used at 0x821CE8E8.
- A text that doesn't fit the buffer with its end gives 0x8007007A. The size word the game passed is left as it was, whatever the answer.
- This code does the same: the buffer is emptied first, the five get their text, and every other name gets the error.

## "Who is this?" (message 0x2C00D)

There are eight saved player slots. The game compares the person with each and sends four verdicts and four scores a slot; xam decides. Source: 0x8180F3B0.

- **The score is a distance.** Lower is more alike, and -1 means none.
- **The verdicts** are 0 yes, 1 maybe, 2 no, 4 can't tell. The third one leads, and can also be 3.
- **The third being 3** is a strong fit. 0 is too, unless another verdict is no. 1 is a weak fit, and only if the second is yes and none is no.
- **The answer** is the only slot that fits, else the only strong fit, else the only fit whose second verdict is yes. If none fits it is 0xFFFFFFFE, "nobody I know". Otherwise it is 0xFFFFFFFD, "can't tell yet".
- While it can't tell, xam counts a vote for the closest slot. When the game says it is done looking, the slot with the most votes is the answer.
- **The size differs.** 11775 sends 0x108 bytes. Newer versions send 0x128, with a flag for each slot at the end. Both have to be accepted.

## Signing in by face

- With 0x2C001 a game tells xam that it knows a face saved with a profile. xam signs that profile in and ties it to the slot. Source: 0x8180F7A8.
- Each new tie is announced, with 0x2C00F to the game and 0x6001D to everyone. When the game's own call made the tie, it hears 0x2C00F at once, before the call returns. Source: 0x816DAD28 and 0x8180F280.
- **The sign-in box.** A game that finds a face it does not know asks the system to show the sign-in box, and starts learning the face by itself, in a slot that is nobody's. When a profile is picked, xam looks for the player's slot (0x8180F0A8):
  1. Which slot the game has a player in is in every frame the game hands over (message 0x2B002): the third word of the skeleton. -1 there is "not looked at yet", -2 nobody the game knows, -4 being looked at. xam keeps it (0x8180EC70). At -1 it asks the game to look now (0x2C007) and waits up to 5 seconds for the answer (0x2C004). Source: 0x8180EFD0.
  2. The profile has a slot already: the game is asked to enroll the face there again (0x2C006).
  3. The player is in a slot that is nobody's: that slot becomes the profile's, and nothing is enrolled.
  4. Else the game is asked to enroll them in any free slot. It answers with 0x2C003: a result, the tracking ID and the slot it used. xam waits up to 20 seconds, and then tells it to stop (0x2C00E).

  Source: 0x8180EE18 and 0x8180E2B0. **Step 3 is the one that matters later.** Enrolled again, one face is in two slots, both fit equally well when its player comes back, and the game takes the one that is nobody's and asks who is playing.
- **Not the console's:** after 0x2C00F the emulator waits with 0x6001D until the game has handed over a frame with the player as that user (the fourth word of the skeleton, 0xFE for nobody), and two frames more, for half a second at most. 0x6001D says whose slot it is, but only the frames say which player that is. 58410B79 can leave its title screen between the two, if a hand is moving, and then crashes in its main menu because it has no player (0x82695A98, 0x827365B0). On the console its sign-in screen should still be in front at that moment, which is a guess.
- **Not the console's:** with `kinect_first_player_signed_in` on, the first player asked about is signed in as the first user without the box. The game sees the system's screen come and go, as with the box. A game starts learning a new face in the frame it asks for the box, and refuses to enroll it until it is through (0x83010008), so the sign-in waits until the game has saved what it learned (0x2A004, "NuiIdentity"), for up to 4 seconds. The slot the game learned them in is in its next frame, and becomes the profile's. If it is refused all the same, the game asks again and the player is given again, three times in all, then the box comes. Games ask for the same player twice, up to a second and a half apart, so the second time within five seconds gets the same answer (the five is ours). Off by default.
- `XamUserNuiUnbind` unties a player (0x816DAE88). `XamUserNuiGetEnrollmentIndex` gives the slot, or 0xFFFFFFFE for none (0x816DADA8).
- Turning Kinect sign-in off for a profile (`XamUserNuiEnableBiometric`, 0x816DE380) clears profile setting 0x1004004E and deletes the saved face and the profile's identity entry.
- **Ties are kept in memory only.** Nobody holds a slot when the console starts, a user who signs out lets go of theirs, and ties stay from one game to the next. Source: the user records at 0x81AA3D90, 0x816DFFA0 and 0x816DCAB0.
- **A game that registers its handler is told at once** to read the ties (0x2C00F), since some may be from before it started. With a later change the handler gets the user number too, and 0x6001D goes out only once the handler has returned. Source: 0x8180FA80, 0x816E2E30.
- **The session number** (`XamNuiIdentityGetSessionId`) is eight random bytes, made the first time it is asked for and kept until the console is switched off. A game saves what it learned of the players in view under that number, so the next game goes on with it. Under another number it drops that and loads the faces saved with the profiles. Source: 0x8180DAC8, and 373307D9.
- **A game looks at a profile's saved face only while that profile holds no slot.** A tie kept from an earlier start would keep the saved face from ever being compared, and the sign-in box would come every time. Source: 58410B79 at 0x821CE550 and 373307D9 at 0x8282A1D0; the same in four more programs.
- This code does the same, with the emulator's run in place of the console's time switched on. A slot is kept with the profile here, not the user number: it is let go of when its profile is no longer signed in at that number.
- **Which players a game follows.** `XamNuiPlayerEngagementUpdate` picks up to two people: the engaged one first, then the closest across the floor, with somebody already followed counted 0.3 m nearer. The console's Kinect ID setup runs its wave detector once for each player this counts. Source: 0x8198B1E8.
- **The Kinect ID setup draws without waiting for the screen.** Its present parameters ask for immediate presentation (0x80000000 at 0x923025A4), where every Kinect game looked at waits for the vertical blank. Nothing in the console's own D3D holds it back then, so there only the console's slower hardware does. On a fast computer it drew up to 770 pictures a second, and its tracker, which shares the graphics chip, then lost two thirds of the camera's frames. So here, with Kinect on, no title draws more pictures than the console's screen refreshes. That is a stand-in, not what the console does. Source: 0x92232AA8, 0x920FD9A0.

## The system's Kinect screens

- **"Use a controller"**: `XamShowNuiControllerRequiredUI` (0x816C21C8) waits until no other screen is up (0x816E0F60), then shows its box. The game waits until it is closed.
- **The Kinect Guide**: `XamShowNuiGuideUI` (0x816C3590) loads a program of the console's (0x816CAC60) and hands it message 0x21030. The game runs on behind it.

### The on-screen keyboard

`XamShowKeyboardUI` (0x816C1F38) hands its arguments, as they are, to a program of the console's, `vk.xex` (0x917D....).

- **No hand works it.** The program imports nothing of the Kinect's. Ours lets a hand press Cancel and Done, so that nobody is stuck in front of it without a controller.
- **The controller's buttons:** A types the marked key, B and Back cancel, X erases, Y is a space, the shoulder buttons move the cursor, the left trigger changes to symbols and the right one to accents, the left stick pressed is Caps, Start is Done. The D-pad and the left stick move over the keys.
- **A real keyboard types,** and its arrow keys move the cursor, not the marked key. Enter is Done, Escape cancels.
- **The keys:** ten in a row. Letters at 0x917D1A98, with the digits above them. Symbols at 0x917D1B10 and accents at 0x917D1C20 have the digits as well, in a fifth row. Ours leaves the digits on the letters page.
- **Flags of the call:** 0x20000000 marks the text it opens with, and the first thing typed takes its place; moving the cursor keeps it. 0x10000000 starts on Done. The rest (0x87FFFFFF, at 0x917D9600) picks the keys, and 0x80 among them shows dots for a password. Ours does these three. It has one set of keys for all the others.
- **The answer:** the call is done with 0 either way, and the extended error is 0x4C7 (cancelled) when nothing was entered. That is Xenia Edge's answer, not read on the console.

### The Profile page

- **Settings > Profile in the dashboard** calls `XamShowGamerCardUI` (dash.xex 0x92313AC8 and 0x923225EC). xam (0x816C40F0) loads a program of the console's, `gamerprofile.xex`, hands it message 0x21008 and returns at once. `XamShowEditProfileUI` (0x816C4B40) sends the same message for another page of it. The dashboard doesn't import that one.
- **The console's page** has the gamer card, View Games, Edit Profile, Game Defaults, Sign-in Preferences and what needs Xbox Live. The avatar is one step further, in Edit Profile (0x9010CAA0). Ours is one screen: Avatar, Games, Name and Back.
- **Starting the Avatar Editor**: `XamLaunchAvatarEditor` (0x816E2ED0) starts `AvatarEditor.xex` in place of the title with 0x10C bytes of launch data: "EPIX", who opens it, a second number, and up to 127 characters of text. The console's profile page gives 0 and no text (0x9010FFA8). The Editor opens the avatar of the user named there (AvatarEditor.xex 0x920C43A0).
- **By hand**: the dashboard shows the "use a controller" box before it opens the page.
- **The tile beside it, Preferences**, calls `XamShowOptionsUI` (0x816C2BD8, message 0x21015). It opens a page of the console's Guide with notifications, vibration, voice, online status, the family timer and word registration. Ours does nothing there.

### The dashboard by hand and voice

Read in the dashboard of system 17559: `dash.xex` (0x92......), its Kinect library `dashnui.xex` (0x9E......) and xam (0x81......).

- **The hand starts with a wave.** The dashboard looks for one in each player `XamNuiSkeletonScoreUpdate` counts, and never lets a raised hand in without it (0x92184108). A wave is four strokes side to side, each within a second of the last, with the hand not below the elbow. A stroke is three frames above 1.5 m/s or four above 0.7 m/s (0x9E786438 to 0x9E786D08).
- **After the wave** the dashboard names that player to the system with `XamNuiHudSetEngagedTrackingID` (0x92181830), and `XamNuiPlayerEngagementUpdate` gives them back with every frame. Ours does one thing more there, which a console doesn't: a hand that is over 5 cm off its way is put back where it was for one frame, with its wrist and elbow, and let through if it is off its way in the next frame too. While an arm really moves, and for half a second after, nothing is put back: a recorded wave had 12 cm between two frames, and a stroke that loses a frame no longer counts. The dashboard looks for the hand in that frame right after. Its own rule against such throws (0x9E785C30) compares three frames in a row, so on a console it does nothing at 60 pictures a second, where each frame comes twice.
- **`XamNuiSkeletonScoreUpdate`** (0x8198B628) judges the players of a frame: where each stands in the picture, how far they are turned, whether their hands are seen. It keeps the count and the places the dashboard reads. The players have to be told apart from one frame to the next by their tracking IDs.
- **Choosing** is holding the hand still: 1.5 seconds after the hand first shows, then 0.3 seconds on one item, then its ring fills (0x9E78BDC0). **Turning a page** is a swipe (0x927A4B58).
- **What ends it:** any button on a controller, and that press does nothing else (0x92183F48), another player's wave, or the player leaving the picture. A lowered hand only hides the cursor.
- **After a button only a wave brings the hand back. This rule is ours.** The console's dashboard also gives the hand back with no wave: when a system screen closes and its hand was on until then (0x921865DC), and when it knows its last player's face again (0x9218C0A8, 0x9218BA68; read, not seen here). A button pressed in such a screen never reaches it, so a hand put down for a controller would be back when the screen closes. And our own screens over the dashboard took any raised hand, even when a controller had opened them. Now `XamNuiPlayerEngagementUpdate` tells the dashboard from the button on that its player isn't in the picture. It ends the hand as it does for somebody who walked off, and looks for a wave. Our screens over it show no hand circle for as long. A wave ends that, also with one of our screens up: for as long as the hand is away the dashboard keeps getting its frames there (message 0x2B002), where a console gives it none under a system screen. The Guide gesture and a new start of the dashboard end it too. It goes by the dashboard's title ID (FFFE07D1): games, the Avatar Editor and the Kinect ID setup get nothing of it.
- **What the hand on the screen goes by** (dashnui.xex 0x9E781CC8, the same routine as in games; our own screens follow it, `nui_hand_cursor.h`). Every rule counts bodies, none of them time:
  - The hand is measured from shoulders that are held still. Both shoulders and the head stay where they were until the one that moved least has moved by 5 cm. Then they follow by a share that is the meters beyond that, a tenth at most (0x9E783580 to 0x9E783650).
  - Each hand goes through a weighted sum of its last 10 positions, the newest first (0x9E785E58, its weights at 0x9E825240). Across and toward the sensor that is nearly the newest position alone; up and down it smooths.
  - A small move counts for less. Each body the hand moves by a share of the way to its new place: the length of that way, divided by 14.3 cm for each meter the head is farther than half a meter from the sensor, and all of it from there on (0x9E783904 to 0x9E78392C, 0x9E782A88). So the hand on the screen is calm, and behind a hand on its way: about 6 cm at half a meter a second, 2 m from the sensor.
  - With the hand seen in one or none of the last three bodies that distance is four times as long, until it was seen in all three (0x9E783900 to 0x9E783A58). A hand that isn't tracked doesn't move.
  - The dashboard runs the routine once for every picture it draws, about 60 a second, and bodies come 30 times a second, so it gets each one twice. A hand that jumps then shows more than twice as far, and one body with the hand only guessed is enough to make the hand stop and leap. Ours leaves the routine out for a picture with no new body, which a console isn't known to do: the dashboard asks right before it whether automation is on (0x927727F8, `XamIsNuiAutomationEnabled`), and that one question is answered with yes. After a tenth of a second without a new body the routine runs all the same. Nothing else is told so, and no game.
  - The zone a hand moves in is turned outward by 15 degrees from the pointing arm's own shoulder (0x9E77EC28), so no place on the screen needs the hand before the chest, where tracking has it wrong most often. Our own screens have a zone in meters, 50 by 40 cm, with its middle 12 cm outside that shoulder and 15 cm below the shoulders; the console goes by the arm's angle.
  - Ours: the hand held farther toward the sensor points, and the other one takes over after five bodies 10 cm farther forward. Between two bodies the cursor glides, as our screens are drawn more often than bodies come.
- **Speech** starts when `dashnui.xex` is loaded, the Kinect is ready, the language and country are one of 17 pairs (0x92100E80) and flag 0x4 in console setting 7/9 is clear. That flag is the dashboard's own "Speech Recognition" switch (0x9228A498). Nobody has to be signed in or in view.
- **What can be said:** "Xbox" wakes it for 12 seconds, and then the words on the screen work by themselves. "Xbox" and a word in one breath works at any time. The words come from the tiles shown, and "go home", "go back", "next", "previous" and "cancel" are always known where they make sense (0x927B0D58, 0x92100798).
- **How sure it has to be:** with "Xbox", 0.25 for the whole phrase and 0.10 for the word "Xbox"; a word by itself, 0.10 (0x92100F08, 0x927B1988).
- While a system box is open, the dashboard ignores what it hears (0x927B5188).
- **"Open Tray"** has no box on a console: the tray opens, and the tile turns into "Close Tray". Here a game is a file, so with Kinect on a box of ours asks first (`Emulator::ChangeDisc`). The dashboard isn't told of a system box, so it goes on listening, and "Xbox, close tray" closes ours. It still gets its skeleton frames, but `XamNuiPlayerEngagementUpdate` marks the hands and wrists in them as not seen: then it drops the hand (0x9E788C68) but keeps the player. Otherwise it goes on holding a hand over the tile behind the box, which closes the tray again.
- **Pages made for a controller** can't be opened by hand alone. The dashboard asks xam for a message box of type 0x70000, which is the "use a controller" box, and opens the page once the box is answered (0x92333A88).

### The Guide gesture

A game hands xam every tracked frame (message 0x2B002, 0x816ACC68). xam looks in it for the gesture (0x816AC688, 0x8180A0B0). Its limits are set at 0x81809558.

- The body faces the sensor within 32 degrees, and leans less than 9 to the side (0x818098E0, 0x81809AF0).
- The left arm points out to the side and 25 to 65 degrees below level, and not forward or back. The elbow is bent less than 35 degrees. The right arm is down, or not seen. For seated tracking the limits are wider.
- It is held for 3 seconds, with one lost frame forgiven. Then nothing counts for 1.5 seconds.
- **Held**: notice 0x6001A goes to everyone. If a Kinect screen is up, it is asked to close instead. 58410B79 pauses on this notice, and opens the Guide if it was paused already.
- **While anyone holds it**: notice 0x6001B, on every frame.
- While one of the console's programs is up, the answer to 0x2B002 is 0x8301000B. A message box is one of them (0x816C5508, 0x816CAC60). The title then gets no new frames, so the dashboard's own hand stands still, and its Kinect library follows the two players whose tracking IDs xam wrote into the frame at 0xACC and 0xAD0 (0x8198B1E8; in `dashnui.xex` 0x9E5F9850).
- That answer starts once the program is loaded (0x816CD988), a moment after the title was told of the screen (0x816CDD58). 58410B79 asks for the sign-in screen in the same frame in which it starts learning the player's face. Ours loads nothing, so it keeps the frames coming for the whole of the sign-in screen.
- If 58410B79 is still learning that face when the player has picked a profile, it answers the console's own enrollment with 0x83010008 (0x821BAF18) and asks for the sign-in a second time. Whether that happens on a console too is not known.
- Message 0x2B001 starts every hold over, and holds the gesture back for the time it names (0x816AC460).

## Avatars

The console's xam carries a whole avatar library. A game asks for an avatar and gets the skeleton, the models and the pictures.

Since 2026-12-30 the avatar code here is Xenia Edge's own, which was written from this work. What follows is what the console does, and both were written to it.

- **The manifest** is what a profile saves: about a thousand bytes that name the avatar's items. The body is the record at 0x120 and the head the one at 0x140. The check for the body type reads the first (0x8196CA80).
- **Coordinate mode.** A game says at start which way its z axis points. For any mode but 1, xam turns the skeleton and the models around: z is negated, and x and y of each rotation. The Avatar Editor asks for 0. Source: 0x81A975E0, 0x81970830.
- **Vertices** sit on a grid like stacked balls, not a square one. The steps are the model's scale times 2, times sqrt(6) * 2/3 and times sqrt(3), and every other row and layer is shifted. Read as a square grid, faces come out about 15 percent too deep. Source: 0x81970FA0.
- **Seams.** A list in each model names pairs of vertices that have to move as one. The second takes the first's position and bones. Source: 0x81971CA8.
- **Height and weight** change the skeleton and not the models: a scale for each bone from tables, by body type, heavier and thinner apart. The heavier tables count for 0.6. Source: 0x819660A0, 0x81975C00, 0x81974E10, tables from 0x81974EE8, 0x815F87FC.
- **Animations**, the idle movements among them, come from the same pack as the items. xam reads the header and the tables, and hands the packed frames to the game, which plays them. Source: message 0x60000F, 0x81968390, 0x81977310. The dashboard plays some of its own, twelve idles and a sleeping avatar, with the same calls.
- **The pack comes in two layouts.** Both have 1282 places, numbered the same. The one on discs has a header of 0x28 bytes and records of 0xF8, and leaves 203 places empty, the dashboard's animations among them. The one in system update 17559 (`FFFE07DF00000002`) has a header of 0x30 and records of 0x10C, because it has names in 18 languages where the other has 13, and fills 24 more places. The 1079 items both have are the same items exported again: the same IDs, slots and names, and 577 of the 585 models have every vertex in the same position, with normals and bone weights rounded a little differently. Six models, one shirt's colors, four animations and three of the templates that hide the body under clothes really changed. 366 items lost their color table, but in all but that shirt it held only what the model says itself. So an avatar saved with one pack means the same with the other. Avatars here come from the installed system files only, as in Xenia Edge: a disc's pack isn't read. Source: both files, Kixenia for the second layout.
- **Edge light.** Every part of an avatar gets a light for its edges, with a strength of 1.6, that goes with the skin. xam has one for each of 18 skin colors and takes the nearest. Source: 0x81967E08, 0x81968D88.
- **Hair under a hat.** Each of the 90 hairstyles the Avatar Editor offers links to a flatter one, named "(Hat)". xam reads an item together with the ones it links to, so a hairstyle there holds two models: the full one, then the flat one (0x8196A500). If a hat (slot 0x40) is among the parts asked for, the hair is drawn with its second model (0x819669A0). The hat has to be worn and asked for (0x81968150), so the Editor's pictures of hairstyles, head and hair only, show the full hair. What the profile saves is always the full hairstyle, and it is back when the hat comes off. Source: xam 17559, the pack.
- **What is under an item.** An item may hold lists that hide triangles or move vertices of another part, each naming that part by its ID: the body under a shirt, the head under a mask or a helmet. xam goes over all parts and changes the one that is named. The chosen face shapes come in the same form and are taken first, so the item has the last word. Source: 0x81966138, 0x819696B8. Xenia Edge only did it for the body.
- **Colors of a part.** A part keeps the three colors its item came with, or the first set in its file. Only a part whose one slot is the hair takes the avatar's hair color. Costumes, hoods and helmets that cover the hair have the hair's slot among theirs and keep their own. Red, green and blue as a set mean that the picture is drawn as it is. Source: xam 0x81968D88, 0x81968920 and 0x81966450. One difference is left: the console gives a hairstyle the hair color as its first color only, here it is all three, as in Xenia Edge.
- **Players who aren't signed in.** A game can ask how many profiles stored on the console nobody is signed in with (`XamAvatarGetMetadataSignedOutProfileCount`), and for the avatar of each by number (`XamAvatarGetMetadataSignedOutProfile`). The number goes by the order of the profiles on the console, here by their IDs, which is a guess. A profile that has no avatar gives an empty one and 0x80990001. After the last one the answer is 0x80070012 and the game's memory is left alone. Source: 0x819825A8, 0x81982660.
- **Avatars by player ID** (`XamAvatarGetManifestsByXuid`). Up to 16 IDs at once, with an avatar and a result for each: 0, or 0x80990001 and an empty avatar. Only programs with bit 29 of the system flags may ask, others get 0x80070005 at once; none of 22 games looked at has it, and the dashboard does. In 17559 the call sends the wrong message, 0x600003 in place of 0x600004, so its own code at 0x81982588 is never reached that way, and what a console gave in the end isn't known. Here it does what that code does. A player who isn't stored on this computer has no avatar: Xbox Live isn't asked, and what Xenia Edge's online play sends between players holds no avatar. Source: 0x816749C0, 0x81981560, 0x81982588, 0x819823C0.
- **Random avatars**, the Avatar Editor's starting points among them. Each kind of clothing is worn with a chance of its own for each body, hair and faces are ones styled for that body, and hair color goes with the skin. Only items that are offered in the Editor and take a single slot are handed out (0x8197EF08): no dresses, suits or gloves, and not the flat hair that goes under a hat. When a hat comes with it, the avatar's description keeps the full hairstyle; only the drawing changes (see "Hair under a hat"). The Editor takes the hat off and keeps the hair. Source: 0x8197FF28 and its tables from 0x816343C0, Kixenia.
- **Item lists.** `XamAvatarBeginEnumAssets` and `XamAvatarEnumAssets` (messages 0x60000C to 0x60000E) list items in records of 0x2C4 bytes, filtered by kind, by body type and by whether the editor offers them. On the console, items a player downloaded or earned come after the pack's. Which of those two comes first was not confirmed; here the earned ones do. Source: 0x8197CE48, 0x8197BDA0, 0x8197E300.
- **An item's ID** is 16 bytes: the slots it takes, the award's number, where it comes from (the pack, an award, the marketplace, the game itself), the bodies it fits, and the title that gives it. A prop is an item in slot 0x1000. Source: discs, xam, Kixenia.
- **Awards.** A game's own data lists the items it can give, one for each body where the two differ. They go into the player's save data for that game the first time it runs, not earned yet. When the game gives one (message 0xB0071 to app 0xFB), the console marks it earned there, counts it in the profile, and copies the item's package out of the `AvatarAwards` file on the disc, or a title update's if it has one. An award already earned is left alone. Source: 0x8190A3E8, 0x819121D0, 0x81909D30, Kixenia.
- **Stored items** are packages of content type 0x9000 that belong to no profile, kept under the game's title and named after the item's ID in 32 hex digits. Each holds the item (`asset_v2.bin`) and its picture (`icon.png`). Source: 0x816756D0, 0x8196AB10.
- **Older items.** Some early games' packages, Left 4 Dead 2's among them, only have `asset.bin`, made for the first avatar skeleton. A console on its last update can't put those on: it got newer ones from Xbox Live, at `download.xboxlive.com`. **They are converted here instead, when the avatar puts them on, with nothing downloaded.** For clothes, xam holds the numbers that move a point from the second skeleton to the first (0x81643680), and turned around they do the reverse, for the clothes and for the body points the clothes move. Beside the second versions Microsoft made of 12 items from 454108D4 and 58410A23, most points are within 0.5 mm and nearly all within 2 mm; a few in the shirts are up to 5 cm off. Of 718 store items in both forms, 444 kept the same mesh, and in 439 of those at least 90% of the points are within 1 cm; Microsoft remade the others. The Avatar Editor asks for an item's file besides, and shows the item's picture only when it gets both (Editor 0x920BC610), so it is given the older file. It also waits for a list of colors when the package says the item comes in some; one package says so and has none (504507D2), so a converted item is only listed that way when its file has colors. A second version already kept in `xstorage/avataritems` comes first. The Editor opens with an error box as soon as one installed item isn't said to fit the second skeleton. Source: 0x819669A0, Editor 0x92217960, the packages, `xam/avatar_items.cc`, `xam/avatar_skeleton.cc`.
- **Older props.** Their shape and own skeleton are nearly the same in both versions, in 54 props compared. The animation isn't: the item keeps its path, but Microsoft turned the arms, because the second skeleton has arms 7 cm longer and shoulders higher up, and the hands would miss the item. **Here the arms are turned until the palms are where they were, with the elbows bent forward.** No console did this, so the rule is a guess, measured: of the 68 arms Microsoft turned, half of the palms are within 2 cm of Microsoft's, and within 5.5 cm when the animation is left alone. The key frames are written back into the same bits. In the file, the tracks are listed from the last to the first, and in each frame from the first to the last; the frames start after room for 72 tracks. Source: the packages, `xam/avatar_animation.cc`, `ConvertAvatarPoseToNatal`.
- **Props** come with a skeleton of their own, placed and sized by the body's, and may have an animation. xam hands both over beside the models and sets 0x2F4FC bytes aside for them. Source: 0x81966C98, 0x81967628, 0x81970830, Kixenia for the skeleton's format.

## Other small answers

- **`XamPngDecode`** (0x816B11C0, decoder 0x816B0D98) gives four bytes a pixel, in the order alpha, red, green, blue. A picture wider or taller than 2048 fails, and one too big for the buffer gives "out of memory".
- **`XamWriteGamerTile`** leaves the result as the thread's last error, as other calls do (0x81670E08, 0x816A3128). 58410B79 reads that; without it, it said the gamer profile was unavailable.
- **`XamUserProfileSync`** is message 0xB0004 to the console's game services.
- **`XamLrcSetTitlePort`** keeps the port a game gives for remote control, and answers 0 (0x81810508).
- **xam's function 0x4C1**, which our table names as a fitness call, is not one. It reports about the console's hardware (0x81698BF8).

## What nobody here knows

- What the console puts in the timing figures (0x19).
- Which motor event makes it forget the floor on a 1414.
- The exact chip writes the console makes for the face window.
- How often a console's own tracking makes a hand jump.
- What each button of the Kinect Guide's menu does. Only their names were read, from the program's text: mute, settings, sign in, hub, achievements and friends, next to the player's picture, name and gamerscore.
- How any of this differs on a model 1473, apart from its motor, which xam drives another way.
