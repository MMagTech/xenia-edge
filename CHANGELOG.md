# Changelog

What this copy adds to and changes in [Xenia Edge](https://github.com/has207/xenia-edge), newest first. Each entry is one state of the `kinect` branch that was played on a TV with a real Kinect, unless it says otherwise. Edge's own changes are not listed: "Based on" says which of its commits an entry stands on.

Each entry opens with what a player notices, and the technical part comes under it.

Names in `code` are settings in the config file, or the console's own calls. "xam" is the console's system library; where a line says "as xam does", system version 17559 was read. What was checked, and how, is in [docs/kinect.md](docs/kinect.md); open faults are on the [issues page](https://github.com/MMagTech/xenia-edge/issues).

## Next: old avatar items without the internet

Based on Xenia Edge [`ae5d45d21`](https://github.com/has207/xenia-edge/commit/ae5d45d21).

Not tried on a TV: hidden runs only, in the Avatar Editor and in one game. Not in a release yet.

### What you'll notice

- **Avatar clothes from a few early games can be worn without the internet**, Left 4 Dead 2's shirts among them. Before, they had to be fetched from Microsoft's server first.
- **Old props can be held without the internet too**, 19 of them that were sold in the store among them. Microsoft's server has nothing usable for those 19, and one of them installed was enough for the Avatar Editor to open with "There was a problem changing your avatar's clothes".
- **A few avatar items that didn't appear when put on now do**, 17 of about 21,900 looked at.
- **Chins, mouths and ears no longer stick out through masks, round heads and full suits.**
- **Costumes, hoods and helmets that cover the avatar's hair keep their own colors.** Some parts of them were painted in the avatar's hair color.

### Technical changes

- **Clothes made for the first avatar skeleton are moved to the second when they are put on**, with the console's own numbers for the other direction (`ConvertAvatarVertexToNatal`). Nothing is written to disk. A version already downloaded still comes first.
- **Props made for the first skeleton keep their shape and their own skeleton, and the arms of their animation are turned** so that the hands are where they were, as the second skeleton has longer arms (`ConvertAvatarAnimationToNatal`). The console never did this, so the rule is ours: of the arms Microsoft turned in its later versions of 54 props, half of the hands are within 2 cm of Microsoft's, and without the rule within 5.5 cm.
- **No avatar item is asked of Microsoft's server anymore.** A later version downloaded before still comes first.
- **`XamAvatarGetAssetBinary` gives a title the older file** for such items, when there is no later one. Without it the Avatar Editor never shows the item's picture in the list.
- **Such items are only listed as coming in colors when their file has some.** One package of about 21,900 says so and has none (title 504507D2), and the Avatar Editor waited for its picture forever.
- **Bytes left over after the last part of an item's model are passed over** (`DecompressBlock`). The whole model was thrown away for them, so the item was listed but didn't appear on the avatar. 17 of about 21,900 store items and awards have such bytes, new ones among them.
- **What an item says about the head under it is applied**, as it already was for the body (`AssetsBuilder::BuildModel`), after the face shapes as in xam 17559 (0x81966138, 0x819696B8). About 4,300 of 22,800 items looked at have such lists for the head: some 1,250 hide most of it, the others only move points.
- **Only a part that is hair and nothing else gets the hair color, or its shape for under a hat** (`AssetsBuilder::IsHair`), as in xam 17559 (0x819689F8, 0x81966B20). Every item with the slot of the hair among its slots got it.

## Next: the avatars of players who aren't signed in

Based on Xenia Edge [`ae5d45d21`](https://github.com/has207/xenia-edge/commit/ae5d45d21).

Not tried on a TV: hidden runs only. Not in a release yet.

### What you'll notice

- **Most likely nothing.** Games can ask for the avatars of the profiles on this computer that nobody is signed in with. They were told "done" and got nothing. Kinect Adventures asks at its start, and now gets them; no difference was seen on its title screen.

### Technical changes

- **`XamAvatarGetMetadataSignedOutProfileCount` gives the number of profiles that aren't signed in**, as in xam 17559 (0x819825A8).
- **`XamAvatarGetMetadataSignedOutProfile` gives the avatar of one of them** (0x81982660), or says that it has none, or that there is no such profile.
- **`XamAvatarGetManifestsByXuid` gives the avatars of up to 16 players by their ID**, with a result for each (0x81982588), to programs that may ask. None of 22 games looked at may, and the dashboard may. Only profiles on this computer have one: online play carries no avatars.

## 2026-12-30: Xenia Edge's latest, and its avatars

Based on Xenia Edge [`ae5d45d21`](https://github.com/has207/xenia-edge/commit/ae5d45d21).

Not tried on a TV: hidden runs only. Not in a release yet.

### What you'll notice

- **Everything Xenia Edge added since 2026-12-22**, 78 changes: headset voice chat, Live leaderboards, the mouse in the Avatar Editor, the dashboard coming back at the page a game was started from, and many fixes to pictures drawn above the Xbox 360's resolution.
- **Avatars need no setting.** They are on whenever the Xbox 360 system update is installed. `allow_avatar_initialization` is gone from the game configs.
- **Avatars come from the system update only.** An avatar pack from a game's disc, or one named with `avatar_asset_pack_path`, is no longer read. Without the system update a game gets no avatars, and a note says "Avatars need the system files".
- **A profile without an avatar gets a made-up one that isn't saved.** It was saved to the profile the first time a game asked. It is still the same avatar every time, until one is made in the Avatar Editor.
- **Avatar items of a few early games can be worn**, Left 4 Dead 2's among them: Xenia Edge asks Microsoft's server for the later form of the item, as the console did. With `network_live_local_only` on, nothing is asked for, and they stay as before: listed, but not worn.

### Technical changes

- **The avatar code is Xenia Edge's own**, which was written from this copy's, and ours was taken out for it: `avatar_award.*`, `avatar_stored_items.*` and `xam_avatar_award_enum.cc` are gone, and `avatar_assets.*`, `avatar_skeleton.cc`, `xam_avatar.cc` and `xam_image.cc` are Edge's files. So are `XamLaunchAvatarEditor`, `XamUserProfileSync` and `XamPackageManagerFindPackageContainingIndexedXEX`, and the two fixes of 2026-12-28 and 2026-12-29 (item pictures, the header of an installed item), which Edge took.
- **`allow_avatar_initialization` and `avatar_asset_pack_path` are still taken on the command line and do nothing**, because the emulator refuses to start with a setting it doesn't know, and front ends pass the first today. Neither is written to the config file.
- **`kinect_when_required` switches `allow_nui_initialization` only.**
- **Avatars saved before 2026-12-20 with head and body in each other's place are no longer put right** when read. Every build since then saved them the right way round.
- **In the Kinect look, only the newest of the emulator's own notes is shown.** Edge now stacks them; our painted note has room for one.
- **The console's dashboard now carries the signed-in player's avatar**, as in Xenia Edge. On a slow computer that can halve the dashboard's speed with Kinect on, and a wave is then missed more often: see "Known problems" in docs/kinect.md.
- **Left for later:** Edge's new Voice Chat menu isn't in the Kinect Guide's menu yet. It is in the emulator's own menu bar.

## 2026-12-29: "Install Content" and bought avatar items

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16).

Not tried on a TV: hidden runs only. Not in a release yet.

### What you'll notice

- **Avatar items installed with Tools > "Install Content" can be worn.** Before, the emulator said the item was installed, but the Avatar Editor showed a "!" in its place and wouldn't put it on. **Items installed before this change stay broken until you install them again**, over the old ones.

### Technical changes

- **The header file of an installed avatar item is the package's whole header** (`VirtualFileSystem::ExtractContentHeader`, content type 0x9000 only). It held the content data and the license mask, 332 bytes, so the item's subcategory, colors and skeleton versions were lost. The readers take a whole header already. The header file of every other content type is the same as before, byte for byte.

## 2026-12-28: Every item picture in the Avatar Editor

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16).

Tried on a TV with a controller, by one person, with no shaders saved: the pictures looked at in the Avatar Editor were all there. All 17 were checked in hidden runs only. In `kinect-0.3`.

### What you'll notice

- **No more empty pictures in the Avatar Editor's lists.** The first time a list was opened, an item now and then had no picture, or one with a hole in it: 17 of 917 items in all, nearly all of them accessories, the right beaded earring among them. They came when the list was opened again.

### Technical changes

- **A picture drawn once waits for its shaders, also when several are drawn in a row** (`RenderTargetCache::GetPipelineStandInWaitReason`, Edge's own rule, for every game). While a pipeline is created in the background a draw is skipped or gets a stand-in, which is fine for what is redrawn in every frame. A render target drawn in one of the 4 frames before counted as that. 584D07D1 draws up to eight pictures through one render target in successive frames, each once, so all but the first could stay empty. A render target that was lately copied to an address nothing had been copied to for 4 frames now waits too.

## 2026-12-28: A controller puts the hand away, and "Browse files" is grayed out

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16).

Tried on a TV with a real Kinect, model 1414, and a controller, by one person: the "Open Tray" box, and the Avatar Editor and back with the controller alone, after which no hand came up, and on the dashboard the wave that brings it back after a button. Only in hidden runs: "Browse files" by mouse and keyboard. In `kinect-0.3`.

### What you'll notice

- **"Browse files" in the "Open Tray" box is grayed out.** A hand or a controller can't choose it any more, as the file window it opens can't be closed with either. A keyboard or a mouse chooses it as before.
- **On the dashboard a button on a controller puts your hand away until you wave.** Before, the hand circle came up in the "Open Tray" box, on the Profile page and in our other screens there even if you had never waved, and could choose something while you held the controller. Games are not changed.

### Technical changes

- **A tile can be for a keyboard or a mouse only** (`TileLook::keyboard_only`). It takes no hand, a controller's focus passes it by, and a controller's A does nothing on it if a keyboard had left the focus there.
- **The hand after a button.** The console's dashboard ends its hand with a button too, but gives it back when a system screen closes, and isn't told of a button pressed in one. From a button to the next wave `XamNuiPlayerEngagementUpdate` now tells it that its player isn't in the picture, and our own screens over the dashboard take no hand. It keeps its skeleton frames under them meanwhile, so that it sees a wave there too. Ours, not the console's way, and only for the dashboard (title ID FFFE07D1).

## 2026-12-27: A calmer hand on the dashboard

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16).

Tried on a TV with a real Kinect, model 1414, by one person. In `kinect-0.3`.

### What you'll notice

- **The white hand on the console's dashboard jumps much less.** It isn't still yet. Sitting far back, where the Kinect mostly guesses where your hands are, it can still move by itself.
- The dashboard draws as fast as before. Games are not changed.

### Technical changes

- **The dashboard's hand routine runs once for each body.** It ran for every picture, so twice for each body, and its rules count calls: a jump then shows more than twice as far, and one body with the hand only guessed makes it stop and leap. The dashboard asks right before the routine whether automation is on (0x927727F8, `XamIsNuiAutomationEnabled`) and leaves it out if so. For a picture with no new body that one question is now answered with yes. Ours: a console isn't known to do it. On the bodies of one sitting, run through the routine itself, sudden changes of the hand's move over 15 lines of 720 fell from 218 to 141 a minute.
- **A hand over 5 cm off its way for one single body is put back for that body** (`nui/nui_frame_steady.h`), not while the arm really moves. Ours too, and it adds little: 141 to 132 in that sitting, nothing in the next. Used by the dashboard, the Kinect ID setup and the Avatar Editor.

## 2026-12-27: The hand circle goes by the console's rules

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16).

Tried on a TV with a real Kinect, model 1414, by one person, standing, in the "Open Tray" box. In `kinect-0.3`.

### What you'll notice

- **The hand circle in our own screens is calmer.** The Kinect Guide, "Open Tray" and the other boxes. It follows the hand a little later than before, as the hand in a game does.
- **You point beside you, not across your chest.** The middle of the screen is your hand in front of the shoulder of the arm you point with, a bit to the outside. Before, it was in front of your chest, and that is where the Kinect loses a hand most often: the circle shook and jumped there.
- **A tile lets go sooner.** With your hand clearly beside a tile its ring stops, and with a raised hand beside every tile none is lit.

### Technical changes

- **The cursor's filter is the console routine's** (dashnui.xex 0x9E781CC8, the same code in games), with its own numbers: shoulders and head held while they move under 5 cm, a weighted sum of each hand's last 10 positions, a step that counts by its length against 14.3 cm for each meter the player stands beyond half a meter, four times that for a hand tracked in one or none of the last three bodies, and a hand that isn't tracked stays where it was. The 1 Euro filter is gone. On a made-up hand the filtered positions are the routine's own to a tenth of a millimeter while the hand is tracked, and up to 6 mm off for a few bodies after a guessed one.
- **Once for each new body,** not once for each picture drawn; between bodies the cursor glides.
- **The zone's middle is 12 cm outside the pointing arm's own held shoulder.** The console's zone is turned outward by 15 degrees from that shoulder (0x9E77EC28). One player standing, two sittings: within 10 cm of the middle of the body the hand was over 2 cm off its path in 9 to 15 bodies of 100, on its own side in 1 to 6.
- **Ours still:** the zone is in meters (50 by 40 cm), the hand held farther toward the sensor points, and the other takes over after five bodies 10 cm farther forward. A player who is gone for one frame keeps the cursor.
- Games and the dashboard run their own copy of the routine and are not changed by this.

## 2026-12-27: Five fixes, for `kinect-0.2`

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/ab6dcb131...56b6195ef)

