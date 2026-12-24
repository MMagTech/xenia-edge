#!/usr/bin/env python3
"""Reads the folders run-title.sh left and says what the runs came to.

compare.sh calls this by itself; run it by hand to look at single runs or to
leave out more or less of their start. Run folders named rN-LABEL, as
compare.sh names them, are put together by LABEL, and the first label is what
the others are held against.

Kinect frames are counted the strict way: a frame is lost only if no answer
ever came for it, so lost = frames handed to the title - skeletons it
answered with. An answer that comes just after the next frame was handed over
is late, not lost.
"""

import argparse
import collections
import csv
import os
import re
import statistics
import sys

# Two frames, and a little: an answer that took longer than this left a gap a
# player could notice.
PAUSE_MS = 70.0
# NUI_SKELETON_POSITION_INDEX.
HANDS = (7, 11)
TRACKED = 2

LOG_LINE = re.compile(r"^(\S)> f:[0-9A-Fa-f]+ [0-9A-Fa-f]+ (.*)")
ANGLE = re.compile(r"XamNuiCameraElevationSetAngle\((-?\d+)\): ")
SIGNED_IN = re.compile(r"NUI identity: slot \d+ is now ")
FRAME_RATE = re.compile(r"Guest frame rate: ([\d.]+) fps")
CRASH = re.compile(r"==== (CRASH DUMP|FATAL HOST CRASH: \w+)")


def rows(path, first_ms):
    """The CSV's rows from first_ms on; a last line cut short is left out."""
    if not os.path.exists(path):
        return
    with open(path, newline="") as file:
        for row in csv.DictReader(file):
            try:
                ms = float(row["ms"])
            except (TypeError, ValueError):
                continue
            if ms >= first_ms and None not in row.values():
                yield ms, row


def fault_kind(text):
    """A log line without what differs from run to run, or from home to home."""
    text = re.sub(r"\"[^\"]*\"|(?<!\w)'[^']*'", "'...'", text)
    text = re.sub(r"(?<![\w.])/[^\s,:;)]+", "PATH", text)
    # Which message or function it was is the point of these.
    text = re.sub(r"(?<!msg=)(?<!app=)\b(0x)?[0-9A-Fa-f]{6,16}\b", "#", text)
    text = re.sub(r"(?<![\w=#])-?\d+(\.\d+)?\b", "#", text)
    return text[:150]


class Run:
    def __init__(self, folder, skip_s):
        self.name = os.path.basename(os.path.normpath(folder))
        match = re.match(r"r\d+-(.+)$", self.name)
        self.label = match.group(1) if match else self.name
        self.numbers = {}
        self.angles = []
        self.faults = collections.Counter()
        self.crashes = []
        self.ended = "?"
        self.read_summary(os.path.join(folder, "run.txt"))
        self.read_log(os.path.join(folder, "xenia.log"))
        self.read_timing(os.path.join(folder, "kinect-timing.csv"), skip_s * 1000)
        self.read_skeletons(os.path.join(folder, "skeleton.csv"), skip_s * 1000)

    def read_summary(self, path):
        if os.path.exists(path):
            with open(path, errors="replace") as file:
                for line in file:
                    if line.startswith("ended: "):
                        self.ended = line[len("ended: "):].strip()

    def read_log(self, path):
        if not os.path.exists(path):
            self.ended = "never started"
            return
        signed_in, rates = 0, []
        with open(path, errors="replace") as file:
            for line in file:
                crash = CRASH.search(line)
                if crash:
                    self.crashes.append(crash.group(1))
                    continue
                match = LOG_LINE.match(line)
                if not match:
                    continue
                level, text = match.groups()
                if level in "!x":
                    self.faults[fault_kind(text)] += 1
                elif text.startswith("Unimplemented"):
                    self.faults[fault_kind(text)] += 1
                angle = ANGLE.match(text)
                if angle:
                    self.angles.append(int(angle.group(1)))
                signed_in += bool(SIGNED_IN.search(text))
                rate = FRAME_RATE.match(text)
                if rate:
                    rates.append(float(rate.group(1)))
        self.numbers["angles asked"] = len(self.angles)
        self.numbers["sign-ins"] = signed_in
        if rates:
            self.numbers["frame rate"] = statistics.median(rates)

    def read_timing(self, path, first_ms):
        handed, answers, players = [], [], []
        for ms, row in rows(path, first_ms):
            if row["event"] == "deliver":
                handed.append(ms)
            elif row["event"] == "skeleton":
                answers.append(ms)
                players.append(float(row["value"]))
        if len(handed) < 2:
            return
        lost = max(0, len(handed) - len(answers))
        self.numbers["frames"] = len(handed)
        self.numbers["lost"] = lost
        self.numbers["lost %"] = 100.0 * lost / len(handed)
        if len(answers) < 2:
            return
        gaps = [b - a for a, b in zip(answers, answers[1:])]
        self.numbers["pauses"] = sum(gap > PAUSE_MS for gap in gaps)
        self.numbers["longest ms"] = max(gaps)
        lags, at = [], 0
        for answer in answers:
            while at + 1 < len(handed) and handed[at + 1] <= answer:
                at += 1
            if handed[at] <= answer:
                lags.append(answer - handed[at])
        if lags:
            self.numbers["answer ms"] = statistics.median(lags)
        self.numbers["player seen %"] = (
            100.0 * sum(n > 0 for n in players) / len(players))

    def read_skeletons(self, path, first_ms):
        states, people = [], set()
        for _, row in rows(path, first_ms):
            people.add(row["tracking_id"])
            states += [int(row["s%d" % hand]) for hand in HANDS]
        if states:
            self.numbers["people"] = len(people)
            self.numbers["hands seen %"] = (
                100.0 * sum(s == TRACKED for s in states) / len(states))


