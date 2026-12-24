#!/bin/bash
# Runs a test and stops it the moment the computer is wanted for something
# else: when a command of yours says so, or when a program starts. It stops
# only what it started itself.
set -u

usage() {
  cat <<'HELP'
usage: guard.sh [--when COMMAND] [--process PATTERN] [--every SECONDS]
                [--grace SECONDS] -- TEST [ARGUMENTS]

  --when COMMAND     stop the test when this shell command succeeds. It is run
                     again and again; one that waits by itself until the time
                     has come (reading a log as it grows, say) is fine too
  --process PATTERN  stop the test when a program whose name matches PATTERN
                     runs (as pgrep takes it: a regular expression, on the
                     first 15 letters of the name). The test's own programs
                     don't count
  --every SECONDS    how often to look (default 1)
  --grace SECONDS    how long the test has to end by itself before it is
                     killed (default 20)

Give --when, --process or both. Ends with the test's own exit code, or with 3
if it stopped the test or never started it.

examples:
  guard.sh --process '^(steam|retroarch)$' -- ./compare.sh ...
  guard.sh --when 'test -e ~/stop-testing' -- ./run-title.sh ...
  guard.sh --when 'journalctl -f -n 0 | grep -q -m 1 "game started"' -- ...
HELP
}

when="" pattern="" every=1 grace=20
while [ $# -gt 0 ]; do
  case $1 in
    --help | -h) usage; exit 0 ;;
    --when) when=${2:?--when needs a command}; shift 2 ;;
    --process) pattern=${2:?--process needs a pattern}; shift 2 ;;
    --every) every=${2:?--every needs seconds}; shift 2 ;;
    --grace) grace=${2:?--grace needs seconds}; shift 2 ;;
    --) shift; break ;;
    *) echo "guard.sh: unknown option $1 (see --help)" >&2; exit 2 ;;
  esac
done
[ $# -gt 0 ] && [ -n "$when$pattern" ] || { usage >&2; exit 2; }
command -v setsid > /dev/null || { echo "guard.sh: setsid (util-linux) is missing" >&2; exit 1; }

say() { echo "guard.sh: $(date +%T) $*" >&2; }
parent_of() { awk '/^PPid:/ { print $2 }' "/proc/$1/status" 2> /dev/null; }

# What runs above this script (its shell, say) isn't a reason to stop.
above=" $$ "
p=$$
while p=$(parent_of "$p") && [ -n "$p" ] && [ "$p" -gt 1 ]; do above="$above$p "; done

job="" watcher=""
# Whether this script started the process, itself or through the test.
is_ours() {
  local p=$1
  [ -n "$job" ] && [ "$(ps -o sid= -p "$p" | tr -d ' ')" = "$job" ] && return 0
  while [ -n "$p" ] && [ "$p" -gt 1 ]; do
    [ "$p" = "$$" ] && return 0
    p=$(parent_of "$p")
  done
  return 1
}
# Prints the program that is a reason to stop, if there is one.
other_program() {
  [ -n "$pattern" ] || return 1
  local p
  for p in $(pgrep -- "$pattern"); do
    [[ $above == *" $p "* ]] && continue
    is_ours "$p" && continue
    echo "$(cat "/proc/$p/comm" 2> /dev/null) (process $p) runs"
    return 0
  done
  return 1
}

stop_watcher() {
  [ -n "$watcher" ] && kill -TERM -- "-$watcher" 2> /dev/null
  watcher=""
}
# The test runs in a session of its own, so its process group holds what it
# started and nothing else. It is asked first, so that an emulator can leave
# the Kinect dark.
stop_job() {
  [ -n "$job" ] || return
  kill -TERM "$job" 2> /dev/null
  local i
  for ((i = 0; i < grace * 5; ++i)); do
    kill -0 "$job" 2> /dev/null || break
    sleep 0.2
  done
  kill -KILL -- "-$job" 2> /dev/null
}
trap 'say "asked to end: stopping the test"; stop_watcher; stop_job; exit 130' INT TERM HUP
trap stop_watcher EXIT

if reason=$(other_program); then
  say "not started: $reason"
  exit 3
fi
setsid "$@" &
job=$!
reason=""
while kill -0 "$job" 2> /dev/null; do
  if [ -n "$when" ]; then
    if [ -z "$watcher" ]; then
      setsid bash -c "$when" > /dev/null 2>&1 &
      watcher=$!
    elif ! kill -0 "$watcher" 2> /dev/null; then
      if wait "$watcher"; then
        watcher=""
        reason="the command given with --when succeeded"
        break
      fi
      watcher=""
    fi
  fi
  reason=$(other_program) && break
  sleep "$every"
done
stop_watcher
if [ -n "$reason" ]; then
  say "stopping the test: $reason"
  stop_job
  say "stopped"
  exit 3
fi
wait "$job"