All five were tried together on a TV with a real Kinect, model 1414, by one person.

### What you'll notice

- **"Open Tray" in the dashboard no longer drops you into a file window.** A box asks first. A hand, "Xbox, close tray" or a controller closes it.
- **The Kinect ID setup runs at a normal speed by itself.** On a fast computer it ran far too fast, and lost most of what the Kinect sees.
- **Fruit Ninja Kinect doesn't ask who is playing again** when it loses you for a moment and finds you.
- **Hair no longer comes through a hat**, in the Avatar Editor and in games. The full hair is back when the hat comes off.
- **The hand circle in the Kinect Guide stays closer to your hand.** It is still jumpy at times.

### Changed

- **With Kinect on, a title draws no more pictures than the console's screen would refresh**, also one that never waits for the screen. Not with `guest_display_refresh_cap` off or a `framerate_limit` set. A stand-in: on the console, its slower hardware did this.
- **The hand cursor** (`nui_hand_cursor.h`) is about 0.1 s behind a moving hand, where it was 0.13 to 0.15. A hand held still shakes a little more than before.

### Fixed

- **Signing a player in** uses the slot the game has already learned their face in, as xam does (0x8180F0A8). Before, one face could be in two slots, and the game took the one that was nobody's.
- **An avatar with a hat** is drawn with the second, flatter model of its hairstyle, as xam does (0x819669A0).

