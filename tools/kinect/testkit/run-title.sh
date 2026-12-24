#!/bin/bash
# Runs one title for a test, off screen by default, on a storage folder of
# its own, and keeps the log and the measurements of the run in one folder.
set -u
umask 077
HERE=$(cd "$(dirname "$0")" && pwd)

usage() {
  cat <<'HELP'
usage: run-title.sh --build XENIA --title FILE [options] [-- XENIA-OPTIONS]

  --build XENIA    the emulator's program file
  --title FILE     the disc image or .xex to run
  --name NAME      the run's name (default: the title's and the time)
  --seconds N      stop after N seconds (default 120)

What the title sees and hears of a player (default: no Kinect at all):
  --playback FILE  a recording made with record.sh stands in for the Kinect
  --kinect         the real Kinect
  --synthetic      a Kinect that sees an empty room (off screen only)
  --script FILE    a controller played from a file (see example-input.txt)

The storage folder is always new, inside the run's folder:
  --seed FOLDER    start from a copy of this one. FOLDER itself isn't changed
  --profile NAME   the gamertag to make and sign in (default KinectTest, when
                   there is no --seed)

Pictures:
  --shots LIST     take a screenshot at these seconds (10,30,60), and with
                   the word marks in LIST at each MARK line of the script.
                   Making a file shot-NAME.req in the run's folder takes one
                   too
  --private        nothing that can show the room is kept: no screenshots, no
                   frames saved by log_kinect. Always on with
                   --playback and --kinect
  --pictures       allow them there too. Only for recordings nobody is in, or
                   when everybody in view agreed

Off screen or not:
  --visible        in a window on the desktop, with sound and controllers,
                   for a run somebody plays
  --size WxH       the size of the off-screen display (default 1280x720)

Off screen, the title has no sound, no controllers, no network and no USB (but
the Kinect with --kinect), and needs gamescope and bwrap (bubblewrap). Runs go to
KINECT_TESTS/runs/NAME; KINECT_TESTS is kinect-tests in your home folder if
it isn't set. In a run's folder:
  run.txt            what was run and how it ended
  xenia.log          the emulator's log
  kinect-timing.csv  when each Kinect frame passed each stage
  skeleton.csv       the players' joints as the title tracked them
  storage/           the run's own storage folder

Ends with 0 if the title ran to the time limit or closed by itself, 4 if it
or the emulator crashed, 130 if the run was stopped, and 1 or 2 if it
couldn't start.
HELP
}
die() { echo "run-title.sh: $*" >&2; exit 2; }

# Inside the off-screen display: starts the emulator, and ends it when the
# file "stop" appears, asking first so that it can leave the Kinect dark.
if [ "${1:-}" = --inside ]; then
  run=$2 press_escape=$3
  shift 3
  "$@" > "$run/stdout.txt" 2>&1 &
  pid=$!
  # The question whether to make a profile, in builds that can't be told.
  [ -n "$press_escape" ] && (sleep 10; xdotool key Escape) > /dev/null 2>&1 &
  while kill -0 "$pid" 2> /dev/null; do
    if [ -e "$run/stop" ]; then
      kill -TERM "$pid" 2> /dev/null
      for ((i = 0; i < 40; ++i)); do
        kill -0 "$pid" 2> /dev/null || break
        sleep 0.25
      done
      kill -KILL "$pid" 2> /dev/null
      break
    fi
    sleep 0.25
  done
  wait "$pid"
  echo $? > "$run/exit-code"
  exit 0
fi

all=("$@")
build="" title="" name="" seconds=120 playback="" kinect="" synthetic=""
script="" seed="" profile="" shots="" private="" pictures="" visible=""
size=1280x720
while [ $# -gt 0 ]; do
  case $1 in
    --help | -h) usage; exit 0 ;;
    --kinect) kinect=1; shift; continue ;;
    --synthetic) synthetic=1; shift; continue ;;
    --private) private=1; shift; continue ;;
    --pictures) pictures=1; shift; continue ;;
    --visible) visible=1; shift; continue ;;
    --) shift; break ;;
  esac
  [ $# -ge 2 ] || die "$1 needs a value, or isn't an option (see --help)"
  case $1 in
    --build) build=$2 ;;
    --title) title=$2 ;;
    --name) name=$2 ;;
    --seconds) seconds=$2 ;;
    --playback) playback=$2 ;;
    --script) script=$2 ;;
    --seed) seed=$2 ;;
    --profile) profile=$2 ;;
    --shots) shots=$2 ;;
    --size) size=$2 ;;
    *) die "unknown option $1 (see --help)" ;;
  esac
  shift 2
