#!/bin/sh
# test route: menu -> New Game -> skip intro -> name A / callsign B -> briefing -> BEGIN (mission 1)
# menus follow the pointer (TF_CLICK x,y = 320x200 screen coordinates);
# TF_MOUSE moves only reach the mission's mouse look
cd "$(dirname "$0")"
export TF_CLICK="${TF_CLICK:-40,8,12500;160,100,17000;2,1,33500}"
export TF_KEYS="${TF_KEYS:-20000:39:150;24000:1e:150;25000:1c:150;26500:30:150;27500:1c:150}"
./run_test.sh "${1:-50}"
