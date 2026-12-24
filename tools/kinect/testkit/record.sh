#!/bin/bash
# Records what the Kinect sends while a title runs, to play back later.
set -u
umask 077
HERE=$(cd "$(dirname "$0")" && pwd)

usage() {
  cat <<'HELP'
usage: record.sh --build XENIA --title FILE [--name NAME] [--seconds N]
                 [--hidden] [--no-motor] [--yes]
                 [RUN-OPTIONS] [-- XENIA-OPTIONS]

  --name NAME   the recording's name (default: the date and time). It goes to
                KINECT_TESTS/recordings/NAME.kinrec
  --seconds N   how long (default 120)
  --hidden      run the title off screen, for somebody who stands in view and
                moves without seeing it. Without this the title is in a
                window and can be played
  --no-motor    leave out the angle the motor is at. Builds without the
                setting kinect_test_record_motor can play only such a
                recording, but its tilting then means little
  --yes         don't ask; say you have read the warning
  RUN-OPTIONS   more options for run-title.sh, such as --seed

The recording holds the Kinect's depth and color pictures, about 22 MB for
each second. There is no sound in it.
HELP
}
die() { echo "record.sh: $*" >&2; exit 2; }

name=$(date +%Y%m%d-%H%M%S) seconds=120 build="" hidden="" yes="" motor=1 options=()
while [ $# -gt 0 ]; do
  case $1 in
    --help | -h) usage; exit 0 ;;
    --name) name=${2:-}; shift 2 || die "--name needs a value" ;;
    --seconds) seconds=${2:-}; shift 2 || die "--seconds needs a value" ;;
    --build) build=${2:-}; options+=(--build "$build"); shift 2 || die "--build needs a value" ;;
    --hidden) hidden=1; shift ;;
    --no-motor) motor=""; shift ;;
    --yes) yes=1; shift ;;
    --playback | --synthetic | --kinect) die "$1 doesn't go with recording: it is always the real Kinect" ;;
    --) shift; break ;;
    *) options+=("$1"); shift ;;
  esac
done
[ -n "$build" ] || { usage >&2; exit 2; }
[ -x "$build" ] || die "no program at $build"
[[ $name =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ ]] || die "--name takes letters, digits, and . _ -"
[[ $seconds =~ ^[1-9][0-9]*$ ]] || die "--seconds takes a whole number"

folder=${KINECT_TESTS:-$HOME/kinect-tests}/recordings
file=$folder/$name.kinrec
[ -e "$file" ] && die "there is a recording $name already"
mkdir -p "$folder" || exit 1
# 22 MB a second, and room left over so that nothing else runs out of it.
megabytes=$((seconds * 22))
free=$(df -Pm "$folder" | awk 'NR == 2 { print $4 }')
[ "$free" -gt $((megabytes + 2048)) ] ||
  die "$seconds seconds take about $megabytes MB, and only $free MB are free in $folder"

cat <<WARNING
This records the Kinect's pictures for up to $seconds seconds, about $megabytes MB:

  THE FILE SHOWS YOUR ROOM AND EVERYBODY IN IT, faces included, like a video.

It stays on this computer, in
  $file
Never put it where the public can see it. Give it to nobody without a yes from
everybody in it. Delete it when you don't need it any more.
WARNING
if [ -z "$yes" ]; then
  [ -t 0 ] || die "nobody to ask; with --yes you say you have read this"
  read -r -p "Does everybody who will be in view agree? Type yes to record: " answer
  [ "$answer" = yes ] || { echo "Nothing was recorded."; exit 1; }
fi

settings=(--kinect_record_path="$file")
if [ -n "$motor" ] && LC_ALL=C grep -aqP 'kinect_test_record_motor\x00' "$build"; then
  settings+=(--kinect_test_record_motor=true)
elif [ -n "$motor" ]; then
  echo "This build can't record the motor's angle, so tilting won't mean much in a replay."
fi
[ -n "$hidden" ] || options+=(--visible)
"$HERE/run-title.sh" --name "recording-$name" --seconds "$seconds" --kinect --private \
  "${options[@]}" -- "${settings[@]}" "$@"
code=$?
# Never started: it has said why.
[ "$code" -ne 1 ] && [ "$code" -ne 2 ] || exit "$code"
if [ -s "$file" ]; then
  chmod 600 "$file"
  echo "Recorded $(($(stat -c %s "$file") / 1000000)) MB: $file"
else
  echo "Nothing was recorded: the title never opened the Kinect. Its log is in the run's folder." >&2
  [ "$code" -ne 0 ] || code=1
fi
exit "$code"