### Known problems

- **"Browse files" in the "Open Tray" box** opens the computer's own file window. Only a keyboard or a mouse can close that one.
- **The hand jumps at times**, in the dashboard and in the Kinect Guide.
- **In the dashboard's menus a hand can be followed without a wave** while a controller is in use, and gets in its way. Hold your hands low. Seen on a TV, the cause isn't known yet.
- Not confirmed yet: somebody else stepping in after the first player has left. In runs without a screen the game asked who they are.

## 2026-12-25: "Xbox" over a game's music, and saving a face

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/f52ed9e4e...cc2fffe94)

Tried on a TV with a real Kinect, model 1414: the Kinect Tuner's sound part to its end, "Xbox" in Dance Central 3's menus, and the Kinect ID setup to its end.

### What you'll notice

- **The Kinect Tuner accepts a normal house.** Its background noise test no longer turns down a quiet room.
- **"Xbox" is heard over a game's music.** Run the sound part of the Kinect Tuner once first, to its end (Settings > Kinect > Kinect Tuner in the dashboard). Dance Central 3 needs what it saves.
- **The Kinect ID setup finishes** where it saved your face and then said it couldn't recognize you.

### Changed

- **The four microphones go to games as the Kinect sends them**, no longer 8 times louder. `kinect_microphone_gain` (8) is for their average only, which games get in place of the Kinect's own mix.

### Fixed

- **`XAudioCaptureRenderDriverFrame`** hands a game every frame of the sound being played once and in order, after a wait that is the same at every start. Before, 10 to 47 of 100 frames came twice and as many never.
- **The color camera's own white balance is off while a game sets the exposure by hand.** Left on, it undid the exposure within a second, and pictures of a face came out with another brightness than the game had settled on.

### Known problems

- During a dance, Dance Central 3 listens only for "Xbox, pause" in one breath. That hasn't been tried over a song yet.
- Not confirmed yet: a second person's face, a face on another day or in other light, and the microphones as they are in games other than Dance Central 3.

## 2026-12-25: Menus that lead back

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/3079a17c8...cc9d34d82)

Going back to the menu, and its fade, were tried on a TV with a controller, on the dashboard. The gliding lists were checked only in runs without a screen, with a keyboard, a mouse and a made-up controller.

### What you'll notice

- **Back goes one step back.** In a screen opened from the Guide button's menu it leads to that menu again, on the same tile, and no longer to the game. "No, keep playing" still goes to the game.
- **Lists glide** to the next row and stop at their ends.
- **Menus fade in**, over about a tenth of a second.

### Changed

- **`EmulatorWindow::ToggleGuideMenu`** remembers the entry a screen was opened from. A screen opened with its own key goes back to the game, as before.
- **`NuiPanelUI`** has the fade and the glide, so every screen in this look has them. Picture settings, Performance and Debug stay without a fade.

### Known problems

- Not confirmed yet: Friends opened from the menu, joining a friend's game from there, and Music, which is only there on Windows.

## 2026-12-25: Settings for front ends

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/c92041d79...0ea82a095)

The first player signed in without the names was tried on a TV with a real Kinect, in Fruit Ninja Kinect. The other three were checked in runs without a screen.

### What you'll notice

