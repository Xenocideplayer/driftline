#!/bin/sh
# Makes dist/Driftline-<version>-<arch>.AppImage: one file that runs on other Linux systems without
# installing anything.
#
#   sh packaging/linux/appimage.sh
#
# UNTESTED: the AppImage step itself has never been run, because the tools below were not available.
#
# Needs what ./build.sh needs, plus two tools that are used if present and never downloaded:
#   linuxdeploy             (on PATH, or set LINUXDEPLOY=/path/to/it)
#   linuxdeploy-plugin-qt   (on PATH, or next to linuxdeploy)
# The newer "appimage" output of linuxdeploy may try to fetch a small runtime file from the internet;
# set LDAI_RUNTIME_FILE=/path/to/runtime-<arch> to give it a local one.
# Without the tools this script still fills <build>/AppDir, then stops and says what is missing.
# Set BUILD_DIR to build somewhere else than build-linux.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd) || exit 1
build=${BUILD_DIR:-$root/build-linux}
mkdir -p "$build" || exit 1
build=$(cd "$build" && pwd) || exit 1

if ! cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr > "$build/configure.log" 2>&1; then
    tail -n 30 "$build/configure.log"
    echo "CONFIGURE FAILED (full log: $build/configure.log)"
    exit 1
fi
if ! cmake --build "$build" --target driftline --parallel "$(nproc)" > "$build/build.log" 2>&1; then
    tail -n 30 "$build/build.log"
    echo "BUILD FAILED (full log: $build/build.log)"
    exit 1
fi

appdir=$build/AppDir
rm -rf "$appdir"
if ! DESTDIR="$appdir" cmake --install "$build" --prefix /usr --strip > "$build/install.log" 2>&1; then
    tail -n 20 "$build/install.log"
    echo "INSTALL INTO AppDir FAILED (full log: $build/install.log)"
    exit 1
fi
echo "AppDir ready: $appdir"

arch=$(uname -m)
deploy=${LINUXDEPLOY:-$(command -v linuxdeploy || command -v "linuxdeploy-$arch.AppImage")}
if [ -z "$deploy" ] || ! command -v "$deploy" > /dev/null; then
    echo "NO APPIMAGE MADE: linuxdeploy was not found. Put it on PATH or set LINUXDEPLOY. Nothing was downloaded."
    exit 3
fi
deploy=$(command -v "$deploy")
case "$deploy" in /*) ;; *) deploy=$PWD/$deploy ;; esac
beside=$(dirname "$deploy")
if ! command -v linuxdeploy-plugin-qt > /dev/null && ! command -v "linuxdeploy-plugin-qt-$arch.AppImage" > /dev/null \
    && [ ! -x "$beside/linuxdeploy-plugin-qt" ] && [ ! -x "$beside/linuxdeploy-plugin-qt-$arch.AppImage" ]; then
    echo "NO APPIMAGE MADE: linuxdeploy-plugin-qt was not found. Put it on PATH or next to linuxdeploy. Nothing was downloaded."
    exit 3
fi
qmake=${QMAKE:-$(command -v qmake6 || echo /usr/lib/qt6/bin/qmake)}
if [ ! -x "$qmake" ]; then
    echo "NO APPIMAGE MADE: Qt 6's qmake was not found. Set QMAKE to it."
    exit 3
fi

version=$(sed -n 's/^CMAKE_PROJECT_VERSION:[A-Z]*=//p' "$build/CMakeCache.txt")
name=Driftline-$version-$arch.AppImage
rm -f "$build/$name"
# The two names for the output file are what older and newer linuxdeploy look for.
if ! (cd "$build" && QMAKE="$qmake" OUTPUT="$name" LDAI_OUTPUT="$name" "$deploy" --appdir "$appdir" \
        --desktop-file "$appdir/usr/share/applications/driftline.desktop" \
        --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/driftline.png" \
        --plugin qt --output appimage > "$build/appimage.log" 2>&1) || [ ! -f "$build/$name" ]; then
    tail -n 20 "$build/appimage.log"
    echo "APPIMAGE FAILED (full log: $build/appimage.log)"
    exit 1
fi
mkdir -p "$root/dist" && cp "$build/$name" "$root/dist/" || exit 1
echo "Done: $root/dist/$name"
