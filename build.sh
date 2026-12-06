#!/bin/sh
set -e

case "$1" in
    x86) triplet=i686-w64-mingw32; architecture=-march=i686 ;;
    x64) triplet=x86_64-w64-mingw32; architecture=-march=x86-64 ;;
    *) echo "Usage: sh build.sh x86|x64" >&2; exit 2 ;;
esac

cd "$(dirname "$0")"
mkdir -p build
compiler=$CXX
resource_compiler=$WINDRES
if [ -z "$compiler" ]; then compiler=$triplet-g++; fi
if [ -z "$resource_compiler" ]; then resource_compiler=$triplet-windres; fi

"$resource_compiler" --codepage=65001 -I src src/resource.rc "build/resource-$1.o"
"$compiler" -std=c++17 -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 \
    -Os "$architecture" -mtune=generic -Wall -Wextra -Wpedantic \
    -ffunction-sections -fdata-sections -municode -mwindows -static -s -Wl,--gc-sections \
    src/main.cpp src/upload.cpp src/highlight.cpp src/history.cpp src/history_tools.cpp src/updater.cpp src/tray_menu.cpp src/editor.cpp src/light_capture.cpp src/video_history.cpp src/video_preview.cpp src/save_recovery.cpp src/image.cpp src/appearance.cpp src/i18n.cpp src/ocr.cpp src/ocr_review.cpp src/ocr_table.cpp src/redaction.cpp src/form.cpp src/recording.cpp "build/resource-$1.o" -o "build/Vyriz-$1.exe" \
    -lgdi32 -lcomdlg32 -lcomctl32 -lshell32 -lshlwapi -ldwmapi -lwindowscodecs -lole32 -luuid -lstrmiids -loleaut32 -lwinhttp -lbcrypt -lmsimg32 -lwinmm