- **Nothing, until you switch one of them on.** They are for launchers and front ends, and for a machine without a keyboard.
- **The system update can be installed without the box**, from a copy of Microsoft's file on the computer.
- **The first Kinect player can be the person who pressed Play**, without picking a name.
- **Kinect can switch itself on** for the games that need one.
- **A first profile can be made without typing a name.**

### Added

- **`system_update_file`**, **`kinect_first_player_signed_in`**, **`kinect_when_required`**, **`first_profile_name`**: what each does, and the exit codes, is in [docs/kinect.md, For front ends](docs/kinect.md#for-front-ends).

### Fixed

- `kinect_dialog_auto_buttons = 0`, for tests, keeps whoever is signed in again. Since 2026-12-24 it pressed "More" on the sign-in screen, over and over.

### Known problems

- Not confirmed yet: a second person after the first, who should get the names, and putting a wrong first player right in the Kinect Guide.

## 2026-12-25: The menus in one look

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/450d7a682...16d86d95f)

Tried on a TV with a real controller, on the dashboard and in a game. By hand it was checked only in runs without a screen, with a drawn person.

### What you'll notice

- **Everything that comes up over a game looks like the Kinect Guide now:** a game's own questions, signing in, Profiles, Achievements, Friends, changing the disc, the pass code, Volume and Music.
- **The Guide button on a controller opens a menu with large tiles**, made to be read from the couch. "More" has full screen, vibration, screenshots, the settings and "Quit Xenia".
- **Every screen shows which button does what.** All of them work with a controller, a keyboard and the mouse.
- **Two or four players can sign in on one screen**, each with their own controller.
- **The pop-up notices match**, for achievements, a game's own messages, screenshots and vibration.
- **Picture settings, Performance and Debug** are the same windows as before, in the new colors.
- **The Guide button closes the menu again**, and a mouse that lies still marks nothing, so "Quit Xenia?" always starts on "No".
- **A hand works a screen only where the game opened it for a Kinect player**, or where you opened it by hand.

### Added

- **`nui_message_box_ui`, `nui_passcode_ui`**: `XamShowMessageBoxUI` and what stands on it, such as the storage and store boxes.
- **`nui_menu_ui`**: the menu on the Guide button. Its actions are the ones of Edge's menu.
- **`nui_profiles_ui`, `nui_players_ui`**: Profiles, and `XamShowSigninUI` for two or four.
- **`nui_friends_ui`, `nui_disc_ui`, `nui_volume_ui`, `nui_music_ui`**: friends and invites, the disc, volume and music.
- **`nui_notice_ui`**: draws Edge's notifications, through a hook in `ImGuiNotification`.

### Changed

- With `allow_nui_initialization` off, Edge's own windows come up as before.
- The box for changing the disc says which disc the game asked for, and starts on it.
- `XamShowNuiFriendsUI` opens Friends for the player's hand too.

### Known problems

- B on a screen opened from the Guide button's menu goes back to the game, not to the menu.
- With a controller, a long list moves a whole row at once.
- Not confirmed yet: these screens by hand with a real Kinect, two controllers at once, a friend on another console, and Music, which only runs on Windows.

## 2026-12-25: The dashboard's Profile page

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/a7a27e401...a1ed33da8)

**Not played on a TV yet.** It was checked in runs without a screen, with a made-up controller and a drawn person.

### What you'll notice

- **Settings > Profile in the Xbox dashboard opens something now.** It shows your picture, name and score, with four tiles: Avatar, Games, Name and Back.
- **Avatar opens the Avatar Editor.** Inside a game you are asked "Leave game?" first.
- **Games lists what you have played**, the last game first. Choose one to see its achievements.
- **Name changes your name**, on the on-screen keyboard.
- **It works by hand too**, except for the two things that need a controller, the Avatar Editor and typing. Those tiles tell you to pick one up, and a hand can always go back.

### Added

- **The Profile page** (`nui_profile_ui`): opens for `XamShowGamerCardUI` and `XamShowEditProfileUI`. With `allow_nui_initialization` off, both answer as Edge does. The Avatar tile is there only with the system update installed and `allow_avatar_initialization` on.
- **`XamLaunchAvatarEditor`**: starts the installed Avatar Editor for one user, with the launch data xam gives it.

### Known problems

- Not confirmed yet: a real Kinect, a real controller, and opening the page by hand from the dashboard, where the plain "Controller needed" box comes first.
- The Preferences tile beside it still opens nothing.

## 2026-12-25: An on-screen keyboard

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/d1983a02c...b9d65c143)

### What you'll notice

- **You can type a name from the couch.** Wherever a game or the emulator asks for a name, a keyboard fills the screen: for a new profile, or an outfit in the Avatar Editor.
- **It works with a controller.** A types the marked letter, X erases, Y is a space, Start is Done and B is Cancel. Press the left stick in for capitals; LT has the symbols and RT the accents. A real keyboard and the mouse type too.
- **By hand you can press only Cancel and Done**, so nobody without a controller gets stuck there. The letters are too small for a hand.

### Added

- **The on-screen keyboard** (`nui_keyboard_ui`): opens for `XamShowKeyboardUI`, for a title that asks for a new profile, and for "Create Profile" in the Sign In and Profiles windows. With `allow_nui_initialization` off, Edge's own boxes come up as before. Three flags of the call do what they do in the console's `vk.xex`: 0x20000000 marks the starting text, 0x10000000 starts on Done, and 0x80 shows dots for a password.

### Changed

- When the marked key can't be pressed any more, as Done once the last letter is erased, the mark goes back to the key the keyboard opened on.
- For ten seconds after a controller or a real keyboard was used, no hand can press anything on the keyboard.

### Known problems

- One set of keys for every box. A game can ask the console for others, those of other languages among them.
- Not confirmed yet with a real Kinect: Cancel and Done by hand.

## 2026-12-24: One download for avatars and voice

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/7655efa3e...f47a3f98e)

### What you'll notice