COLUMNS = ("frames", "lost", "lost %", "pauses", "longest ms", "answer ms",
           "player seen %", "people", "hands seen %", "angles asked",
           "sign-ins", "frame rate")
WHOLE = ("frames", "lost", "pauses", "longest ms", "people", "angles asked",
         "sign-ins")


def show(column, value):
    if value is None:
        return "-"
    return "%d" % round(value) if column in WHOLE else "%.1f" % value


def table(header, lines):
    widths = [max(len(line[i]) for line in [header] + lines)
              for i in range(len(header))]
    for line in [header] + lines:
        print("  ".join(cell.ljust(width) if i == 0 else cell.rjust(width)
                        for i, (cell, width) in enumerate(zip(line, widths))))


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("runs", nargs="+", metavar="RUN-FOLDER")
    parser.add_argument("--skip", type=float, default=30.0, metavar="SECONDS",
                        help="leave out this much after the first Kinect frame, "
                        "while the title is still loading (default 30)")
    args = parser.parse_args()

    runs = []
    for folder in args.runs:
        if not os.path.isdir(folder):
            sys.exit("report.py: no folder at " + folder)
        runs.append(Run(folder, args.skip))
    runs_of = {}
    for run in runs:
        runs_of.setdefault(run.label, []).append(run)
    columns = [c for c in COLUMNS if any(c in run.numbers for run in runs)]

    print("RUNS (Kinect numbers from %g s after the first frame)" % args.skip)
    table(["run"] + columns + ["ended"],
          [[run.name] + [show(c, run.numbers.get(c)) for c in columns]
           + [run.ended] for run in runs])
    if any(run.angles for run in runs):
        print("\nTILT ANGLES ASKED, in order")
        for run in runs:
            print("  %s: %s" % (run.name, " ".join(map(str, run.angles)) or "none"))

    print("\nFAULTS IN THE LOG, by kind (times in each run)")
    kinds = sorted({kind for run in runs for kind in run.faults})
    for kind in kinds:
        print("  %s" % kind)
        print("      " + ", ".join("%s %d" % (run.name, run.faults[kind])
                                   for run in runs if run.faults[kind]))
    silent = [run.name for run in runs if run.ended == "never started"]
    for name in silent:
        print("  NO LOG in %s: the emulator never started" % name)
    if not kinds and not silent:
        print("  none")
    for run in runs:
        for crash in run.crashes:
            print("  CRASH in %s: %s" % (run.name, crash))
    if len(runs_of) < 2:
        return

    base, *others = runs_of
    for other in others:
        print("\n%s AGAINST %s" % (other, base))
        ours, theirs = runs_of[other], runs_of[base]
        hard = []
        for run in ours:
            if run.crashes and not any(r.crashes for r in theirs):
                hard.append("%s crashed; no run of %s did" % (run.name, base))
            elif run.ended != "time limit" and all(
                    r.ended == "time limit" for r in theirs):
                hard.append("%s ended before its time (%s)" % (run.name, run.ended))
        known = {kind for run in theirs for kind in run.faults}
        for kind in sorted({k for run in ours for k in run.faults} - known):
            count = sum(kind in run.faults for run in ours)
            hard.append("a new kind of fault in %d of %d runs: %s"
                        % (count, len(ours), kind))
        print("  Hard faults: " + ("none new" if not hard else ""))
        for line in hard:
            print("    " + line)
        print("  Numbers, lowest to highest over the runs:")
        lines = []
        for column in columns:
            a = [round(r.numbers[column], 1) for r in theirs if column in r.numbers]
            b = [round(r.numbers[column], 1) for r in ours if column in r.numbers]
            if not a or not b:
                continue
            if len(a) < 2 or len(b) < 2:
                word = "one run says nothing"
            elif min(b) > max(a) or max(b) < min(a):
                word = "apart: look closer"
            else:
                word = "overlap: no difference shown"
            span = lambda v: "%s to %s" % (show(column, min(v)), show(column, max(v)))
            lines.append(["    " + column, span(a), span(b), word])
        table(["    ", base, other, ""], lines)
    print("\nRuns differ by themselves. Hard faults decide; numbers that stand "
          "apart are a\nreason to look at the logs, not a verdict. See "
          "docs/kinect-testing.md.")


if __name__ == "__main__":
    main()
