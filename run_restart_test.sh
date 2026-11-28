#!/bin/sh
# Restart test: run 1 is killed hard in the middle (like a crash, or the game
# ended from the Task Manager) and leaves whatever temporary / swap / save
# files it had; run 2 starts again with them there and must reach its first
# screens cleanly.  (Future Shock crashed at start-up on its own leftover
# swap files.)  ./run_restart_test.sh [T1] [T2]
#   T1 seconds of run 1 (default 45) - set TF_KEYS / CLICK / TYPE to get into play
#   T2 seconds of run 2 (default 20) - started without the test scripts
cd "$(dirname "$0")"
T1=${1:-45}; T2=${2:-20}
ls -1 game/hd > .restart_before 2>/dev/null
./run_test.sh "$T1" > /dev/null 2>&1
cp tfshock.log tfshock.run1.log
ls -1 game/hd > .restart_after 2>/dev/null
echo "files run 1 left in game/hd:"; comm -13 .restart_before .restart_after | sed 's/^/  /'
unset TF_KEYS TF_CLICK TF_TYPE TF_MOUSE
./run_test.sh "$T2" > /dev/null 2>&1
rm -f .restart_before .restart_after
if grep -q "FATAL" tfshock.log; then echo "RUN 2 FAILED:"; grep -A2 "FATAL" tfshock.log; exit 1; fi
echo "run 2 started cleanly (log: tfshock.log, run 1: tfshock.run1.log)"
