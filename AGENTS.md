# For AI coding tools

This is a copy of [Xenia Edge](https://github.com/has207/xenia-edge), the Xbox 360 emulator, with Kinect for Xbox 360 and Xbox avatars added. The goal is one Kinect that works for every game. Everything that isn't Kinect or avatars is Edge's: leave it as it is unless Kinect or avatars need it changed.

Help is welcome here. **Sending something to Xenia Edge itself has other rules: see the end of this page.**

## Read by job, not whole files

The three Kinect pages and the biggest source files are long. Find the heading with `grep -n '^#' FILE`, or the function with `grep -n`, and read from there.

| Job | Read |
|---|---|
| Anything | [docs/kinect.md](docs/kinect.md), "Changing something" and "Where things are" (which file does what) |
| The camera, color, depth or the motor | [docs/kinect-console.md](docs/kinect-console.md), "Camera requests" or "Tilt motor and floor" |
| Faces, sign-in, who is who | docs/kinect-console.md, `"Who is this?"` and "Signing in by face" |
| The Kinect Guide, the dashboard, boxes on the screen | docs/kinect-console.md, "The system's Kinect screens" |
| Avatars and the Avatar Editor | docs/kinect-console.md, "Avatars" |
| A fault somebody saw | docs/kinect.md, "Known problems" and "Left out on purpose"; the [issues](https://github.com/MMagTech/xenia-edge/issues); [docs/kinect-testing.md](docs/kinect-testing.md), "What the Kinect lines mean" |
| Testing, with a Kinect or without | docs/kinect-testing.md, "Replay" and "Worse, or only different?" |
| Building | [docs/building.md](docs/building.md), your system's part. Clone this repository, not the one named there |
| How code should look | [docs/style_guide.md](docs/style_guide.md) |

**Look up, never read through:** `src/xenia/kernel/nui/kinect_camera.cc` and `src/xenia/kernel/xam/avatar_assets.cc` (over 2,500 lines each), [CHANGELOG.md](CHANGELOG.md), and anything in `third_party/`.

## Before you write code

- **Find out what the console does, and do that.** The answer may be in docs/kinect-console.md already. Write beside the code where you learned it: a function's address, a document, a measurement. A guess is called a guess.
- **Nothing for a single game.** One rule for every game. In code and commit messages a game goes by its title ID.
- **Look for it first.** Search for a function that does the job already, and check that it isn't under "Left out on purpose".
- **Something new needs an issue first:** a feature, a setting, a changed default. A plain fix doesn't.
- **With Kinect switched off, nothing changes.** Without `allow_nui_initialization` every answer is Xenia Edge's own.

## Never

- Nothing from Microsoft's Xbox development kits, or derived from them. Xenia bans people for it.
- No game files, system files, keys, or code copied from a console or a game.
- No recordings or pictures of a real room, and no logs with a person's name in them. For a recording that shows nobody, use [`stand-in`](tools/kinect/testkit/README.md).
- Nothing is written to the Kinect that lasts after its power is off.
- No machine addresses, passwords or home folders in a file. This repository is public.

## Before you say it's done

1. It builds, and `xb format` and `xb test` have run.
2. It was seen to fail before the change and to work after it, with the same input.
3. If you used somebody's work, their name is beside the code and under "Credits and sources" in docs/kinect.md.
4. The pages are still true: docs/kinect.md, docs/kinect-console.md, and the file table if a file was added or moved.
5. **Say what you didn't check.** Most of this can only be judged by a person in front of a real Kinect. A replay is not that person.

The pull request form asks for all of this. The person who sends it answers for it, so make sure they understand what they are sending.

## If it goes to Xenia Edge

Edge's maintainer has asked for this, in the page this one replaces:

- **Only a real bug the person found themselves**, with a fix. Not one from Edge's issue list: those are in the queue already, and a pull request for one costs the maintainer more time than it saves. Tell your person so.
- **One commit**, with no AI agent as its co-author.
- **The person writes the description**, in their own words. No wall of AI text.
- Leave this page, `CLAUDE.md`, the README and the other pages of this copy out of it.

The current wording is in [Edge's own AGENTS.md](https://github.com/has207/xenia-edge/blob/edge/AGENTS.md). Read it before anything is sent.
