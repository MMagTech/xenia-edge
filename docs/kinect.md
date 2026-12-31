# Kinect: where it stands, and how to help

This page is for anyone who wants to test, fix or review Kinect support, or Xbox 360 avatars, in this copy of Xenia. How the Xbox 360 itself does these things is in [kinect-console.md](kinect-console.md). How to log, record, replay and compare is in [kinect-testing.md](kinect-testing.md). Setting a Kinect up is in the [README](../README.md#kinect-for-xbox-360).

Kinect is off until a game's own config turns it on with `allow_nui_initialization = true`. While it is off, games are told there is no Kinect, as on Xenia Edge without this work, and the sensor is left alone. Avatars need no setting: they are Xenia Edge's own, and work once the Xbox 360 system update is installed. [`game-configs/`](../game-configs/) has the Kinect line for most of the [games we've tried](kinect-games.md); for others, add it yourself.

The goal is one Kinect that works for every game. We find out what the console does, do the same, and fix nothing for a single game. The work is built on [dcwestra's fork](https://github.com/dcwestra/xenia-edge) of Xenia Edge.

## Where it stands

Updated 2026-12-29. Everything was checked on Linux with one Kinect for Xbox 360 (model 1414). The words in the last column mean:

- **Played**: one person at a TV, with a real Kinect. "Earlier build" means a build made in the days before this code, with some or most of the same changes in it.
- **Hidden run**: the emulator ran by itself, with nobody in front of the Kinect or with no Kinect.
- **Replay**: a recording of one real person was played to the game in place of a Kinect. [What that can and cannot show](#what-a-replay-shows) is below.
- **Not checked**: written from what the console does, not seen working.

| Part | State | Checked |
|---|---|---|
| Tilt motor and floor | A game gets the tilt readings turned to the floor it remembered, and starts with no floor, as on the console. One event of the motor is not copied, see [kinect-console.md](kinect-console.md#tilt-motor-and-floor) | Played: Fruit Ninja Kinect (58410B79) aimed the sensor five times in the first 36 seconds, then left it alone |
| Distances | From the connected sensor's own calibration. If that can't be read, a general formula | Played. Replay: against the general formula, the right hand is seen a little less (88.7 against 91.3 percent of the time in Fruit Ninja Kinect), and the player is found 2 to 3 seconds sooner |
| Color | The color camera exposes as the game asks, and the game reads back what the camera really used. `kinect_color_exposure` does this and is on by default | Played: the replay clips in Kinect Sports (4D5308C9) had normal colors and were well exposed |
| Color window (face sign-in, calibration card) | With the window on, the color chip reads that part of the picture at full detail, at 30 frames a second, as titles get it on the console. `kinect_full_detail_window` does this and is on by default; it needs `kinect_color_exposure`, and is not used while recording. If color stops at a full detail view (half a second, or three exposure times, without a whole frame from the sensor; no less than six frame times, so 600 ms at 10 frames a second and 800 ms at 7.5 or slower; and a full second for its first frame after it was started again), the color stream is started again with the same view, so the picture stays sharp, and the log says what the color stream did. A stop is looked for the moment that time is up, since a title waits only one second for a picture of a face ([kinect-console.md](kinect-console.md#color-settings-0x23-0x24)). Even found on time, a stop during a picture of a face can still cost that picture: finding it takes half a second or more, starting color again takes time too, and the title then needs two more frames. What counts is that color doesn't stop | Hidden, real sensor: the calibration card's window came at full detail and 30 frames a second, and the chip was back to the whole picture after the card was closed. Color once stopped in play the moment the dashboard turned the window on. The cause was an exposure written while the chip changed its view: written then, 28 of 40 changes stopped color; written once a frame showed the view, as it is now, none of 20. An exposure written just before a change stopped none of 40. Starting color again brought the sharp view back after all 28 stops, about 1.3 seconds after the change, when a stop was looked for only once a second. **Not checked on a sensor: that a stop is now found when its time is up, and that a sensor that is only slow isn't started again.** At the TV, the calibration card passed all its targets with the window at full detail |
| Matching color to distance | Games get the color picture as the sensor sends it, and the sensor's own numbers for matching it to depth, as on the console. `kinect_color_matching` does this and is on by default. Without those numbers, or with the setting off, the picture is shifted and scaled by one fixed amount, measured on one sensor for people about 2 m away | **Not checked yet in this form.** The fixed amount: played, as part of every game |
| Frame timing | **Not done.** A game's request to speed up or slow down the camera is accepted, and nothing is sent to the sensor | See [kinect-console.md](kinect-console.md#frame-timing-0x19-0x0f) |
| "Who is this?" and signing in | Each player can be signed in as their own profile, beside the others. On the sign-in screen, each profile is a tile with its picture and name that the hand can hold, and the last tile closes it. A hand that stays where it was when the screen came up chooses nothing. Making a profile takes a controller or a keyboard and isn't offered there. A wrong pick changes whose saves, achievements and avatar are used. The game keeps that face for the profile until the emulator closes. At the next start nobody holds a player slot, as on a console that was switched off: a profile with a face saved by the console's Kinect ID setup is signed in when the game knows that face, and anyone else gets the sign-in box again | Played: one person was let into Fruit Ninja Kinect, with the boxes answered by a test setting, and into Kinect Joy Ride (4D53093B) on an earlier build. Replay: two profiles each kept their own player slot (earlier build). Played, with the screen as it looked before: signed in from the Kinect Guide by hand. Hidden runs with a drawn person, as it is now: a profile, the next page and closing chosen by hand, and a hand kept still signed nobody in. **Not checked: signing in by a saved face, and two real people** |
| The console's Kinect ID setup | The calls it makes are answered | Played: it saved a face with a profile and finished, and after a fresh start the dashboard and Fruit Ninja Kinect knew that face. **Not checked with a second person, or on another day** |
| Kinect Tuner | When a game opens the Troubleshooter, or from the Kinect Guide, a screen offers to find the floor and the best angle, and stays up while it does. The game's own Kinect code does the measuring, and the result is kept for later games (`kinect_tuner_step`, on). With the console's system files installed, Settings > Kinect > Kinect Tuner in the dashboard (or a game's Tuner entry) shows a menu: tracking and play space, the console's own background noise test, the console's own calibration card | Hidden run with a real Kinect, earlier build: the angle was found and saved. Hidden run without a Kinect, drawn recording: the menu opens from the dashboard's Settings and opens the background noise test and the card. Played, with the screen as it looked before: run from the Kinect Guide by hand, and the angle saved. Hidden runs with a drawn person, as it is now: the same, in two games. Kinect Sports opens it itself, with Y on its title screen, and goes on when it is closed |
| "Controller needed" and "Kinect isn't connected" boxes | Stand-ins for two of the console's screens | The first was asked for by Dance Central 3 (373307D9) on a replay, before the box existed. The second is **not checked** |
| Kinect Guide | The arm gesture works: hold the left arm out to the side and about 45 degrees down for 3 seconds, and the game is told as on the console (`kinect_guide_gesture`, on by default). Most games pause, and open the Guide when the arm is held out again on their pause screen. Where a game opens the Guide, a screen of our own comes up with the player's name and picture and a tile for each thing that can be done from there: "Back to game", "Leave game", "Achievements", "Sign in" and "Kinect Tuner". A tile is chosen by holding a hand on it, or with a controller or a mouse. Achievements, Sign in and Kinect Tuner open in the same look and go back to the Guide when they are closed; after a sign-in the game goes on. All of them take the same share of the window whatever its size. A tile that would do nothing is not shown: no "Achievements" in a game without any, no "Sign in" without a profile, no "Kinect Tuner" where the Tuner step can't run. "Leave game" asks once more, then ends the game the way the emulator's own "Return to Dashboard" does: back to the dashboard when that is home, to the game list otherwise, or closes the emulator with `quit_on_title_exit`, see [For front ends](#for-front-ends). It is not the console's own menu, see [Left out on purpose](#left-out-on-purpose) | The gesture's rules were tried on about 13 hours of recorded body tracking and fired only on two real holds. Hidden runs, with a drawn person in place of a Kinect: the gesture was seen and the Guide opened in Fruit Ninja Kinect, Kinect Adventures! and Kinect Sports; the drawn hand chose "Leave game" and "Yes", and the game ended in the game list, and in the dashboard when that is home; a hand kept still on the button did not answer the second question. With the gesture on and off in turn, The Gunstringer lost the same share of tracked frames. The drawn hand also chose every tile of the Guide and of the screens it opens, in Fruit Ninja Kinect and Kinect Sports, in a window of 3840x2160, and each went back to the Guide. Played with a real Kinect: the arm left a game three times out of three; the Guide, every tile of it and the screens it opens by hand in Kinect Sports, with the steadier hand cursor. Since then the cursor stays closer to the hand; played in Fruit Ninja Kinect, it was still jumpy. It cleans the hand up by the console's own rules, and its middle is before the pointing arm's own shoulder, not before the chest: a little farther behind the hand, as in a game. Played with a real Kinect by one person, standing, in the "Open Tray" box: better than it was. **Not played yet: the Guide's own tiles with the cursor as it is now, and these screens with a real controller** |
| On-screen keyboard | Opens where a game asks for text (`XamShowKeyboardUI`), where a game asks for a new profile, and for "Create Profile" in the emulator's Sign In and Profiles windows. A controller works it with the console's buttons, and a real keyboard and the mouse type too. A hand can only press Cancel and Done, and one held over the letters is told to use a controller or a keyboard. For ten seconds after a controller or a keyboard was used, no hand can press anything. With `allow_nui_initialization` off, Xenia Edge's own boxes come up as before | Played: a name for a new profile and one for an outfit in the Avatar Editor, typed with a real controller. Hidden runs: a real keyboard's keys, the mouse, and a drawn person's hand on Cancel, on Done, over the letters and at rest; all four places it opens; and Edge's own boxes with Kinect off. Not confirmed with a real hand |
| The other menus | With Kinect on, everything the emulator puts over a game has the look of the Kinect Guide. The menu on a controller's Guide button has the same tiles, with "More" for full screen, vibration, screenshots, the settings and "Quit Xenia". Back in a screen opened from there leads to that menu again, on the same tile. A game's own questions, its pass code, sign-in for one, two or four players, Profiles, Achievements, Friends, inviting them, changing the disc, Volume and Music are screens of our own, and so are the pop-up notices. All of them work with a controller, a keyboard and the mouse, and show which button does what. A hand works a screen only where the game names the Kinect player it is for, or where the screen was opened by hand. Picture settings, Performance and Debug stay Xenia Edge's windows, in these colors. With `allow_nui_initialization` off, all of Edge's own windows come up as before | Runs without a screen: every screen but Music was opened and worked with a keyboard, most of them with the mouse or a made-up controller, and the message box, Friends and the screens the Guide opens with a drawn person. The friends and the discs were made up. Tried on a TV with a real controller: the menu, Achievements and leaving a game. **Not checked: a real Kinect, two controllers at once, a friend on another console, and Music, which only Windows has** |
| Profile page | Settings > Profile in the dashboard opens a screen of our own, as does a game that asks for the gamer card or the profile editor (`XamShowGamerCardUI`, `XamShowEditProfileUI`). It shows the player's picture, name and score, and four tiles. "Avatar" starts the Avatar Editor for that player, and in a game asks "Leave game?" first. "Games" lists the games played, the last one first, and opens their achievements. "Name" changes the name on the on-screen keyboard. "Avatar" is there only with the system update installed. The Editor and typing need a controller: chosen by hand, those two tiles say so, with a Back for the hand. For ten seconds after a controller was used, no hand can choose anything. With `allow_nui_initialization` off, the calls open and close at once, as in Xenia Edge | Hidden runs. On the dashboard with a made-up controller: the Avatar Editor and back to the dashboard, and a new name, which the dashboard shows at once. Over a title: every page with a controller, a keyboard, the mouse and a drawn person's hand, a controller going on where a hand had to stop, a list of ten games, an empty one, no avatars, and Edge's answer with Kinect off. Not checked: a real Kinect, a real controller or a TV; opening it by hand from the dashboard; two profiles signed in |
| Closing | On a normal close, both cameras and the projector stop, the color camera's settings go back, and the light goes off | Hidden runs with a real Kinect: both cameras read back off, 0.25 to 0.30 seconds after TERM. A person saw the light off on an earlier build. See [For front ends](#for-front-ends) |
| The system update | A game marked as needing a Kinect starts only once the console's system files hold the avatars and the microphones' firmware. Until then a screen offers to download and install Microsoft's update, and the game starts after it. For a controller, the mouse or the keyboard, not by hand | Played: the update was downloaded and installed from the screen, and Kinect Adventures! started. No internet, Cancel and closing it: hidden runs. A front end can have it installed without the screen, see [For front ends](#for-front-ends) |
| Unplugging during play | **Not handled** | See [Left out on purpose](#left-out-on-purpose) |
| Serial number | Every sensor gives a game the same made-up number, twelve zeros, so a game can't tell one person's Kinect from another's | Read back in the code only |
| Voice | Built by dcwestra. The Kinect's own microphones. The Kinect's own way of keeping the TV's sound out of the microphones is there but off by default, see [Known problems](#known-problems) | Played: spoken commands worked in the console's dashboard, with the firmware from the installed system files sent to a Kinect that had been without power. In Dance Central 3's menus "Xbox" worked with the game's music playing, after the Tuner's sound part. Hidden runs of the same game, a recorded "Xbox" over the game's own music in a made-up room, after the Tuner's sound part: heard 6 times of 8, before 2026-12-25 once of 8. **Not checked: "Xbox, pause" during a dance, very loud music, other people talking** |
| The dashboard by hand and voice | With the console's system files installed, the console's own dashboard takes a wave, follows the hand, turns pages with a swipe and opens a tile when the hand is held on it. It listens for "Xbox" and the words on the screen. "Open Tray" asks first: back, or browse files. The second opens the computer's own file window, which only a keyboard or a mouse can work, so it is grayed out and only they choose it: a hand or a controller has Back. A button on a controller puts the hand away, in the dashboard and in our screens over it, until the next wave: a rule of ours, stricter than the console's, see [kinect-console.md](kinect-console.md#the-dashboard-by-hand-and-voice). What needs Microsoft's servers stays shut | Hidden runs: a drawn person waved, turned pages and opened a tile, and a computer's voice went from page to page. Replay: a real person's wave and their "Xbox" were both taken. Played with a real Kinect: "Xbox" opened the bar and a spoken command was taken, though "open games" opened the tray. By hand: a wave, and the "Open Tray" box opened and closed; by voice "Xbox, open tray" and "Xbox, close tray". With a controller alone, into the Avatar Editor and back: no hand came up. Hidden runs only: the wave that brings the hand back after a button |
| Avatars in games | Xenia Edge's own avatar code since 2026-12-30, which was written from this work. Built from the console's avatar pack in the installed system files: the vertices, seams, height, weight and edge light as on the console, and the console's own idle movements. A disc's pack isn't read any more | Played, on our own code before it: the player's avatar in Kinect Sports looked right. On Edge's code, hidden runs only, the build before beside it: the same pictures in Kinect Sports, Kinect Adventures! and 58410A71 |
| The dashboard's avatar on the card's screens | Moves by the console's own idle animations, read from the installed system files | Hidden run, on our own code |
| Random avatars, the Avatar Editor's starting points among them | Dressed with the console's own chances, hair to go with the skin | Hidden run: 100 avatars. Played: a few pages of the Avatar Editor's |
| Hair under a hat | With a hat on, the flatter hair that belongs to the hairstyle is drawn, as on the console. The full hair is back when the hat comes off | Hidden runs: eight hats, each with another hairstyle, on a man and a woman in the Avatar Editor; hat off and on again; saved; and the player's avatar in Kinect Sports. Played: a hat with one hairstyle in the Avatar Editor. Not checked with bought or awarded hair |
| 360 Avatar Editor (584D07D1) | Starts, lists the pack's items, shows and moves the avatar, saves outfits and the avatar | Played with a controller: two outfits saved, one loaded, one deleted. "Save and Exit": hidden run on this code, played on an earlier build. The men's items: hidden run only |
| Avatar awards and props that games give | Kept with the profile, and the item itself stored from the game's disc, as on the console. The Avatar Editor lists them and the avatar wears them | Hidden runs, awards given by a test: three items from Fruit Ninja Kinect and the trophy from Kinect Sports. Listed, put on, saved, and still on after a new start. Not yet seen from a game giving one by itself |
| Avatar clothes from a few early games, Left 4 Dead 2 (454108D4) and Pinball FX2 (58410A23) among them | The games only have them for the first avatar skeleton. They are fitted to today's avatars when they are put on, with nothing fetched from the internet. | Hidden runs in the Avatar Editor with `network_live_local_only` on, a man and a woman: four shirts each, a robe and a dress, given bought items' IDs so that they are listed without playing. Beside the versions Microsoft made of them they look the same, but for one shirt whose colors Microsoft changed. The robe was saved and still on after a new start. The shirts on the four extreme body shapes. Two shirts put in the places of a game's own awards (4D5308C9) and given with the call a game makes: listed in Awards, put on. A shirt and the robe in 58410A71, running and jumping. 79 more that were sold in the store (tops, hats, costumes, glasses, a ring), each looked at in the Editor: right, but for one hat whose only file found is cut short. Not checked: one earned by playing, a TV; shoes or gloves of their own |
| Masks, helmets and full suits over the avatar's own head | The head is hidden or moved as the item says, so no chin, mouth or ear sticks out | Hidden runs in the Avatar Editor, the same items before and after the change, a man and a woman: a round head, a mask, helmets, hoods, a ghost, a mummy and two full suits. Ordinary hats and clothes look as before. Not checked: a TV; in a game |
| Avatar props that only came for the first skeleton (19 sold in the store) | Listed, and held with the arms fitted to today's avatars. Nothing is fetched | Hidden runs in the Avatar Editor, `network_live_local_only` on, a man and a woman: no error box, all 19 shown, also with over 22,000 other items installed. Watched on the man for about ten seconds each: they stay in the hands. Nine props that exist in both versions, the older one beside Microsoft's later one: the same but for small differences in the arms. Not checked: a TV; in a game; an award earned by playing |
| Bought avatar items (packages from the Xbox Live Marketplace) | Listed and worn beside the pack's own, put there with Tools > "Install Content" or by copying the package into `content/0000000000000000/<title ID>/00009000/`. Nothing asks who bought them | Hidden runs. Copied by hand: 15 items listed for a man and 13 for a woman, with costumes, a tee, a mask, a hoodie, jeans and a prop looked at on the avatar; saved, still on after a new start, and worn in a level of 58410A71. Installed from the menu, three packages picked at once: a costume and a prop, put on in the Avatar Editor. Not checked on a TV, or with files off a real console's drive |
| Avatars of profiles that nobody is signed in with | Counted and handed to games that ask, as on the console | Hidden runs with a signed-in man, a woman who isn't signed in and a profile without an avatar: the right number, the woman's avatar byte for byte as her profile has it, and "no avatar" for the third. Kinect Adventures (4D5308ED) asks by itself at its start: before, it got no number and asked no further. No difference seen on its title screen. Not checked: a TV; where a game shows such an avatar; Kinect Sports asking by itself |
| Avatars by player ID | The avatars of up to 16 players whose profiles are on this computer. Online friends have none here | Hidden run in the dashboard, asked by a test: the right avatars, "no avatar" for a profile without one and for an unknown player. Two games without the right to ask are refused. The dashboard wasn't seen asking by itself |
| Gamer Picture in the Avatar Editor | Takes a picture of the avatar, which can become the player's gamer picture. Xenia Edge's own code since 2026-12-30 | Played: it worked, tried by one person |
| PNG pictures (`XamPngDecode`) | Decoded, except for the form that fills a texture header. Xenia Edge's own code since 2026-12-30 | Hidden run, on our own code before it: the Avatar Editor's 108 calls |

"This code" is these changes as they were on 2026-12-21. They were put in a clean order afterwards. The code has changed since. Added on 2026-12-23: the Kinect Guide's "Leave game" button, the Guide gesture on by default, and avatar awards and props. Last, the test for a stopped color stream was changed, and log lines were added. That change was not checked on a sensor: see the Color window row. On 2026-12-30 Xenia Edge's code up to `ae5d45d21` was brought in, with its avatar code in place of ours. That state was checked in hidden runs only, beside the build before it; the rows that were checked again say so.

**If you used an older build:** a value saved in your config file beats a new default. If yours says `kinect_color_exposure = false` or `kinect_guide_gesture = false`, change it to `true`.

### Games

The games played with a real Kinect, and how each went, are in [kinect-games.md](kinect-games.md).

Replays on "this code" of Fruit Ninja Kinect, Kinect Sports, Kinect Joy Ride, Kinect Adventures!, the three Dance Centrals, Just Dance 2019, The Gunstringer and Fantasia: Music Evolved ran to their end with no crash. dcwestra's [README](https://github.com/dcwestra/xenia-edge#kinect-for-xbox-360) lists the games tested there.

### What a replay shows

The recording is of one person in one room. It is not in this repository: **a recording contains pictures of the person and the room**, so one of your own is yours to share or not.

A replay gives every build the same input. It can show which players the game's tracker finds and when, how often the hands are seen, which angles the game asks for, and what it does at sign-in. It can't show how a game feels, whether the hand cursor lands where the hand is, or what a game does once the motor has really moved. So a replay can say "nothing worse than before", and never "better to play".

## Left out on purpose

Things the console does that this code doesn't, looked at and left. Anyone is welcome to take one on.

| What | What a player has today | Why it was left out | What it needs |
|---|---|---|---|
| Fitness: body profile, calories, history (`XamFitness*`) | Dance Central 2 (373307D2), Dance Central 3 and Just Dance 2019 are told fitness isn't available, and count calories for a made-up person of 75 kg, 175 cm and 28 years | Saying "available" without the rest gives a game an empty profile with a weight of 0, which makes the numbers worse | The console's body profile screen (message 0x2103A, opened by xam export 0x4B9), the format of the profile's `FFFE07D1.fit` file, and all the calls together (app 0xFB, messages 0xB0079 to 0xB0089). Also what decides that a title may use fitness (xam 17559 at 0x8193A2D8) |
| Unplugging the Kinect during play | A game started without a Kinect gets a box saying so. If the Kinect is lost during play, the game isn't told, and you have to restart it | A change exists but was never checked against xam, and is too large to bring in unchecked | Checking it against what xam does, and a way to act out a loss without pulling the cable |
| One answer in the face sign-in calls: the code for an entry that isn't there (messages 0x2A004 to 0x2A009) | Face sign-in as it works now | It changes what a game's face code is told. A change there can only be proven with a real face in front of the sensor | Tried with a person before and after |
| Avatar Store in the Avatar Editor | "This feature isn't currently available", as on a 360 that is not on Xbox Live | The service behind it is gone, so there is nothing to connect to | Not wanted |
| The Kinect Guide's own menu | A screen of our own, with our own icons, and only tiles that do something here | The Guide is a program of the console's, which this emulator can't run. Its Mute button has nothing behind it here, and Friends is only in the menu on a controller's Guide button | Running the console's program, or friends to show |
| The rest of the console's Profile page | Our Profile page has the avatar, the games and the name. The gamer picture is changed in the Avatar Editor, to a picture of the avatar, or in the emulator's own window on the computer | Game defaults and sign-in preferences weren't asked for, and the rest of the page needs Xbox Live | Game defaults: games do read them |
| The dashboard's Preferences tile (`XamShowOptionsUI`) | It opens nothing | A page of the console's Guide, for notifications, vibration, voice and the family timer. Not looked into further yet | Finding out which of its settings do something here |
| Typing by hand | The on-screen keyboard is worked with a controller or a real keyboard. A hand presses Cancel and Done | The console's keyboard takes no hand either, and its keys are too small for one | Keys large enough for a hand, on more pages |
| The on-screen keyboard's other sets of keys | One set for every box: letters, digits, symbols and accents. A real keyboard types anything | A game can ask the console for others, those of other languages among them. Which flag means which set wasn't read | Reading `vk.xex` further, from 0x917D9600 |
| The calibration card step | A correction already stored in the sensor is used. With the console's system files installed, the console's own card program runs inside the dashboard, opened from the Kinect Tuner menu. Its result is kept in a file on the computer and used from then on, never written to the sensor | With a real Kinect and a printed card, at full detail: all four targets passed and the result was saved. That run used a lens number 9% too small for the picture the card was found in, so its correction pulled depth 9% too near. With the right one, its measurements agree with the sensor's factory depth within about 1 to 3% | A card run with the corrected lens number |
| The Kinect Tuner's sound part | With the console's system files installed, the console's own sound check runs inside the dashboard, opened from the Kinect Tuner menu. The chat microphone switch it sets is kept in console setting 7/9 | With a real Kinect: every step passes, the background noise test and the microphone calibration (tones through the speakers). In December 2026 the noise test turned down a quiet room; since 2026-12-25 it passed in that room, and the whole part was played to its end on a TV with a real Kinect. The calibration's result is kept in a file on the computer. Sending it to the sensor's working memory at every start, as the console does, is written and off by default (`kinect_send_microphone_calibration`): a real sensor took it twice and its microphones went on as before, but it made no difference | Trying the sensor's own cleaned-up mix (`kinect_sensor_echo_cancellation`, which sends the calibration too) with the TV loud, see [Known problems](#known-problems) |

## Known problems

Small, and open. None stops a game.

- **The hand jumps at times** in the dashboard, the Kinect Guide and the emulator's other screens. In one played session the console's tracker guessed where the hands were in about 30 percent of the frames, and a hand steps about 4 cm when it changes between seeing and guessing. That this is the cause is likely, not proven. The dashboard's hand is much calmer, though not still, since each body reaches its hand routine once and not twice, see [kinect-console.md](kinect-console.md#the-dashboard-by-hand-and-voice). A hand that is elsewhere for a single frame is left out there too (`nui/nui_frame_steady.h`), which adds little. Sitting far back, where the tracker mostly guesses at the hands, the dashboard's hand still moves by itself.
- **Voice commands may be missed when the TV is loud.** Run the sound part of the Kinect Tuner once first: Dance Central 3 takes nothing of its own music out of the microphones without the calibration made there. Games are handed the sound they play, so they can take it out of what the microphones hear. The console also hands that sound to the Kinect, which makes a cleaned-up mix of its own. Here, by default, the Kinect is given silence instead, and games get the plain average of the four microphones in place of that mix. `kinect_sensor_echo_cancellation` (off, Linux only) does it the console's way: in a hidden run of Dance Central 3 with a real 1414, the game got the Kinect's own mix from start to end. For that, the copy of the Kinect's audio firmware loaded into its working memory is changed by one instruction. Nothing permanent is written to the Kinect, which forgets the copy when it loses power. Whether voice commands get better in a loud room hasn't been tried, with it on or off.
- **Hands in front of the chest are picked up less** in Fruit Ninja Kinect than hands out to the sides: tracked 7 to 85 percent of the time against 81 to 97, over five played runs on four builds. A hand close to the body is hard for the depth camera, and no console was there to compare.
- **Avatar Editor: light skin on the feet of a dark-skinned avatar** in open shoes. Seen once on a TV. Not seen again in a hidden look at 35 ready-made avatars, and the cause isn't known.
- **Avatar Editor: dark faces are hard to read.** When this was seen the screen was dimmed, and avatars still lacked the edge light. Not looked at on a TV since.
- **Dashboard: slower with Kinect on, on a slow computer.** Since 2026-12-30 the console's dashboard gets the signed-in player's avatar from Xenia Edge's avatar code, right after sign-in, and draws it in every picture. Hidden runs on a Ryzen 5 5560U: about 18 ms a picture where it was 11, which misses the screen's refresh, so the dashboard ran at about 28 pictures a second where it had about 50, and a drawn person's wave was taken in 2 runs of 5 where it had been 5 of 5. Without the avatar's system file it is as before. On a Ryzen AI 9 HX 370 with a Radeon 890M the same runs gave about 53 pictures a second where it had 59, and the wave was taken in 4 runs of 4 on both.
- **Dashboard: the card's box and the avatar's legs go through each other** on the first of the calibration card's screens.
- **Joy Ride: a square bubble over a player's head stays black** at times during play. Which picture belongs in it isn't known.
- **More tracking frames lost in two replays.** In one replay each, Kinect Adventures! and Fantasia: Music Evolved lost about 8 percent of the tracked frames, against 2.5 percent or less on a build of the day before. Seen once, not repeated and not looked into yet.
- **A game that aims the sensor again loses the player and finds them with a new tracking ID.** The game's own Kinect code starts tracking afresh while the motor moves, so the console most likely does this too.
- **Another program using the graphics chip makes tracking drop frames**, because the game's tracker runs on that chip.

## Reporting a problem

**Kinect and avatar faults only.** That is all this copy looks after.

Before you report anything, ask one question: **does it also happen on the [upstream build](https://github.com/has207/xenia-edge), without our changes?**

| What you see | Where it goes |
|---|---|
| A Kinect or avatar fault | Here |
| Something else, and the upstream build doesn't have it | Here. Our changes may have caused it |
| Something else, and the upstream build has it too | To [Xenia Edge](https://github.com/has207/xenia-edge/issues), described as you saw it on their build |

Please don't send the makers of Xenia, Xenia Canary or Xenia Edge a fault you have only seen on this copy.

Use the [issue form](../../../issues/new/choose). [kinect-testing.md](kinect-testing.md) says what to log and how. In short: say the game and its title ID, the Kinect's model number (on its base), the graphics card and the build, and add the log.

**Look before you share.** Recordings, and the `kinect_*.raw` files that `log_kinect` saves, are pictures of your room. Don't put them in a public place. Logs can hold your profile name, its ID and folder names.

## What would help most

- **A different Kinect.** Everything here was checked on one model 1414. The slim 1473 is not supported yet, and its motor probably needs new code.
- **A second player**, each signing in as themselves.
- **Other games**, above all those from 2013 and later.
- **Other graphics cards.**
- **Someone with a working Xbox 360** who can compare the same game on both.
- **Windows.** The live Kinect is Linux only. What stands in for the console is shared code; what talks to the sensor over USB (`kinect_camera.cc`, `kinect_microphones.cc`) needs a Windows version.

[kinect-testing.md](kinect-testing.md) also says how to test with no Kinect, or without standing in front of one: a drawn person can stand in for you.

## For front ends

For a launcher, a front end or a service that starts this emulator on a machine with a Kinect.

**1. End a game with TERM, or by closing its window. Never KILL. Give it 2 seconds.**

- Closing the window, and TERM, INT and HUP while a sensor is open, stop both cameras and the projector, put back the color camera's settings and switch the light off. Then the process ends as it would have. If the sensor doesn't answer, the process ends 2 seconds after the signal anyway. Without a Kinect, nothing changes. If the program around the emulator has set its own handler for one of these signals, that one is left alone.
- One color camera setting is not put back: the chip's read mode, register 0x021, which is written at every color start and stays until the sensor loses power. A sensor fresh from power-on otherwise gives 15 color pictures a second in place of 30.
- Measured with a real sensor: TERM ended the emulator in 0.25 to 0.30 seconds with both cameras off. On an earlier build, INT, HUP and closing the window did the same, in 0.23 to 0.74 seconds.
- KILL, a crash and any other signal can't be caught. The sensor then goes on streaming, with its projector and light on and its color settings as the game left them, until a program opens it and stops it. The cameras can only be stopped through the camera's own USB interface (045E:02AE), and nothing in this repository does that on its own. The light is point 2.

**2. A Kinect that nobody has opened since power-on blinks green by itself.** The sensor does that before any emulator runs. To have it dark, send it "off" once, at start-up or when it is plugged in: a USB control transfer to the motor, device 045E:02B0, request type 0x40, request 0x06, value 0, index 0, no data. The values are 0 off, 1 green, 2 red, 3 yellow, 4 blinking green, 6 blinking red and yellow. The emulator sends the same (`KinectMotor::SetLed` in `kinect_camera.cc`): green while a game uses the cameras, off when it stops.

**3. The user needs access to three USB devices:** the motor and light (045E:02B0), the microphones (045E:02AD) and the camera (045E:02AE). [`tools/kinect/51-kinect.rules`](../tools/kinect/51-kinect.rules) gives them to the user signed in at the machine, and says how to install it. Plug the Kinect in again afterwards. If the emulator runs as another user, that user needs a rule of its own. A system that runs games as root, such as Batocera, needs none.

**4. The Kinect can be calibrated without a box.** With `kinect_tuner_step_at_start = true`, the first Kinect game of a run that finds the floor also runs the Tuner step once, and the log says how it went ("Kinect Tuner"). Off by default.

**5. A front end can have the emulator close when the player leaves a game.** With `quit_on_title_exit = true`, a game that ends to the dashboard (its own exit, or "Leave game" in the Kinect Guide) closes the emulator, in place of showing the game list or the dashboard. The process ends as it does when its window is closed, so point 1 holds. Off by default.

**6. The boxes of a first start can be answered beforehand.** Four settings do that, all off by default. Each works on the command line and in the config file, there under `[Kernel]`. They are independent of each other.

| Setting | In place of | What it does |
|---|---|---|
| `system_update_file = "/path/SystemUpdate_17559_USB.zip"` | The screen that offers the system update | Installs the update from that file when the emulator starts, before a game, if its files aren't installed yet. If they are, the file isn't looked at. It must be Microsoft's own file, unchanged (115,992,188 bytes, SHA-256 `38885a3ab6b9854fb4fa31d5ddf21a4fddfd4cfb25e219060cfb0c2fb31f208f`), and it is left where it is. A web address isn't taken |
| `first_profile_name = "Player One"` | "No Profiles Found" | With no profile at all, makes one by that name and signs it in. Up to 15 letters, digits and single spaces, a letter first. With any other name the box comes as before, and the log says why |
| `kinect_when_required = true` | A config for each game | Switches `allow_nui_initialization` on for a game marked as needing a Kinect. All other games stay as they are, those that can also use a Kinect among them. A value on the command line comes first |
| `kinect_first_player_signed_in = true` | The first "Who is playing?" | The first Kinect player a game asks about is the profile in `logged_profile_slot_0_xuid`. Everyone after them gets the names. For a front end that knows who pressed Play |

- If `system_update_file` can't be installed, no game starts and the emulator ends with an exit code: 66 no such file, 65 not that update or damaged, 73 couldn't be written (no room, or no right to). The log says which. In every other case it ends with 0, as before.
- `kinect_first_player_signed_in` takes the first player the game asks about, who may be somebody else than the one who pressed Play. "Sign in" in the Kinect Guide puts that right: they choose their own name, and the profile is free for its owner. The game may wait a moment with nothing on the screen, until it has learned the face. It gives the profile once in a run of the emulator. A player the game knows by a saved face isn't asked about at all, and then the next one gets the names.
- Checked in hidden runs: the install, its three exit codes and a second start with the update in place; a profile made, and a name that isn't valid; Kinect Adventures! with `kinect_when_required` on, off, and on with Kinect off on the command line; Fruit Ninja Kinect with a recording of one real player, let in without the names. Played: the same with a real Kinect, started from the dashboard. **Not checked: a second player after the first, and putting a wrong first player right.**

## Changing something

- Start from what the console does. Write in a comment where you learned it: the function's address, the document, or the measurement. If it's a guess, say so.
- One fix, one commit, and nothing for a single game. In code and commit messages a game goes by its title ID.
- Nothing from Microsoft's Xbox development kit, or derived from it. No copied console or game code.
- Used someone's work? Say so in a comment beside the code, with their name, the project, and the file or commit. Say whether you took a fact, followed their code, or copied it, and check that its license allows that. Add it to the credits below.
- No game files, Kinect recordings or pictures in the repository.
- Measure before and after, and put the numbers in the commit message.
- Build as [building.md](building.md) says. Clone this repository, not the one named there. How to send something is in [CONTRIBUTING.md](../.github/CONTRIBUTING.md), how code should look in the [style guide](style_guide.md), and what an AI tool should read in [AGENTS.md](../AGENTS.md).

### Where things are

Each file opens with a comment on what it holds. Search it before reading it through: `nui/kinect_camera.cc` has over 2,500 lines.

**The Kinect**, under `src/xenia/kernel/`

| File | Its job |
|---|---|
| `xboxkrnl/xboxkrnl_usbcam.cc` | The camera requests games send the kernel, and the log of them |
| `nui/pscam_device.*` | The camera as the console's driver has it: frame buffers, streams, color settings |
| `nui/kinect_camera.*` | The real Kinect over USB: cameras, calibration, color chip, motor and light. Also makes and plays recordings |
| `nui/kinect_libusb.h` | What is used of libusb, which is loaded as the emulator runs |
| `nui/kinect_microphones.*` | The Kinect's microphones over USB, and their firmware |
| `nui/nui_microphones.*`, `xam/xam_voice.cc` | The microphones as a game reads them |
| `../apu/audio_capture_queue.h` | The sound being played, handed to a game frame by frame, so it can take it out of the microphones |
| `xam/xam_nui.cc`, `nui.h` | The system's Kinect functions: tilt, floor, device status, whom to follow, the Tuner step |
| `nui/nui_frame_steady.h` | Leaves out a hand that is elsewhere for one frame, for the dashboard, the Kinect ID setup and the Avatar Editor. Its test is `testing/nui_frame_steady_test.cc` |
| `xam/apps/xam_app.cc` | Numbered messages from games, "who is this?" among them |
| `nui/nui_identity.*` | Who is in which player slot |
| `nui/nui_data_store.*` | The saved faces and other data games keep about players |

**What the player sees of the system**

| File | Its job |
|---|---|
| `xam/xam_ui.*` | The system's boxes, and opening the Guide and its screens |
| `xam/ui/nui_guide_ui.*`, `nui_achievements_ui.*`, `nui_signin_ui.*`, `nui_tuner_ui.*` | The Kinect Guide and the screens opened from it, for a hand |
| `xam/ui/nui_menu_ui.*` | The menu on a controller's Guide button; `EmulatorWindow::ToggleGuideMenu` fills it |
| `xam/ui/nui_message_box_ui.*`, `nui_passcode_ui.*` | A game's question, and its pass code |
| `xam/ui/nui_profiles_ui.*`, `nui_players_ui.*` | Profiles, and signing in two or four players |
| `xam/ui/nui_friends_ui.*` | Friends, and inviting them |
| `xam/ui/nui_disc_ui.*`, `nui_volume_ui.*`, `nui_music_ui.*` | Changing the disc, the volume, and which app plays music |
| `xam/ui/nui_notice_ui.*`, `ui/imgui_kinect_colors.h` | The pop-up notices, and the colors of the three settings windows |
| `xam/ui/nui_keyboard_ui.*`, `keyboard_text.h` | The on-screen keyboard, and the line of text on it |
| `xam/ui/nui_profile_ui.*` | The dashboard's Profile page |
| `xam/ui/nui_tray_ui.*` | The box "Open Tray" asks with: back, or browse files. `Emulator::ChangeDisc` in `emulator.cc` opens it |
| `xam/ui/nui_panel_ui.*` | What those screens share: the panel, the tiles, how a hand chooses |
| `xam/ui/system_update_ui.*` | The screen that offers the system update; `Emulator::RequiresKinect` reads the game's mark |
| `nui/nui_hud.*`, `nui/nui_hand_cursor.h` | The hand cursor of our own screens, cleaned up by the rules of the console's, the Guide gesture, the log of tracked bodies |
| `xam/xam_info.cc` | Opening the dashboard's own Tuner parts |

**Avatars**, Xenia Edge's own files since 2026-12-30. Fixes to them go to Edge.

| File | Its job |
|---|---|
| `xam/xam_avatar.cc` | The calls games make |
| `xam/avatar_pack.*` | Reading the avatar pack of the installed system files |
| `xam/avatar_manifest.*` | What a profile saves of an avatar, and random avatars |
| `xam/avatar_assets.*`, `xam/avatar_animation.*` | Building the models, reading the animations, and fitting those of older props |
| `xam/avatar_skeleton.*` | The skeleton games compare theirs with, and what moves clothes and the arms between its two versions |
| `xam/avatar_items.*` | Avatar awards, the items stored from games, and bought items |
| `xam/user_tracker.*`, `xam/xdbf/` | The player's profile files, where awards are kept |
| `xam/xam_image.cc` | `XamPngDecode` and `XamPngEncodeEx` |

**Around them**

| File | Its job |
|---|---|
| `xconfig.*` | The console's settings. The Tuner's result goes to `xconfig/console_nui.bin` in the storage folder |
| `xboxkrnl/title_keys.*`, `xboxkrnl/xboxkrnl_crypt.cc` | The title keys file, and where a game's key is looked up in it |
| `xam/test_input_script.*` | For tests: a controller played from a file |
| `testing/kinect_depth_test.cc`, `nui_hand_cursor_test.cc`, `nui_hud_test.cc`, `title_keys_test.cc`, `../apu/testing/audio_capture_queue_test.cc` | The unit tests of this work |
| [`tools/kinect/testkit/`](../tools/kinect/testkit/) | Recording, replay, comparing builds, and a drawn person who stands in for a player |
| [`game-configs/`](../game-configs/) | The settings Kinect games start with |

Outside `kernel/` this work changed little: timing and locks in `src/xenia/base/`, the check for the system update in `src/xenia/emulator.cc` and `app/emulator_window.cc`, installing it at the start in `app/xenia_main.cc`, sound in `src/xenia/apu/`, the Vulkan pipeline cache in `src/xenia/gpu/vulkan/`, and, with Kinect on, no more pictures than the console's screen would refresh in `src/xenia/gpu/command_processor.cc` (`HoldSwapForVblank`). The list with every commit is in the [changelog](../CHANGELOG.md).

## Credits and sources

Each is also named in the code, beside what came from it.

| Who | What we used | License |
|---|---|---|
| [Xenia](https://github.com/xenia-project/xenia), [Xenia Canary](https://github.com/xenia-canary/xenia-canary) and [Xenia Edge](https://github.com/has207/xenia-edge) | The emulator | BSD, see [LICENSE](../LICENSE) |
| [dcwestra's fork](https://github.com/dcwestra/xenia-edge) | The Kinect, microphone and avatar support everything here is built on. The fork also has a webcam and the computer's microphone standing in for a Kinect, a window that shows what the Kinect sees, and an avatar editor of its own, which are not here. The drawing of people for that webcam is in the test kit, cut down, as `stand-in-body.h` | BSD, the same |
| [Kixenia](https://github.com/davicarlos/kixenia) by davicarlos, code | See the list below | BSD, the same |
| [Kixenia's notes](https://github.com/davicarlos/kixenia/tree/main/docs/kixenia), © 2026 Davi Carlos | What the console's camera driver, xam and avatar library do. Read at commit 20743b2bf, then shortened, translated from Portuguese and partly checked again for these pages and our comments | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| [libfreenect](https://github.com/OpenKinect/libfreenect) by the OpenKinect project | Facts about the sensor's USB commands, registers and depth curve. No code | Apache 2.0 or GPL 2 |
| [ryantimjohn's Kinect page](https://github.com/ryantimjohn/xenia-canary/blob/kinect/docs/nui.md) for Xenia Canary | How a game's Kinect code talks to the camera, to check the camera requests against. No code | BSD, the same |
| [Velocity](https://github.com/hetelek/Velocity) by hetelek and its contributors | How avatar item files are [laid out](https://github.com/hetelek/Velocity/tree/master/XboxInternals/AvatarAsset). No code in the work added here; the lists of clothing names in `xam_avatar.h` that point to it are Xenia's own | GPL 3 |
| Linux, [`drivers/media/i2c/mt9m111.c`](https://github.com/torvalds/linux/blob/master/drivers/media/i2c/mt9m111.c) | The names of the color chip's registers. No code | GPL 2 |
| Micron's datasheet for the MT9M111 (SOC1310) | What the color chip's registers do. Facts only | Micron's |
| Microsoft's public [Kinect for Windows SDK 1.8](https://www.microsoft.com/en-us/download/details.aspx?id=40278) | What its camera driver sends the sensor, and that its depth table has the same shape. No code, and no file of it is here | Microsoft's |
| [stb_image](https://github.com/nothings/stb) by Sean Barrett | Decodes the pictures for `XamPngDecode`. It was already part of Xenia | MIT or public domain |

**What came from Kixenia's code:**

- **Ported**, so close to the original: reading the avatar pack's animations; recording and listing avatar awards; reading a prop's skeleton.
- **Followed closely, written again**: an avatar's height and weight, with its tables of numbers; joining an avatar's seams; the chances and colors of random avatars; choosing the players a game follows; the depth table; averaging the motor's readings.
- **Methods and facts**: reading the motor in the background, the command that stops it, forgetting the floor, turning the tilt readings to the floor, calling the game's tilt code on the asking thread, reading the sensor's calibration, the grid an avatar's vertices sit on, turning avatars for the other handedness, the later layout of the avatar pack, that every avatar part gets an edge light, the Tuner's saved setting, the layout of the color settings, and the color chip's start values and tone curve.
- dcwestra's microphone code follows Kixenia's too, as the fork's README says.
- **The avatar code is Xenia Edge's own since 2026-12-30**, written from this work, and ours was taken out for it. The avatar lines above say where its ideas came from. Edge's commits name dcwestra, Davi Carlos and this copy's author as co-authors.

**The check.** On 2026-12-21 every line added since dcwestra's fork was compared with every source file of Kixenia at commit 20743b2bf, ignoring spaces, very short lines, and lines the fork already had. Of 3,318 different lines, 112 are the same in Kixenia. Over a third are the names and layouts of the console's own functions and data. Most of the others are short everyday lines. The largest group with a shared shape is the code that chooses the players, about 20 lines. A check like this can't see code that was followed but written differently, which is why the list above matters more than the number.

Something missing or wrong in this list? Please say so, and it will be put right.

## Made with AI

Like dcwestra's, the changes here were written by an AI coding assistant, Anthropic's Claude, directed and tested by the owner, [MMagTech](https://github.com/MMagTech). Every commit says so in its last lines. No Xenia developer has reviewed them. Expect mistakes, and please point them out.

For a pull request to Xenia Edge, [its own AGENTS.md](https://github.com/has207/xenia-edge/blob/edge/AGENTS.md) asks for a single commit without the AI as co-author, and a description you wrote yourself.
