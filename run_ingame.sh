#!/bin/sh
# test route: menu -> New Game -> skip intro -> name A / callsign B -> briefing -> BEGIN (mission 1)
cd "$(dirname "$0")"
M=""; for i in $(seq 0 12); do M="$M$((10300+i*100)):-200:-200;"; done; M="${M}11800:40:6;"
for i in $(seq 0 12); do M="$M$((31000+i*100)):-200:-200;"; done; M="${M}32500:12:3"
export TF_MOUSE="$M" TF_CLICK="80,8,12500;80,8,17000;20,4,33500"
export TF_KEYS="${TF_KEYS:-20000:39:150;24000:1e:150;25000:1c:150;26500:30:150;27500:1c:150}"
./run_test.sh "${1:-50}"
