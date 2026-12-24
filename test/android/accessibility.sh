#!/bin/sh
# The app on Android 10 with an accessibility client connected and its
# steadiness slider dragged (project.md sec 10.7): Qt's bridge builds a
# RangeInfo for any widget with a value range, with a constructor Android
# has public only from API 30, and leaves the exception pending, so the
# next JNI call aborts. qtkit_value_guard hands sliders and scroll bars
# to Qt without a value, so the node is never asked for.
#
#   test/android/accessibility.sh APK
#
# HULL and ADB name the programs; APP_ID the package. A UiAutomation
# client (`uiautomator events`) stands in for an accessibility service:
# the image has none, and to Qt it is the same, an enabled
# AccessibilityManager. With the workaround taken out these steps abort
# the app 85 ms after the NoSuchMethodError (2026-12-23).
#
# Terminates: the phone is booted under timeout 900 and stopped on exit,
# each wait below is bounded by a count, and the client by timeout 200.

set -eu

apk=${1:?usage: accessibility.sh APK}
HULL=${HULL:-hull}
ADB=${ADB:-adb}
APP_ID=${APP_ID:-se.vibes.bbq_predictor}
here=$(cd "$(dirname "$0")" && pwd)
name=bbq-a11y-$$
work=$(mktemp -d "${TMPDIR:-/tmp}/bbq-a11y.XXXXXX")
run_pid=
serial=

say() { echo "check-android-accessibility: $*"; }
fail() { say "FAILED: $*" >&2; exit 1; }

finish() {
	status=$?
	[ -n "$serial" ] && "$ADB" disconnect "$serial" >/dev/null 2>&1 || true
	"$HULL" stop "$name" >/dev/null 2>&1 || true
	[ -n "$run_pid" ] && kill "$run_pid" 2>/dev/null || true
	[ -n "$run_pid" ] && wait "$run_pid" 2>/dev/null || true
	rm -f "$work/ui.xml" "$work/hull.log" "$work/log.txt" "$work/$name/phone.conf"
	[ ! -d "$work/$name" ] || rmdir "$work/$name"
	rmdir "$work" || say "left $work behind"
	exit "$status"
}
trap finish EXIT INT TERM

[ -r "$apk" ] || fail "no APK at $apk"

say "booting an API 29 phone ($name)"
# A single machine takes no name, and is known by its file's directory.
mkdir "$work/$name"
cp "$here/api29.conf" "$work/$name/phone.conf"
timeout 900 "$HULL" run -f "$work/$name/phone.conf" >"$work/hull.log" 2>&1 &
run_pid=$!

address=
tries=0
while [ -z "$address" ]; do
	tries=$((tries + 1))
	[ "$tries" -le 60 ] || fail "no address for $name after 120 s; hull said: $(cat "$work/hull.log")"
	kill -0 "$run_pid" 2>/dev/null || fail "hull run ended: $(cat "$work/hull.log")"
	sleep 2
	address=$("$HULL" ps | awk -v n="$name" '$1 == n && $5 == "running" { print $2 }')
done
serial=$address:5555

tries=0
until "$ADB" connect "$serial" 2>&1 | grep -q "connected to"; do
	tries=$((tries + 1))
	[ "$tries" -le 30 ] || fail "adb could not reach $serial in 300 s"
	sleep 10
done
tries=0
until [ "$("$ADB" -s "$serial" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ]; do
	tries=$((tries + 1))
	[ "$tries" -le 80 ] || fail "$serial did not finish booting in 240 s"
	sleep 3
done
sdk=$("$ADB" -s "$serial" shell getprop ro.build.version.sdk | tr -d '\r')
[ "$sdk" -lt 30 ] || fail "the phone is API $sdk, where the fault cannot happen"
say "API $sdk at $serial"

"$ADB" -s "$serial" install "$apk" >/dev/null || fail "adb install $apk"
"$ADB" -s "$serial" shell pm grant "$APP_ID" android.permission.ACCESS_COARSE_LOCATION
"$ADB" -s "$serial" logcat -c
"$ADB" -s "$serial" shell monkey -p "$APP_ID" -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
sleep 30
before=$("$ADB" -s "$serial" shell pidof "$APP_ID" | tr -d '\r')
[ -n "$before" ] || fail "the app did not start"

# The places to touch, from the window's own accessibility nodes -- which
# also shows the bridge is building them, so a pass means it was asked.
"$ADB" -s "$serial" shell uiautomator dump /sdcard/ui.xml >/dev/null 2>&1
"$ADB" -s "$serial" pull /sdcard/ui.xml "$work/ui.xml" >/dev/null
centre() {
	grep -o "<node [^>]*content-desc=\"$1[^>]*>" "$work/ui.xml" | head -1 |
		sed -n 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/p' |
		awk '{ print int(($1 + $3) / 2), int(($2 + $4) / 2) }'
}
graph=$(centre "Forecast graph")
interpolation=$(centre "Default (Akima), Interpolation")
station=$(centre "Station:, Station")
# The steadiness slider, the widget the fault was first met in, said by
# its name and, through the guard, its value in words.
slider=$(centre "Steady scale")
[ -n "$graph" ] && [ -n "$interpolation" ] && [ -n "$station" ] && [ -n "$slider" ] ||
	fail "the window's nodes were not found: is Qt's accessibility bridge building them?"

tap() {
	# A finger's tap, not `input tap`, which a drop-down misses
	"$ADB" -s "$serial" shell input swipe "$1" "$2" "$1" "$2" 90
	sleep 3
}

timeout 200 "$ADB" -s "$serial" shell uiautomator events >/dev/null 2>&1 &
client=$!
sleep 5
set -- $graph; tap "$1" "$2"
set -- $slider
"$ADB" -s "$serial" shell input swipe $(($1 - 60)) "$2" $(($1 + 60)) "$2" 400; sleep 3
set -- $interpolation; tap "$1" "$2"; tap "$1" $(($2 - 270))
set -- $interpolation
"$ADB" -s "$serial" shell input swipe "$1" "$2" "$1" $(($2 - 500)) 400; sleep 3
"$ADB" -s "$serial" shell input swipe "$1" $(($2 - 500)) "$1" "$2" 400; sleep 3
set -- $station; tap "$1" "$2"
set -- $graph; tap "$1" 300
say "an accessibility client connected; waiting two minutes"
sleep 120
after=$("$ADB" -s "$serial" shell pidof "$APP_ID" | tr -d '\r')
kill "$client" 2>/dev/null || true
wait "$client" 2>/dev/null || true

"$ADB" -s "$serial" logcat -d >"$work/log.txt"
if grep -q "RangeInfo.*JNI, denied\|NoSuchMethodError.*RangeInfo" "$work/log.txt"; then
	grep "RangeInfo" "$work/log.txt" | head -3 >&2
	fail "the app asked for the RangeInfo constructor that is hidden before API 30"
fi
[ "$after" = "$before" ] || fail "the app was $before and is now '${after}': it died"
say "passed: the app ran on as $before, and never asked for RangeInfo"