done
extra=("$@")

[ -n "$build" ] && [ -n "$title" ] || { usage >&2; exit 2; }
[ -x "$build" ] || die "no program at $build"
[ -e "$title" ] || die "no title at $title"
for f in "$playback" "$script"; do
  [ -z "$f" ] || [ -f "$f" ] || die "no file at $f"
done
[ -z "$seed" ] || [ -d "$seed" ] || die "no folder at $seed"
[[ $seconds =~ ^[1-9][0-9]*$ ]] || die "--seconds takes a whole number"
[[ $size =~ ^[0-9]+x[0-9]+$ ]] || die "--size takes a size like 1280x720"
[[ $shots =~ ^([0-9]+|marks)?(,([0-9]+|marks))*$ ]] || die "--shots takes seconds, like 10,30, or marks"
inputs=0
for f in "$playback" "$kinect" "$synthetic"; do [ -n "$f" ] && inputs=$((inputs + 1)); done
[ -z "$synthetic" ] || [ -z "$visible" ] ||
  die "--synthetic is for off screen; in a window the title would find the real Kinect"
[ "$inputs" -le 1 ] || die "choose one of --playback, --kinect and --synthetic"
[ -z "$name" ] && name=$(basename "${title%.*}" | tr -c 'A-Za-z0-9._\n-' '-')-$(date +%Y%m%d-%H%M%S)
[[ $name =~ ^[A-Za-z0-9][A-Za-z0-9._/-]*$ && $name != *..* ]] || die "--name takes letters, digits, and . _ - /"

if [ -n "$playback$kinect" ] && [ -z "$pictures" ]; then private=1; fi
[ -z "$private" ] || [ -z "$shots" ] ||
  die "a private run takes no screenshots: they can show the room (see --pictures)"
for option in ${extra[@]+"${extra[@]}"}; do
  case $option in
    --storage_root* | --content_root* | --cache_root*)
      die "a run always has its own storage folder (see --seed)" ;;
    --log_kinect* | --kinect_view*)
      [ -z "$private" ] || [[ $option == *=false ]] ||
        die "a private run can't have $option: it shows or saves the camera's pictures" ;;
  esac
done
if [ -z "$visible" ]; then
  for tool in gamescope bwrap; do
    command -v "$tool" > /dev/null || die "$tool is missing; install it, or use --visible"
  done
