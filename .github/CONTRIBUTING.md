# Helping with Kinect and avatars

This copy of Xenia Edge is for Kinect and Xbox avatars, and help is welcome. You don't have to write code, and you don't need a Kinect for everything.

**You can help by**

- **playing.** Try a Kinect game and [say what happened](../../../issues/new/choose), good or bad. Another Kinect, a second player and games nobody has tried help most.
- **testing without a Kinect.** A drawn person can stand in for you: [docs/kinect-testing.md](../docs/kinect-testing.md#4-replay).
- **trying what nobody has tried:** issues marked [needs testing](../../../issues?q=is%3Aopen+label%3A%22needs+testing%22).
- **fixing something:** issues marked [help wanted](../../../issues?q=is%3Aopen+label%3A%22help+wanted%22) or [good first issue](../../../issues?q=is%3Aopen+label%3A%22good+first+issue%22).
- **knowing something.** If you know how the Xbox 360 does a thing we have wrong, an issue that says so is worth as much as a fix.

**To change code**

1. A plain fix can come straight as a pull request. For something new, open an issue first, so no work is wasted.
2. Clone this repository, not Xenia Edge's, and build it as [docs/building.md](../docs/building.md) says.
3. Read ["Changing something" and "Where things are"](../docs/kinect.md#changing-something): the rules in short, and which file does what.
4. Fill in the pull request form. "Not tested" is a fine answer; a wrong "tested" isn't.

**AI tools are welcome.** Much of this was written with one. Say which you used, and understand what you send. [AGENTS.md](../AGENTS.md) tells the tool what to read.

**For Xenia Edge itself**, send nothing that comes from here without reading [its own rules](https://github.com/has207/xenia-edge/blob/edge/AGENTS.md) first.

The rest of this page is Xenia's own guide. It holds here too.

# Contributing Code

## Information Sourcing

All information in xenia has been derived from reverse engineering legally-owned
games, hardware, and tools made public by Microsoft (such as the XNA Game Studio
tooling), scouring documentation made public by Microsoft (such as slide decks
and other presentations at conferences), and information from code made public
by 3rd party companies (like the Valve SDKs).

The official Microsoft Xbox Development Kits (XDKs) are not to be used for any
information added to the project. The contributors do not want the XDKs, nor do
they want any information derived from them.

**Posting any information directly from an XDK will result in a project ban.**
## Style Guide

Please read over [style_guide.md](../docs/style_guide.md) before sending pull requests
and ensure your code is clean as the buildbot (or I) will make you to fix it :)
[style_guide.md](../docs/style_guide.md) has information about using `xb format` and
various IDE auto formatting tools so that you can avoid having to clean things
up later, so be sure to check it out.

Basically: run `xb format` before you add a commit and you won't have a problem.

Do not put any conditionals based on hard-coded identifiers of games — the
task of the project is researching the Xbox 360 console itself and documenting
its behavior by creating open implementations of its interfaces. Game-specific
hacks provide no help in achieving that, instead only complicating research by
introducing incorrect state and hiding the symptoms of actual issues. While
temporary workarounds, though discouraged, may be added in cases when progress
would be blocked otherwise in other areas, they must be expressed and reasoned
in terms of the common interface rather than logic internal to a specific game.

## Clean Git History

Tools such as `git bisect` are used on the repository regularly to check for and
identify regressions. Such tools require a clean git history to function
properly. Incoming pull requests must follow good git rules, the most basic of
which is that individual commits add functionality in somewhat working form and
fully compile and run on their own. Small pull requests with a single commit are
best and multiple commits in a pull request are allowed only if they are
kept clean. If not clean, you will be asked to rebase your pulls (and if
you don't know what that means, avoid getting into that situation ;).

Example of a bad commit history:

* Adding audio callback, random file loading, networking, etc. (+2000 lines)
* Whoops.
* Fixing build break.
* Fixing lint errors.
* Adding audio callback, second attempt.
* ...

Histories like this make it extremely difficult to check out any individual
commit and know that the repository is in a good state. Rebasing,
cherry-picking, or splitting your commits into separate branches will help keep
things clean and easy.

# License

All xenia code is licensed under the 3-clause BSD license as detailed in
[LICENSE](../LICENSE). Code under `third_party/` is licensed under its original
license.

Incoming code in pull requests are subject to the xenia [LICENSE](../LICENSE).
Once code comes into the codebase it is very difficult to ever fully remove so
copyright is ascribed to the project to prevent future disputes such as what
occurred in [Dolphin](https://dolphin-emu.org/blog/2015/05/25/relicensing-dolphin/).
That said: xenia will never be sold, never be made closed source, and never
change to a fundamentally incompatible license.

Any `third_party/` code added will be reviewed for conformance with the license.
In general, GPL code is forbidden unless it is used exclusively for
development-time tooling (like compiling). LGPL code is strongly discouraged as
it complicates building.
