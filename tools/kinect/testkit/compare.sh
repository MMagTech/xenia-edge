#!/bin/bash
# Runs the same title with the same input on two or more builds, taking turns,
# and reports what came out side by side.
set -u
umask 077
HERE=$(cd "$(dirname "$0")" && pwd)

usage() {
  cat <<'HELP'
usage: compare.sh --name NAME --build LABEL=XENIA --build LABEL=XENIA [...]
                  [--rounds N] [--rest SECONDS] [--max-load N]
                  -- RUN-OPTIONS [-- XENIA-OPTIONS]

  --name NAME          what the comparison is called; its runs go to
                       KINECT_TESTS/runs/NAME/
  --build LABEL=XENIA  a build and a short name for it. Give the one you
                       trust first: the others are held against it
  --rounds N           how often each build runs (default 3)
  --rest SECONDS       between two runs (default 10)
  --max-load N         before each run, wait until the computer's load is
                       under N (default 2; 0: don't wait)
  RUN-OPTIONS          for run-title.sh, the same for every run: --title,
                       --playback, --script, --seconds and so on

The order turns every round (A B, then B A), so that a computer that warms up
or gets busy doesn't favor one build. The report is NAME/report.txt.

Started again with the same name, it keeps the runs that finished and does
the missing ones. Exit code 4: a title or build crashed in at least one run.

example:
  compare.sh --name floor-fix --build old=~/xenia/old/xenia_edge \
    --build new=~/xenia/new/xenia_edge -- --title ~/games/game.iso \
    --playback ~/kinect-tests/recordings/me.kinrec --seconds 180
HELP
}
die() { echo "compare.sh: $*" >&2; exit 2; }

all=("$@")
name="" rounds=3 rest=10 max_load=2 labels=() builds=()
while [ $# -gt 0 ]; do
  case $1 in
    --help | -h) usage; exit 0 ;;
    --) shift; break ;;
  esac
  [ $# -ge 2 ] || die "$1 needs a value, or isn't an option (see --help)"
  case $1 in
    --name) name=$2 ;;
    --rounds) rounds=$2 ;;
    --rest) rest=$2 ;;
    --max-load) max_load=$2 ;;
    --build)
      [[ $2 =~ ^([A-Za-z0-9._-]+)=(.+)$ ]] || die "--build takes LABEL=XENIA"
      labels+=("${BASH_REMATCH[1]}")
      builds+=("${BASH_REMATCH[2]/#\~\//$HOME/}")
      ;;
    *) die "unknown option $1 (see --help)" ;;
  esac
  shift 2
done
[ -n "$name" ] && [ ${#builds[@]} -ge 2 ] && [ $# -gt 0 ] || { usage >&2; exit 2; }
[[ $name =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ ]] || die "--name takes letters, digits, and . _ -"
[[ $rounds =~ ^[1-9][0-9]*$ && $rest =~ ^[0-9]+$ ]] || die "--rounds and --rest take whole numbers"
for option in "$@"; do
  case $option in
    --) break ;;
    --name | --build) die "$option is given by compare.sh for each run" ;;
  esac
done
for b in "${builds[@]}"; do [ -x "$b" ] || die "no program at $b"; done

if [ -z "${KINECT_TESTKIT_LOCKED:-}" ]; then
  exec "$HERE/lock.sh" --for "compare.sh $name" -- "$HERE/compare.sh" "${all[@]}"
fi
runs=${KINECT_TESTS:-$HOME/kinect-tests}/runs
mkdir -p "$runs/$name" || exit 1

child="" stopped=""
trap 'stopped=1; [ -n "$child" ] && kill -TERM "$child" 2> /dev/null' INT TERM HUP
quiet() {
  [ "$max_load" = 0 ] || [ ! -r /proc/loadavg ] ||
    awk -v max="$max_load" '{ exit !($1 < max) }' /proc/loadavg
}
folders=() crashed="" n=${#builds[@]}
for ((round = 1; round <= rounds && ${#stopped} == 0; ++round)); do
  for ((k = 0; k < n; ++k)); do
    i=$(((k + round - 1) % n))
    one=$name/r$round-${labels[i]}
    if grep -q '^ended: ' "$runs/$one/run.txt" 2> /dev/null &&
      ! grep -q '^ended: stopped' "$runs/$one/run.txt"; then
      echo "$one: done before, kept"
      folders+=("$runs/$one")
      continue
    fi
    if [ -e "$runs/$one" ]; then # cut short: set aside, not deleted
      cut=1
      while [ -e "$runs/$one-stopped-$cut" ]; do cut=$((cut + 1)); done
      mv "$runs/$one" "$runs/$one-stopped-$cut" || exit 1
    fi
    [ ${#folders[@]} -eq 0 ] || sleep "$rest"
    said=""
    until quiet || [ -n "$stopped" ]; do
      [ -n "$said" ] || echo "waiting for the computer's load to fall under $max_load"
      said=1
      sleep 5
    done
    [ -n "$stopped" ] && break
    "$HERE/run-title.sh" --name "$one" --build "${builds[i]}" "$@" &
    child=$!
    wait "$child"
    code=$?
    if [ -n "$stopped" ]; then
      wait "$child"
      break
    fi
    child=""
    case $code in
      0) ;;
      4) crashed=1 ;;
      130) stopped=1; break ;;
      *) echo "compare.sh: $one couldn't run" >&2; exit "$code" ;;
    esac
    folders+=("$runs/$one")
  done
done
if [ -n "$stopped" ]; then
  echo "compare.sh: stopped; the same command goes on where it left off" >&2
  exit 130
fi
python3 -I "$HERE/report.py" "${folders[@]}" | tee "$runs/$name/report.txt"
[ -z "$crashed" ] || exit 4
