#!/bin/bash
# Installs the APK on the running emulator, plays the test ROM and takes screenshots.
set -eu
apk=$1
here=$(cd "$(dirname "$0")" && pwd)
out=test-output
app=io.github.zukofl.mgba
mkdir -p "$out"

shot() { sleep "${2:-2}"; adb exec-out screencap -p > "$out/$1.png"; }
fail() { echo "FAILED: $1"; exit 1; }
alive() { adb shell pidof $app > /dev/null || fail "mGBA is not running $1"; }
# Red, green and blue of a point of the game picture, 0 to 255
colour() { convert "$out/$1.png" -crop 1x1+100+600 +repage -depth 8 txt:- | sed -n 's/.*(\([0-9]*\),\([0-9]*\),\([0-9]*\).*/\1 \2 \3/p' | tail -1; }
save_log() { adb logcat -d > "$out/logcat.txt" || true; }
# Small copies go into the job log, to look at a run without downloading the artifact
finish()
{
  save_log
  echo "=== log of the app"
  grep -E " (mgba|Qt|QtCore|SDL|SDL/APP|AndroidRuntime|DEBUG) *:|libmgba" "$out/logcat.txt" | cut -c1-220 | tail -150 || true
  for f in "$out"/*.png; do
    echo "=== image $(basename "$f")"
    convert "$f" -resize 25% -quality 70 jpg:- | base64 -w 180
    echo "=== end"
  done
}
trap finish EXIT

cp "$here/padtest.gba" .

adb root; sleep 3; adb wait-for-device
adb shell settings put global hide_error_dialogs 1   # the launcher of the emulator likes to hang
adb logcat -G 8M; adb logcat -c
adb install "$apk"

# First start: the question about access to files
adb shell am start -n $app/.StartActivity
shot 01-first-start 6
adb shell am force-stop $app

adb push padtest.gba /sdcard/Download/padtest.gba
adb shell appops set $app MANAGE_EXTERNAL_STORAGE allow

adb shell am start -n $app/.StartActivity
shot 02-no-game 15
alive "after the start"
adb shell ls -l /sdcard/mGBA
adb shell ls /sdcard/mGBA/scripts/input-display.lua > /dev/null || fail "the scripts were not unpacked"
adb shell am force-stop $app; sleep 2

adb shell am start -n $app/.EmulatorActivity -e applicationArguments /sdcard/Download/padtest.gba
shot 03-game 12
alive "after loading a ROM"
read -r r g b < <(colour 03-game)
echo "colour without buttons: $r $g $b"
[ "$b" -gt 60 ] && [ "$r" -lt 30 ] || fail "the test ROM is not on the screen"

read -r w h < <(adb shell wm size | sed -n 's/.*: \([0-9]*\)x\([0-9]*\).*/\1 \2/p')
echo "screen $w x $h"
# Hold a finger on the right of the d-pad: the picture turns from blue to a dark red
x=$((w * 40 / 100)); y=$((h * 725 / 1000))
adb shell input swipe $x $y $x $y 5000 &
shot 04-dpad-held 2
wait
read -r r g b < <(colour 04-dpad-held)
echo "colour with the d-pad held: $r $g $b"
[ "$b" -lt 30 ] || fail "the on-screen d-pad does not reach the game"
shot 05-released 1
read -r r g b < <(colour 05-released)
[ "$b" -gt 60 ] || fail "the d-pad stays held"

adb shell settings put system accelerometer_rotation 0
adb shell settings put system user_rotation 1
shot 06-landscape 4
alive "after rotating"
adb shell settings put system user_rotation 0
sleep 3

# The game must be saved when the app goes to the background, and go on afterwards
adb shell input keyevent HOME; sleep 3
adb shell ls -l /sdcard/Download
adb shell ls /sdcard/Download/padtest.sav /sdcard/Download/padtest.auto.ss > /dev/null || fail "nothing was saved in the background"
adb shell am start -n $app/.StartActivity
shot 07-after-background 5
alive "after coming back"
adb shell input swipe $x $y $x $y 5000 &
shot 08-dpad-again 2
wait
read -r r g b < <(colour 08-dpad-again)
[ "$b" -lt 30 ] || fail "the game does not go on after coming back"

# Places on the screen of the Pixel 6 (1080 x 2400) in portrait
tap() { adb shell input tap "$1" "$2"; sleep "${3:-1}"; }
tool() { tap 545 163; tap 630 "$1" 3; }   # an entry of the Tools menu

# Save into the first slot on the page with the save states, then only look at it
tap 540 968; shot 09-states 1
tap 200 740 2
adb shell ls /sdcard/Download/padtest.ss1 > /dev/null || fail "the save state was not written"
tap 660 968; shot 10-states-again 1
adb shell input keyevent BACK; sleep 1

tool 692; shot 11-settings 1; adb shell input keyevent BACK; sleep 1
tool 463; shot 12-cheats 1;   adb shell input keyevent BACK; sleep 1
tool 539; shot 13-scripting 1; adb shell input keyevent BACK; sleep 1
tap 180 968 3; shot 14-open 1; adb shell input keyevent BACK; sleep 1
alive "after the windows"

# The game still listens
adb shell input swipe $x $y $x $y 5000 &
shot 15-dpad-after-windows 2
wait
read -r r g b < <(colour 15-dpad-after-windows)
[ "$b" -lt 30 ] || fail "the game does not go on after the windows"

# Back asks before closing
adb shell input keyevent BACK
shot 16-back 2
alive "after Back"

adb shell top -b -n 1 -H -p "$(adb shell pidof $app)" | head -25 | tee "$out/top.txt"
save_log
if grep -E "FATAL EXCEPTION|Fatal signal" -A 25 "$out/logcat.txt" | grep -E "mgba|qtproject|libsdl"; then
  fail "a crash of mGBA was logged"
fi
echo "All tests passed"
