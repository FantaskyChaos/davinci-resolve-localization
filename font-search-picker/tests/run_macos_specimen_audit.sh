#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QT_LIBS="${FONT_PICKER_HOST_QT_LIBS:-/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Frameworks}"
VALIDATION="${FONT_PICKER_QT_VALIDATION:-$HOME/Documents/ResolveFusionTemplate/validation}"
CORE="${FONT_PICKER_QT_CORE_INCLUDE:-$VALIDATION/native-localization-probe-2026-10-09/deps/include}"
WIDGETS="${FONT_PICKER_QT_WIDGETS_INCLUDE:-$VALIDATION/fairlight-fx-localization-research-2026-10-23/pilot-r3/include}"
TEMP="$(mktemp -d)"
trap 'rm -rf "$TEMP"' EXIT
clang++ -std=c++17 -O2 -fblocks -I "$CORE" -I "$WIDGETS" \
  -framework CoreText -framework CoreFoundation -framework CoreGraphics -Wl,-rpath,"$QT_LIBS" \
  "$QT_LIBS/libQt5Core.5.dylib" "$QT_LIBS/libQt5Gui.5.dylib" "$QT_LIBS/libQt5Widgets.5.dylib" \
  "$ROOT/tests/macos_specimen_audit.cpp" -o "$TEMP/audit"
"$TEMP/audit"