- **Avatars and voice need one thing only: the Xbox 360 system update**, a free download from Microsoft that the emulator installs for you. No game disc with avatar files on it, and no setting to fill in.
- **A game that needs a Kinect offers to install the update** if you haven't yet. Choose Install, and the game starts by itself when it's done. Until then these games don't start.
- Hairstyles, eyes and other face parts may stand in another order in the Avatar Editor. That is the order in Microsoft's newer file. Saved avatars stay as they are.
- The ready-made avatars in the Avatar Editor no longer lose their hair by mistake. An avatar you saved without its hair stays so until you choose a hairstyle.

### Added

- **The system update screen** (`system_update_ui`): a title whose executable is marked as unplayable without Kinect (bit 0x40 of header 0x30100) starts only when the installed system files hold the packages `FFFE07DF00000001` and `FFFE07DF00000002`. The screen downloads and installs through Edge's own installer. Unattended runs start the title without asking.

### Changed

- **Avatars come from the installed system files first**, then from a pack that a title's disc installed. `avatar_asset_pack_path` still goes before both. The later layout of the pack is read in full.
- **The microphones' firmware is found in the installed system files.** `kinect_audio_firmware_path` still goes first.

### Fixed

- Random avatars are put together the way the console does it: a hat no longer swaps the hairstyle for the short one that goes under hats, and only items that take a single place are handed out, so no dresses, suits or gloves.
- When a screen of the Guide's kind puts other tiles in place of the marked one, the first is marked again, so A and Return go on working.

### Known problems

- Not tried yet on a TV: the player's own avatar in Kinect Sports and Kinect Joy Ride with the avatars from the update.

## 2026-12-24: The Kinect Guide

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/46c36a7f2...2d5422ea9)

### What you'll notice

- **Hold your left arm out in a game and a proper menu opens:** go back to the game, leave it, look at your achievements, sign in or run the Kinect Tuner, all by hand.
- The menu's screens share one look and fill the TV, on a 4K one too.
- Closing one of them brings you back to the menu, not to the game.
- The hand circle no longer shakes. It can trail your hand a little.
- A new screen waits until you move your hand, so a resting hand doesn't choose anything by mistake.

### Added

