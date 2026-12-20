#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QT_OFFSCREEN_ROOT="${FONT_PICKER_OFFSCREEN_QT_ROOT:-/Applications/Soundly.app/Contents}"
VALIDATION="${FONT_PICKER_QT_VALIDATION:-$HOME/Documents/ResolveFusionTemplate/validation}"
CORE="${FONT_PICKER_QT_CORE_INCLUDE:-$VALIDATION/native-localization-probe-2026-10-09/deps/include}"
WIDGETS="${FONT_PICKER_QT_WIDGETS_INCLUDE:-$VALIDATION/fairlight-fx-localization-research-2026-10-23/pilot-r3/include}"
TEMP="$(mktemp -d)"
trap 'rm -rf "$TEMP"' EXIT
OUT="${2:-$TEMP}"
FIXTURE="${3:-qt_picker_smoke.cpp}"
mkdir -p "$TEMP/home" "$TEMP/runner" "$OUT"
FRAMEWORKS="$QT_OFFSCREEN_ROOT/Frameworks"
PLATFORMS="${FONT_PICKER_OFFSCREEN_PLATFORMS:-$QT_OFFSCREEN_ROOT/plugins/platforms}"
test -f "$PLATFORMS/libqoffscreen.dylib"
ln -s "$FRAMEWORKS" "$TEMP/Frameworks"
clang++ -std=c++17 -Wno-return-type-c-linkage -framework CoreFoundation -I "$CORE" -I "$WIDGETS" "$ROOT/tests/$FIXTURE" \
  -Wl,-rpath,"$FRAMEWORKS" "$FRAMEWORKS/QtCore.framework/Versions/5/QtCore" \
  "$FRAMEWORKS/QtGui.framework/Versions/5/QtGui" "$FRAMEWORKS/QtWidgets.framework/Versions/5/QtWidgets" -o "$TEMP/runner/fixture"
run_fixture() {
  HOME="$TEMP/home" DYLD_FRAMEWORK_PATH="$FRAMEWORKS" QT_QPA_PLATFORM=offscreen QT_QPA_PLATFORM_PLUGIN_PATH="$PLATFORMS" "$TEMP/runner/fixture" "$@"
}
PAYLOAD="${1:-$ROOT/build/FontSearchPicker.dylib}"
run_fixture "$PAYLOAD" "$OUT"
if [[ "$FIXTURE" == qt_picker_smoke.cpp ]]; then
  run_fixture "$PAYLOAD" "$OUT" verify-remembered-mode
fi
