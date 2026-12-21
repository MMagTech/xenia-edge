#!/bin/bash
# One Kinect, one run at a time: runs a command while holding the test kit's
# lock, waiting for its turn if another run has it. The kernel gives the lock
# back when the command and everything it started have ended, however they
# ended, so there is nothing to clean up after a crash.
set -u

usage() {
  cat <<'HELP'
usage: lock.sh [--for TEXT] [--wait SECONDS] -- COMMAND [ARGUMENTS]
       lock.sh --status

  --for TEXT       what the lock is for, shown by --status
  --wait SECONDS   give up after this long (default: wait without limit;
                   0: don't wait)
  --status         say who has the lock; ends with 0 if it is free, 1 if not

run-title.sh, compare.sh and record.sh take the lock by themselves. Use this
for anything else that needs the Kinect or a quiet computer.

The lock is the file KINECT_TESTKIT_LOCK names, by default
kinect-testkit.lock in XDG_RUNTIME_DIR, or in /tmp without one.
HELP
}

LOCK=${KINECT_TESTKIT_LOCK:-${XDG_RUNTIME_DIR:-/tmp}/kinect-testkit.lock}
purpose="" limit="" status=""
while [ $# -gt 0 ]; do
  case $1 in
    --help | -h) usage; exit 0 ;;
    --for) purpose=${2:?--for needs a text}; shift 2 ;;
    --wait) limit=${2:?--wait needs seconds}; shift 2 ;;
    --status) status=1; shift ;;
    --) shift; break ;;
    *) echo "lock.sh: unknown option $1 (see --help)" >&2; exit 2 ;;
  esac
done
command -v flock > /dev/null || { echo "lock.sh: flock (util-linux) is missing" >&2; exit 1; }
exec 9>> "$LOCK" || exit 1

if [ -n "$status" ]; then
  flock -n 9 && { echo "free"; exit 0; }
  echo "taken: $(cat "$LOCK")"
  exit 1
fi
[ $# -gt 0 ] || { usage >&2; exit 2; }

if [ -z "${KINECT_TESTKIT_LOCKED:-}" ]; then
  if ! flock -n 9; then
    [ "$limit" = 0 ] || echo "lock.sh: waiting for: $(cat "$LOCK")" >&2
    flock ${limit:+-w "$limit"} 9 || { echo "lock.sh: didn't get the lock" >&2; exit 1; }
  fi
  echo "${purpose:-$1}, process $$, since $(date '+%F %T')" > "$LOCK"
fi
# The command keeps file 9 open, and with it the lock. Test kit tools it runs
# see the variable and don't wait for a lock that is already theirs.
export KINECT_TESTKIT_LOCKED=1
exec "$@"