fi
if [ -n "$kinect" ]; then
  found=""
  for device in /sys/bus/usb/devices/*; do
    [ "$(cat "$device/idVendor" "$device/idProduct" 2> /dev/null | tr -d '\n')" = 045e02ae ] && found=1
  done
  [ -n "$found" ] || die "no Kinect for Xbox 360 camera on USB (045e:02ae)"
fi

build=$(realpath "$build") title=$(realpath "$title")
[ -z "$playback" ] || playback=$(realpath "$playback")
# Settings are named in the program file, so a build can be asked whether it
# has one. An unknown setting would keep it from starting. The zero byte ends
# the name, so that kinect_camera isn't found in kinect_camera.cc.
has() { LC_ALL=C grep -aqP -- "$1\\x00" "$build"; }
options=()
add() { # NAME VALUE: gives the setting if this build has it
  if has "$1"; then options+=("--$1=$2"); fi
}
need() { # NAME VALUE WHY
  has "$1" || die "this build has no setting $1, which $3 needs"
  options+=("--$1=$2")
}

# Whether a recording holds what the motor read (its frames of kind 5), which
# comes before the first depth frame.
holds_motor() {
  python3 -I -c '
import struct, sys
with open(sys.argv[1], "rb") as file:
    for _ in range(50):
        header = file.read(12)
        if len(header) < 12:
            break
        kind, _, size = struct.unpack("<III", header)
        if kind == 5:
            sys.exit(0)
        file.seek(size, 1)
sys.exit(1)' "$1"
}

if [ -z "${KINECT_TESTKIT_LOCKED:-}" ]; then
  exec "$HERE/lock.sh" --for "run-title.sh $name" -- "$HERE/run-title.sh" "${all[@]}"
fi

base=${KINECT_TESTS:-$HOME/kinect-tests}
run=$base/runs/$name
[ -e "$run" ] && die "there is a run $name already"
mkdir -p "$run/storage" || exit 1
run=$(realpath "$run")
if [ -n "$seed" ]; then
  # Links are followed: nothing in the run may lead back to the original.
  cp -RL "$seed/." "$run/storage/" || die "can't copy $seed"
fi
# Nobody is there to answer the screen that offers the system update.
packages=system/sysext/Content/0000000000000000/FFFE07DF/00008000
if [ -n "$playback$kinect$synthetic" ] && has "The title needs system files that aren't installed" &&
  { [ ! -e "$run/storage/$packages/FFFE07DF00000001" ] ||
    [ ! -e "$run/storage/$packages/FFFE07DF00000002" ]; }; then
  echo "run-title.sh: a title that needs a Kinect won't start in this run: its storage folder has no system update. Give --seed a folder that has it (Tools > Install System Files), and --profile NAME for a new profile." >&2
fi

options+=("--log_file=$run/xenia.log")
add log_to_stdout false
add allow_avatar_initialization true
add log_fps 10
press_escape=""
if [ -z "$seed" ] || [ -n "$profile" ]; then
  if has kinect_test_profiles; then
    options+=("--kinect_test_profiles=${profile:-KinectTest}")
  else
    [ -n "$profile" ] && die "this build has no setting kinect_test_profiles, which --profile needs"
    [ -z "$visible" ] && press_escape=1
  fi
fi
input="no Kinect"
if [ -n "$playback$kinect$synthetic" ]; then
  need allow_nui_initialization true "a Kinect title"
  need kinect_timing_log "$run/kinect-timing.csv" "measuring"
  # Never a webcam instead.
  add kinect_camera kinect
  add kinect_skeleton_log "$run/skeleton.csv"
  # Nobody is there to answer the Kinect sign-in: press the first button, OK.
  [ -z "$visible" ] &&
    add kinect_dialog_auto_buttons 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
fi
if [ -n "$playback" ]; then
  need kinect_playback_path "$playback" "--playback"
  if ! has kinect_test_record_motor && holds_motor "$playback"; then
    die "the recording holds the motor's angle, which this build would take for a picture (record with --no-motor for such builds)"
  fi
  input="a recording, $(basename "$playback")"
elif [ -n "$synthetic" ]; then
  need kinect_synthetic_depth true "--synthetic"
  input="an empty room"
elif [ -n "$kinect" ]; then
  input="the real Kinect"
else
  add allow_nui_initialization false
fi
if [ -n "$script" ]; then
  cp "$script" "$run/input.txt"
  need test_input_script "$run/input.txt" "--script"
  input="$input, a scripted controller"
fi
[ -z "$visible" ] && options+=(--apu=nop)
options+=(${extra[@]+"${extra[@]}"})
# Last, as the last one given counts.
options+=("--storage_root=$run/storage" "--content_root=$run/storage/content"
  "--cache_root=$run/storage/cache_host")
if [ -n "$private" ]; then
  add log_kinect false
  add kinect_view false
fi

{
  echo "title: $(basename "$title")"
  echo "program: $(sha256sum "$build" | cut -c1-16) ($(basename "$build"))"
  echo "input: $input"
  echo "options: ${extra[*]+"${extra[*]}"}"
  echo "private: $([ -n "$private" ] && echo yes || echo no)"
  echo "started: $(date '+%F %T')"
  echo "asked seconds: $seconds"
} > "$run/run.txt"

# A short path: the display's sockets go there, and their paths can't be long.
runtime=$(mktemp -d /tmp/kinect-run.XXXXXX) || exit 1
inside=("$HERE/run-title.sh" --inside "$run" "$press_escape" "$build" "$title" "${options[@]}")
if [ -n "$visible" ]; then
  "${inside[@]}" > "$run/display.txt" 2>&1 &
else
  box=(--die-with-parent --unshare-pid --unshare-net --dev-bind / / --dev /dev --proc /proc
    --tmpfs /tmp/.X11-unix)
  # Only the graphics card, and the USB bus for the real Kinect. No network:
  # a run doesn't announce its profile's sessions to other players.
  for device in /dev/dri /dev/kfd /dev/nvidia*; do
    [ -e "$device" ] && box+=(--dev-bind "$device" "$device")
  done
  [ -n "$kinect" ] && box+=(--dev-bind /dev/bus/usb /dev/bus/usb)
  box+=(--unsetenv DISPLAY --unsetenv WAYLAND_DISPLAY
    --unsetenv GAMESCOPE_WAYLAND_DISPLAY --setenv XDG_RUNTIME_DIR "$runtime")
  width=${size%x*} height=${size#*x}
  bwrap "${box[@]}" -- gamescope --backend headless -W "$width" -H "$height" \
    -w "$width" -h "$height" -r 60 -- "${inside[@]}" > "$run/display.txt" 2>&1 &
fi
child=$!
ended=""
trap 'ended=stopped' INT TERM HUP

shoot() { # NAME
  [ -n "$visible" ] && return
  env -u GAMESCOPE_WAYLAND_DISPLAY XDG_RUNTIME_DIR="$runtime" \
    timeout 10 gamescopectl screenshot "$run/shot-$1.png" >> "$run/display.txt" 2>&1
}
start=$SECONDS taken=" " marks=0 next_look=0
while [ -z "$ended" ]; do
  t=$((SECONDS - start))
  [ "$t" -ge "$seconds" ] && { ended="time limit"; break; }
  kill -0 "$child" 2> /dev/null || { ended="by itself"; break; }
  if [ -z "$private" ]; then
    for at in ${shots//,/ }; do
      [ "$at" = marks ] && continue
      if [ "$t" -ge "$at" ] && [[ $taken != *" $at "* ]]; then
        taken="$taken$at "
        shoot "${at}s"
      fi
    done
    if [[ ,$shots, == *,marks,* ]] && [ -f "$run/xenia.log" ]; then
      while IFS= read -r mark; do
        marks=$((marks + 1))
        shoot "$(printf %02d "$marks")-$(echo "$mark" | tr -c 'A-Za-z0-9\n' '-')"
      done < <(sed -n 's/.*Test input: mark //p' "$run/xenia.log" | tail -n "+$((marks + 1))")
    fi
    for request in "$run"/shot-*.req; do
      [ -e "$request" ] || continue
      r=$(basename "$request" .req)
      shoot "${r#shot-}"
      rm -f "$request"
    done
  fi
  # A crashed title leaves a message box nobody answers.
  if [ "$t" -ge "$next_look" ] && [ -f "$run/xenia.log" ]; then
    next_look=$((t + 5))
    # One that closes by itself leaves the emulator's game list.
    grep -q 'ResetTitle: complete' "$run/xenia.log" && ended="the title closed"
    grep -qE '==== (CRASH DUMP|FATAL HOST CRASH)' "$run/xenia.log" && ended=crashed
  fi
  # Stopped before its log began, by an error box nobody answers.
  [ "$t" -ge 30 ] && [ ! -s "$run/xenia.log" ] && ended="never started"
  sleep 0.5
done
ran=$((SECONDS - start))
trap '' INT TERM HUP
touch "$run/stop"
for ((i = 0; i < 80; ++i)); do
  kill -0 "$child" 2> /dev/null || break
  sleep 0.25
done
# In the off-screen case this ends everything left of the run with it.
kill -KILL "$child" 2> /dev/null
wait "$child" 2> /dev/null
code=$(cat "$run/exit-code" 2> /dev/null || echo none)
rm -f "$run/stop" "$run/exit-code"
rm -rf "$runtime"
grep -qE '==== (CRASH DUMP|FATAL HOST CRASH)' "$run/xenia.log" 2> /dev/null && ended=crashed
[ -z "$ended" ] || [ "$ended" = stopped ] || [ -s "$run/xenia.log" ] || ended="never started"
[ "$ended" = "by itself" ] && [ "$code" != 0 ] && ended="by itself, exit code $code"
{
  echo "ran seconds: $ran"
  echo "ended: $ended"
} >> "$run/run.txt"
echo "$name: $ended after $ran s ($run)"
case $ended in
  "time limit" | "by itself" | "the title closed") exit 0 ;;
  stopped) exit 130 ;;
  "never started")
    echo "The emulator wrote no log. What it said is in stdout.txt there; an error box" >&2
    echo "shows in a screenshot (--shots 10)." >&2
    exit 4 ;;
  *) exit 4 ;;
esac