- **A Kinect Guide of our own** in place of the plain box behind `XamShowNuiGuideUI`: tiles for back to the game, leave it, achievements, sign in and the Kinect Tuner. A tile is there only when it can do something. It works by hand, mouse, keyboard and controller ([`11193c099`](https://github.com/MMagTech/xenia-edge/commit/11193c099)).
- **Achievements, Sign in and Kinect Tuner as screens like the Guide** (`nui_achievements_ui`, `nui_signin_ui` and `nui_tuner_ui`, on a shared base, `nui_panel_ui`). They take the same share of the window at any size. The Tuner's says what it does while it looks for the floor ([`de01bccba`](https://github.com/MMagTech/xenia-edge/commit/de01bccba)).
- **`quit_on_title_exit`** (off): the emulator closes when a title exits to the dashboard or the player leaves it from the Guide. For front ends that start one title at a time ([`11193c099`](https://github.com/MMagTech/xenia-edge/commit/11193c099)).

### Changed

- Closing a screen that was opened from the Guide goes back to the Guide. Opened by a title, it goes back to the title ([`de01bccba`](https://github.com/MMagTech/xenia-edge/commit/de01bccba)).
- **The hand cursor** in the emulator's own Kinect screens goes through a 1 euro filter, and what is drawn glides to the result on a critically damped spring. It no longer shakes or moves in steps. Titles and the dashboard draw their own cursors and are not affected ([`5c72c3356`](https://github.com/MMagTech/xenia-edge/commit/5c72c3356)).
- A button keeps the hand while the ring around the cursor touches it, so a tracked hand that trembles past the edge doesn't start the hold over ([`7cb327dda`](https://github.com/MMagTech/xenia-edge/commit/7cb327dda), [`68bfba987`](https://github.com/MMagTech/xenia-edge/commit/68bfba987)).
- A screen the hand opened chooses nothing until the hand has moved, and one jump of the tracked hand doesn't count as a move. A resting hand could drift onto "Yes, leave" before ([`9fa82bd34`](https://github.com/MMagTech/xenia-edge/commit/9fa82bd34), [`9cd0dc09e`](https://github.com/MMagTech/xenia-edge/commit/9cd0dc09e)).
- "Create Profile" is no longer offered in the sign-in screen for a hand, since typing a name takes a keyboard ([`7cb327dda`](https://github.com/MMagTech/xenia-edge/commit/7cb327dda)).
- Edge's own sign-in and achievements windows are as upstream has them again ([`de01bccba`](https://github.com/MMagTech/xenia-edge/commit/de01bccba)).

### Fixed

- Achievements and sign-in came up without the hand in titles that open the Guide for player 0, such as Kinect Sports ([`31263fc32`](https://github.com/MMagTech/xenia-edge/commit/31263fc32)).
- A on a controller and Return did nothing on a new screen until a direction was pressed, though a tile was marked ([`a4870e4c1`](https://github.com/MMagTech/xenia-edge/commit/a4870e4c1)).

### Known problems

- The hand cursor trails a little behind the hand.
- Not tried yet: these screens with a real controller, and a title that opens the sign-in by itself since the new look.

## 2026-12-24: First version in one place

Based on Xenia Edge [`26bd53a16`](https://github.com/has207/xenia-edge/commit/26bd53a16). [All changes](https://github.com/MMagTech/xenia-edge/compare/26bd53a16...46c36a7f2)

dcwestra's Kinect and avatar work, moved onto a current Xenia Edge, with everything added to it since. Who each part comes from is in [Credits and sources](docs/kinect.md#credits-and-sources).

### What you'll notice

- **Play Kinect games with a real Xbox 360 Kinect.** The game sees you, follows your hands and tilts the sensor by itself.
- **Your own Xbox avatar** is in the games that show one, and the console's Avatar Editor changes it.
- **The Xbox 360 dashboard** can be used by hand and by voice.
- **Voice commands** work in a quiet room.
- **Games can know you by your face** and sign you in. Not every time yet.
- **Hold your left arm out to leave a game**, without touching a controller.
- The Kinect's lights go off when you close the emulator.
- The Gunstringer no longer stops soon after its start.

### Kinect: camera and motor

- **Kinect for Xbox 360 on Linux through libusb** (tested with model 1414): depth, color, tilt motor and accelerometer behind the console's camera device, for titles' own skeleton tracking. Built without libusb's development files ([`419d8e19d`](https://github.com/MMagTech/xenia-edge/commit/419d8e19d), [`b387742a6`](https://github.com/MMagTech/xenia-edge/commit/b387742a6)).
- **Color exposure as titles ask** (`kinect_color_exposure`, on): camera request 0x23 sets the sensor's exposure time, gains and metering window, and 0x24 reads back what it holds. The console's tone curve and start-up registers are written too ([`2791a7da5`](https://github.com/MMagTech/xenia-edge/commit/2791a7da5), [`ca6237629`](https://github.com/MMagTech/xenia-edge/commit/ca6237629), [`e0ae6dd19`](https://github.com/MMagTech/xenia-edge/commit/e0ae6dd19), [`7b31183f0`](https://github.com/MMagTech/xenia-edge/commit/7b31183f0), [`c81a2bfd4`](https://github.com/MMagTech/xenia-edge/commit/c81a2bfd4), [`4b5de4c2d`](https://github.com/MMagTech/xenia-edge/commit/4b5de4c2d)).
- **Color window at full detail** (`kinect_full_detail_window`, on): the part of the picture a title zooms in on comes from the sensor's 1280x960 picture, at 30 frames a second, where it was enlarged from 640x480 ([`2d2f0aca7`](https://github.com/MMagTech/xenia-edge/commit/2d2f0aca7)).
- **A stopped color stream is found and started again** at the same view, within the one second a title waits for a face picture. Nothing else is written to the color chip while a view comes in, which was the cause ([`ed233d281`](https://github.com/MMagTech/xenia-edge/commit/ed233d281), [`e685388b1`](https://github.com/MMagTech/xenia-edge/commit/e685388b1), [`98b8bd27f`](https://github.com/MMagTech/xenia-edge/commit/98b8bd27f), [`5787f8b12`](https://github.com/MMagTech/xenia-edge/commit/5787f8b12), [`7e240fc5e`](https://github.com/MMagTech/xenia-edge/commit/7e240fc5e), [`f1d23e0b3`](https://github.com/MMagTech/xenia-edge/commit/f1d23e0b3), [`15ee057a4`](https://github.com/MMagTech/xenia-edge/commit/15ee057a4)).
- **Color matched to depth by the sensor's own numbers** (`kinect_color_matching`, on): titles get color untouched and the sensor's registration data, as on the console. Off, color is enlarged and shifted by a fixed amount ([`36da84569`](https://github.com/MMagTech/xenia-edge/commit/36da84569)).
- **Depth table from the sensor's own calibration** (request 0x18), for 0.8 to 4 m, in place of one formula for every sensor ([`24bc1c763`](https://github.com/MMagTech/xenia-edge/commit/24bc1c763)).
- **Tilt status as xam hands it:** the motor is read every 15 ms on a thread of its own, with means over 30 and 60 reads, the motor's states, the "floor forgotten" latch, and gravity turned to the remembered floor. A title's main thread no longer waits on USB ([`365bb3e76`](https://github.com/MMagTech/xenia-edge/commit/365bb3e76), [`f25f39eb2`](https://github.com/MMagTech/xenia-edge/commit/f25f39eb2), [`75fe15cf9`](https://github.com/MMagTech/xenia-edge/commit/75fe15cf9), [`addb77211`](https://github.com/MMagTech/xenia-edge/commit/addb77211), [`36a6db1ef`](https://github.com/MMagTech/xenia-edge/commit/36a6db1ef)).
- The sensor is left stopped, with projector and light off, on a signal, when the window is closed and when a title ends the process ([`e6a2cc326`](https://github.com/MMagTech/xenia-edge/commit/e6a2cc326), [`a982d3a15`](https://github.com/MMagTech/xenia-edge/commit/a982d3a15), [`8935150ac`](https://github.com/MMagTech/xenia-edge/commit/8935150ac)).
- Register writes the camera doesn't answer are tried up to four times ([`5e46242c5`](https://github.com/MMagTech/xenia-edge/commit/5e46242c5)).
- With no sensor, a title gets xam's answers and the player a box that says so. With `allow_nui_initialization` off, every answer is Xenia Edge's ([`53c69d074`](https://github.com/MMagTech/xenia-edge/commit/53c69d074), [`9241be3f0`](https://github.com/MMagTech/xenia-edge/commit/9241be3f0), [`e535033ac`](https://github.com/MMagTech/xenia-edge/commit/e535033ac)).

### Kinect: players, faces and sign-in

- **Each player signs in as their own profile**, enrolled in their own slot. The box a title opens shows only the profiles and a way out, so nobody's face is saved to someone else's profile ([`b872b1be8`](https://github.com/MMagTech/xenia-edge/commit/b872b1be8), [`f63d4ce73`](https://github.com/MMagTech/xenia-edge/commit/f63d4ce73), [`ff1b5b202`](https://github.com/MMagTech/xenia-edge/commit/ff1b5b202)).
- **Slots and the Kinect ID session number live for one run of the emulator**, as on a console until it is switched off. Titles look at a saved face only while its profile holds no slot, so slots kept in a file had stopped faces from being recognized ([`20abd4c24`](https://github.com/MMagTech/xenia-edge/commit/20abd4c24), [`b6e6d7702`](https://github.com/MMagTech/xenia-edge/commit/b6e6d7702), [`09c310c53`](https://github.com/MMagTech/xenia-edge/commit/09c310c53)).
- xam's own five face settings are answered by name (message 0x2C00C) ([`8b61a345f`](https://github.com/MMagTech/xenia-edge/commit/8b61a345f), [`398f447f4`](https://github.com/MMagTech/xenia-edge/commit/398f447f4)).
- Changes of a binding reach the title's identity runtime at once and one after the other, and none is left running when the title ends ([`065aa8055`](https://github.com/MMagTech/xenia-edge/commit/065aa8055), [`db1f115bf`](https://github.com/MMagTech/xenia-edge/commit/db1f115bf)).
- **The console's Kinect ID setup (584D07D7) runs:** the biometric calls, the system package lookup and the player count its wave step needs ([`31d8d98b9`](https://github.com/MMagTech/xenia-edge/commit/31d8d98b9), [`47b06fb04`](https://github.com/MMagTech/xenia-edge/commit/47b06fb04), [`dec3e755c`](https://github.com/MMagTech/xenia-edge/commit/dec3e755c), [`683b5626e`](https://github.com/MMagTech/xenia-edge/commit/683b5626e)).
- **The Guide gesture** (`kinect_guide_gesture`, on): the left arm out and 45 degrees down for 3 seconds, found in titles' skeleton frames with xam's limits ([`766016df5`](https://github.com/MMagTech/xenia-edge/commit/766016df5), [`47dc5a3fe`](https://github.com/MMagTech/xenia-edge/commit/47dc5a3fe)).
- Under a system screen, titles are told so (0x8301000B) and whom to follow meanwhile. Under the sign-in their frames go on ([`94a1cb663`](https://github.com/MMagTech/xenia-edge/commit/94a1cb663), [`52fecc391`](https://github.com/MMagTech/xenia-edge/commit/52fecc391), [`b259017f1`](https://github.com/MMagTech/xenia-edge/commit/b259017f1)).
- `XamShowNuiControllerRequiredUI` and message box type 7 show the "use a controller" box. The Friends, Party and Community Sessions screens are refused, as without Xbox Live; a title that opened one crashed before ([`fed48ff56`](https://github.com/MMagTech/xenia-edge/commit/fed48ff56), [`bfc87785a`](https://github.com/MMagTech/xenia-edge/commit/bfc87785a), [`a64f67e18`](https://github.com/MMagTech/xenia-edge/commit/a64f67e18)).

### Kinect: Tuner and calibration

- **The Tuner's floor and tilt step** (`kinect_tuner_step`, on) lets the running title's own Kinect runtime find the floor, and keeps the result in console setting 7/9, which lasts between runs. `kinect_tuner_step_at_start` (off) runs it once without a box, for front ends ([`06b3e5564`](https://github.com/MMagTech/xenia-edge/commit/06b3e5564), [`31053dec5`](https://github.com/MMagTech/xenia-edge/commit/31053dec5), [`598018882`](https://github.com/MMagTech/xenia-edge/commit/598018882), [`480a1f3b7`](https://github.com/MMagTech/xenia-edge/commit/480a1f3b7)).
- **The Tuner's menu** opens the console's own background noise test and calibration card in the installed dashboard ([`0bd4d0a84`](https://github.com/MMagTech/xenia-edge/commit/0bd4d0a84), [`c6d2d21ad`](https://github.com/MMagTech/xenia-edge/commit/c6d2d21ad), [`a05a5bac4`](https://github.com/MMagTech/xenia-edge/commit/a05a5bac4), [`9ad23565a`](https://github.com/MMagTech/xenia-edge/commit/9ad23565a)).
- **The calibration card measures and its result is kept**, in a file on the computer; nothing is stored in the sensor. The lens numbers fit the picture titles get ([`7e03b2d15`](https://github.com/MMagTech/xenia-edge/commit/7e03b2d15), [`66bd414cc`](https://github.com/MMagTech/xenia-edge/commit/66bd414cc), [`0f9bd0a72`](https://github.com/MMagTech/xenia-edge/commit/0f9bd0a72), [`40ca2e479`](https://github.com/MMagTech/xenia-edge/commit/40ca2e479), [`c075897b5`](https://github.com/MMagTech/xenia-edge/commit/c075897b5)).

### Kinect: microphones and voice

- **The microphone array** (`kinect_microphone`, `kinect_microphone_gain`), for voice commands. It needs the console's audio firmware, which you supply: `kinect_audio_firmware_path` ([`7c675add0`](https://github.com/MMagTech/xenia-edge/commit/7c675add0), [`2260cc0ee`](https://github.com/MMagTech/xenia-edge/commit/2260cc0ee)).
- The array's state and calibration as the Tuner's sound part asks for them. `kinect_send_microphone_calibration` (off) sends the kept result to the sensor ([`6fb013944`](https://github.com/MMagTech/xenia-edge/commit/6fb013944), [`758cc0ea7`](https://github.com/MMagTech/xenia-edge/commit/758cc0ea7)).
- `kinect_sensor_echo_cancellation` (off): the sensor takes the sound being played out of its own mix. It changes a copy of the firmware in the sensor's working memory only ([`cfef8a575`](https://github.com/MMagTech/xenia-edge/commit/cfef8a575)).

### Dashboard

- **The dashboard can be used by hand:** `XamNuiSkeletonScoreUpdate` and `XamNuiSkeletonGetBestSkeletonIndex` as xam does them, without which it saw a player and never gave them the cursor ([`1715e9cf0`](https://github.com/MMagTech/xenia-edge/commit/1715e9cf0), [`1d07aeae7`](https://github.com/MMagTech/xenia-edge/commit/1d07aeae7)).
- `XdfLoadXex`, `XdfLoadXexFromCache` and `XamPackageManagerGetExperienceMode`, which load its Kinect library and plug-ins ([`c6d2d21ad`](https://github.com/MMagTech/xenia-edge/commit/c6d2d21ad), [`a05a5bac4`](https://github.com/MMagTech/xenia-edge/commit/a05a5bac4)).

### Avatars

- **Xbox avatars in titles** (`allow_avatar_initialization`), built from the system's avatar asset pack, which you supply (`avatar_asset_pack_path`) or a disc installs. Generated avatars are saved to the profile ([`7f8dd9caa`](https://github.com/MMagTech/xenia-edge/commit/7f8dd9caa), [`de735ec44`](https://github.com/MMagTech/xenia-edge/commit/de735ec44)).
- **Models:** vertices on xam's lattice, joined seams, shape overrides, bodies hidden under clothes, height and weight in the skeleton, and the light on the edges ([`8e230f086`](https://github.com/MMagTech/xenia-edge/commit/8e230f086), [`6e9bc45b2`](https://github.com/MMagTech/xenia-edge/commit/6e9bc45b2), [`4f80f0e47`](https://github.com/MMagTech/xenia-edge/commit/4f80f0e47), [`d58d32352`](https://github.com/MMagTech/xenia-edge/commit/d58d32352), [`78fae3ade`](https://github.com/MMagTech/xenia-edge/commit/78fae3ade), [`e0b8230bd`](https://github.com/MMagTech/xenia-edge/commit/e0b8230bd)).
- **Animations** from the pack, and the dashboard's own from the system files ([`39744e7a3`](https://github.com/MMagTech/xenia-edge/commit/39744e7a3), [`84c7472d1`](https://github.com/MMagTech/xenia-edge/commit/84c7472d1)).
- **The console's Avatar Editor (584D07D1) works:** item lists, its coordinate mode, gamer picture backgrounds and saving ([`fb57fb78b`](https://github.com/MMagTech/xenia-edge/commit/fb57fb78b), [`8766aa2ab`](https://github.com/MMagTech/xenia-edge/commit/8766aa2ab), [`bc7890bf1`](https://github.com/MMagTech/xenia-edge/commit/bc7890bf1), [`b4b35e25b`](https://github.com/MMagTech/xenia-edge/commit/b4b35e25b), [`ed945d091`](https://github.com/MMagTech/xenia-edge/commit/ed945d091)).
- **Avatar awards and props:** what titles give is stored, listed and can be worn ([`de159cfca`](https://github.com/MMagTech/xenia-edge/commit/de159cfca), [`e2ccd014c`](https://github.com/MMagTech/xenia-edge/commit/e2ccd014c)).
- Random avatars use the console's chances and palettes ([`dd314f019`](https://github.com/MMagTech/xenia-edge/commit/dd314f019)).

### Emulator

- **Fixed a deadlock of the global lock** when a waiting guest fiber went on on another host thread. The Gunstringer stopped soon after its start in about every other run ([`ecf4824fe`](https://github.com/MMagTech/xenia-edge/commit/ecf4824fe)).
- Sound: a title goes on without it after 5 seconds when the host's sound server doesn't answer, where it hung ([`125bdc92f`](https://github.com/MMagTech/xenia-edge/commit/125bdc92f)).
- Title keys from a file you supply (`title_keys_path`), which Dance Central 2 and 3 need ([`0cd19ad78`](https://github.com/MMagTech/xenia-edge/commit/0cd19ad78)).
- Resolves whose rectangle comes from vertex fetch ([`18796d0d5`](https://github.com/MMagTech/xenia-edge/commit/18796d0d5)).
- `XamWriteGamerTile` sets the thread's last error, which Fruit Ninja Kinect relies on ([`b7bf81f7f`](https://github.com/MMagTech/xenia-edge/commit/b7bf81f7f)).
- Timing: delays under a millisecond, absolute delays, a guest clock without drift, and cheaper yields and locks ([`89e9e89ba`](https://github.com/MMagTech/xenia-edge/commit/89e9e89ba), [`8b5c57e11`](https://github.com/MMagTech/xenia-edge/commit/8b5c57e11), [`67af2b8be`](https://github.com/MMagTech/xenia-edge/commit/67af2b8be), [`afeafc291`](https://github.com/MMagTech/xenia-edge/commit/afeafc291)).
- Memory: read-back output no longer faults on the guest's page protection, and the old protection comes from the page table ([`df8b76903`](https://github.com/MMagTech/xenia-edge/commit/df8b76903), [`caab87c3d`](https://github.com/MMagTech/xenia-edge/commit/caab87c3d)).
- Vulkan: the pipeline cache is saved once a minute through a temporary file, and software renderers are tried last ([`a8f96f823`](https://github.com/MMagTech/xenia-edge/commit/a8f96f823), [`02c5f8752`](https://github.com/MMagTech/xenia-edge/commit/02c5f8752)).
- Linux: TERM and Ctrl+C end the emulator, no menu bar over a fullscreen title, `Event::Query` works, and real-time priorities only with `linux_realtime_thread_priority` (off) ([`409342a90`](https://github.com/MMagTech/xenia-edge/commit/409342a90), [`fa4e8864c`](https://github.com/MMagTech/xenia-edge/commit/fa4e8864c), [`7ea2396c1`](https://github.com/MMagTech/xenia-edge/commit/7ea2396c1), [`d02a0d222`](https://github.com/MMagTech/xenia-edge/commit/d02a0d222)).

### Testing and logs

- Recordings of the sensor and their playback: `kinect_record_path`, `kinect_playback_path`, `kinect_microphone_playback_path`. **A recording shows the room and whoever is in it.** ([`419d8e19d`](https://github.com/MMagTech/xenia-edge/commit/419d8e19d), [`605052c50`](https://github.com/MMagTech/xenia-edge/commit/605052c50)).
- `kinect_skeleton_log` and `kinect_timing_log` write CSV files. `log_kinect` writes camera requests to the log and **saves pictures of the room** ([`ebdf65ede`](https://github.com/MMagTech/xenia-edge/commit/ebdf65ede), [`24a3bab31`](https://github.com/MMagTech/xenia-edge/commit/24a3bab31), [`0cc3086c0`](https://github.com/MMagTech/xenia-edge/commit/0cc3086c0)).
- A test kit in `tools/kinect/testkit`, and settings for runs with nobody there: `test_input_script`, `kinect_test_profiles`, `kinect_test_match_nobody`, `kinect_test_record_motor` ([`909d67d39`](https://github.com/MMagTech/xenia-edge/commit/909d67d39), [`eb5c98ff2`](https://github.com/MMagTech/xenia-edge/commit/eb5c98ff2), [`ca0ab84a5`](https://github.com/MMagTech/xenia-edge/commit/ca0ab84a5), [`5b7087c32`](https://github.com/MMagTech/xenia-edge/commit/5b7087c32)).

### Known problems

- Only model 1414, and a real sensor only on Linux.
- Kinect ID setup can fail at its last check, and titles don't always know a saved face.
- Kinect ID setup draws uncapped, which starves its tracking. Start it with `--framerate_limit=60`.
- Settings > Profile in the dashboard opens nothing, and there is no on-screen keyboard.
