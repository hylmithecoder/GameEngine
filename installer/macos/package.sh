#!/usr/bin/env bash
# Builds IlmeeeEngine.app from a macOS build tree and wraps it in a .dmg.
#
#   installer/macos/package.sh <build-dir> <version> [arch]
#
# Environment:
#   DEPS_PREFIX     prefix holding the source-built dependencies (SDL3, KTX,
#                   FFmpeg, Vulkan loader); their dylibs are copied in
#   MOLTENVK_DIR    folder containing libMoltenVK.dylib (+ MoltenVK_icd.json)
#   MIN_MACOS       minimum macOS (default 13.0); every Mach-O is checked
#   RT_SERVER_BIN   ilmeee-realtime binary (default: cargo release build)
#
# Output in dist/:
#   IlmeeeEngine-<version>-macos-<arch>.dmg   (drag to Applications)
#
# Layout (cmake/Macos.cmake installs the first three):
#   Contents/MacOS/       IlmeeeHub (CFBundleExecutable), GameEngineSDL,
#                         IlmeeePlayer, HandlerIlmeeeEngine, ilmeee-realtime
#   Contents/Frameworks/  libIlmeeeEngine/Editor + every non-system dylib
#   Contents/Resources/   assets/, include/, vulkan/icd.d/, AppIcon.icns
# The bundle is ad-hoc signed (no Apple Developer ID): on first launch use
# right-click > Open, or `xattr -dr com.apple.quarantine IlmeeeEngine.app`.
set -euo pipefail

BUILD=${1:?usage: package.sh <build-dir> <version> [arch]}
VERSION=${2:?usage: package.sh <build-dir> <version> [arch]}
ARCH=${3:-$(uname -m)}
MIN_MACOS=${MIN_MACOS:-13.0}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DIST="$ROOT/dist"
APP="$DIST/stage/IlmeeeEngine.app"
NAME="IlmeeeEngine-$VERSION-macos-$ARCH"
FW="$APP/Contents/Frameworks"
MACOS="$APP/Contents/MacOS"
RES="$APP/Contents/Resources"

rm -rf "$DIST"
mkdir -p "$DIST/stage"
cmake --install "$BUILD" --prefix "$APP"
mkdir -p "$FW" "$RES"

# ---- LAN server (server/realtime) --------------------------------------------
RT_BIN=${RT_SERVER_BIN:-$ROOT/server/realtime/target/release/ilmeee-realtime}
if [ -f "$RT_BIN" ]; then
    cp "$RT_BIN" "$MACOS/ilmeee-realtime"
    echo "  + ilmeee-realtime"
elif [ -n "${CI:-}" ]; then
    echo "::error::$RT_BIN not found (cargo build --release in server/realtime)"; exit 1
else
    echo "ilmeee-realtime not built: Host on LAN will be unavailable"
fi

# ---- MoltenVK (the Vulkan driver) ---------------------------------------------
# The Vulkan loader looks for drivers in <bundle>/Contents/Resources/vulkan/icd.d;
# library_path is relative to the JSON file.
if [ -n "${MOLTENVK_DIR:-}" ] && [ -f "$MOLTENVK_DIR/libMoltenVK.dylib" ]; then
    cp "$MOLTENVK_DIR/libMoltenVK.dylib" "$FW/"
    mkdir -p "$RES/vulkan/icd.d"
    api=$(sed -n 's/.*"api_version" *: *"\([^"]*\)".*/\1/p' "$MOLTENVK_DIR/MoltenVK_icd.json" 2>/dev/null | head -1)
    cat > "$RES/vulkan/icd.d/MoltenVK_icd.json" <<EOF
{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "../../../Frameworks/libMoltenVK.dylib",
        "api_version": "${api:-1.2.0}",
        "is_portability_driver": true
    }
}
EOF
    echo "  + libMoltenVK.dylib (ICD api ${api:-1.2.0})"
elif [ -n "${CI:-}" ]; then
    echo "::error::MOLTENVK_DIR does not contain libMoltenVK.dylib"; exit 1
else
    echo "MoltenVK not bundled: the system needs a Vulkan driver (Vulkan SDK)"
fi

# ---- third-party dylibs ---------------------------------------------------------
is_macho() { file -b "$1" | grep -q 'Mach-O'; }
is_system() {
    case "$1" in
        /usr/lib/*|/System/*) return 0 ;;
        *) return 1 ;;
    esac
}
# Where an @rpath/<name> dependency comes from on the build machine.
find_dep() {
    local name=$1
    for d in "$FW" "${DEPS_PREFIX:+$DEPS_PREFIX/lib}" "$BUILD/lib"; do
        [ -n "$d" ] && [ -f "$d/$name" ] && { echo "$d/$name"; return 0; }
    done
    return 1
}
machos() { find "$MACOS" "$FW" -type f -print0; }

echo "Bundling dylib dependencies"
added=1
while [ "$added" = 1 ]; do # until a pass adds nothing (transitive deps)
    added=0
    while IFS= read -r -d '' bin; do
        is_macho "$bin" || continue
        # otool -L: first line is the file itself (for dylibs also its id).
        while read -r dep _; do
            is_system "$dep" && continue
            name=$(basename "$dep")
            [ -f "$FW/$name" ] && continue
            case "$dep" in
                @rpath/*|@loader_path/*|@executable_path/*)
                    src=$(find_dep "$name") || { echo "::error::$bin needs $dep, not found"; exit 1; } ;;
                /*) src=$dep ;;
                *) continue ;;
            esac
            cp -L "$src" "$FW/$name"
            chmod u+w "$FW/$name"
            echo "  + $name"
            added=1
        done < <(otool -L "$bin" | tail -n +2)
    done < <(machos)
done

# Every reference to a bundled dylib becomes @rpath/<name>; dylibs find each
# other through @loader_path, executables through @executable_path/../Frameworks.
echo "Rewriting install names"
while IFS= read -r -d '' bin; do
    is_macho "$bin" || continue
    case "$bin" in
        "$FW"/*) install_name_tool -id "@rpath/$(basename "$bin")" "$bin" 2>/dev/null || true ;;
    esac
    while read -r dep _; do
        is_system "$dep" && continue
        name=$(basename "$dep")
        [ "$dep" = "@rpath/$name" ] && continue
        [ -f "$FW/$name" ] && install_name_tool -change "$dep" "@rpath/$name" "$bin"
    done < <(otool -L "$bin" | tail -n +2)
    # Drop absolute build-machine rpaths, add the bundle ones.
    while read -r rp; do
        case "$rp" in
            @*) ;;
            *) install_name_tool -delete_rpath "$rp" "$bin" 2>/dev/null || true ;;
        esac
    done < <(otool -l "$bin" | awk '/LC_RPATH/{f=1} f&&/ path /{print $2; f=0}')
    case "$bin" in
        "$MACOS"/*) want="@executable_path/../Frameworks" ;;
        *) want="@loader_path" ;;
    esac
    otool -l "$bin" | awk '/LC_RPATH/{f=1} f&&/ path /{print $2; f=0}' | grep -qxF "$want" ||
        install_name_tool -add_rpath "$want" "$bin"
done < <(machos)

# ---- checks ------------------------------------------------------------------------
fail=0
echo "Checking for build-machine paths and minimum macOS ($MIN_MACOS)"
while IFS= read -r -d '' bin; do
    is_macho "$bin" || continue
    while read -r dep _; do
        case "$dep" in
            /usr/lib/*|/System/*|@rpath/*) ;;
            *) echo "::error::${bin#$APP/} depends on $dep"; fail=1 ;;
        esac
    done < <(otool -L "$bin" | tail -n +2)
    # LC_BUILD_VERSION minos (or LC_VERSION_MIN_MACOSX version on old dylibs).
    minos=$(otool -l "$bin" | awk '/LC_BUILD_VERSION|LC_VERSION_MIN_MACOSX/{f=1} f&&/ (minos|version) /{print $2; exit}')
    if [ -n "$minos" ] && [ "$(printf '%s\n%s\n' "$minos" "$MIN_MACOS" | sort -V | tail -1)" != "$MIN_MACOS" ]; then
        echo "::error::${bin#$APP/} needs macOS $minos (> $MIN_MACOS)"; fail=1
    fi
done < <(machos)
[ "$fail" = 0 ] || exit 1

# ---- Info.plist + icon ----------------------------------------------------------------
SHORT_VERSION=$(printf '%s' "$VERSION" | sed -E 's/^([0-9]+(\.[0-9]+){0,2}).*/\1/')
sed -e "s|@VERSION@|$VERSION|g" -e "s|@SHORT_VERSION@|${SHORT_VERSION:-0.0.0}|g" \
    -e "s|@MIN_MACOS@|$MIN_MACOS|g" \
    "$ROOT/installer/macos/Info.plist.in" > "$APP/Contents/Info.plist"
printf 'APPL????' > "$APP/Contents/PkgInfo"

ICON_SRC="$ROOT/assets/icons/app_icon.bmp"
if [ -f "$ICON_SRC" ] && command -v sips >/dev/null && command -v iconutil >/dev/null; then
    tmp=$(mktemp -d)
    sips -s format png "$ICON_SRC" --out "$tmp/icon.png" >/dev/null
    mkdir "$tmp/AppIcon.iconset"
    for s in 16 32 128 256 512; do
        sips -z $s $s "$tmp/icon.png" --out "$tmp/AppIcon.iconset/icon_${s}x${s}.png" >/dev/null
        d=$((s * 2))
        sips -z $d $d "$tmp/icon.png" --out "$tmp/AppIcon.iconset/icon_${s}x${s}@2x.png" >/dev/null
    done
    iconutil -c icns "$tmp/AppIcon.iconset" -o "$RES/AppIcon.icns"
    rm -rf "$tmp"
    echo "  + AppIcon.icns"
fi

cat > "$RES/VERSION.txt" <<EOF
Ilmeee Engine $VERSION (macOS $ARCH, min $MIN_MACOS)
commit ${GITHUB_SHA:-$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)}
built $(date -u +%Y-%m-%dT%H:%M:%SZ)
EOF

# ---- signing (ad-hoc) -----------------------------------------------------------------
# Inside out: dylibs, then executables, then the bundle (which seals Resources).
echo "Signing (ad-hoc)"
while IFS= read -r -d '' bin; do
    is_macho "$bin" && codesign --force --sign - --timestamp=none "$bin"
done < <(find "$FW" -type f -print0)
while IFS= read -r -d '' bin; do
    is_macho "$bin" && codesign --force --sign - --timestamp=none "$bin"
done < <(find "$MACOS" -type f -print0)
codesign --force --sign - --timestamp=none "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"

# ---- smoke test: every dylib loads, the player starts ---------------------------------
echo "Smoke test"
for lib in "$FW"/*.dylib; do
    python3 -c 'import ctypes,sys; ctypes.CDLL(sys.argv[1])' "$lib" ||
        { echo "::error::cannot load $(basename "$lib")"; fail=1; }
done
# Without a game the player exits 2 ("No game.json found"); a dyld error
# (missing library / symbol) aborts instead.
set +e
out=$("$MACOS/IlmeeePlayer" 2>&1); code=$?
set -e
echo "IlmeeePlayer exit $code: $out" | head -5
if [ "$code" -ne 2 ] || printf '%s' "$out" | grep -q 'dyld'; then
    echo "::error::IlmeeePlayer did not start"; fail=1
fi
[ "$fail" = 0 ] || exit 1

echo "Bundle:"
(cd "$APP/Contents" && find . -maxdepth 2 -not -path './Resources/assets/*' -not -path './Resources/include/*' | sort | sed 's|^|  |')

# ---- .dmg ---------------------------------------------------------------------------
ln -s /Applications "$DIST/stage/Applications"
hdiutil create -volname "Ilmeee Engine $VERSION" -srcfolder "$DIST/stage" \
    -ov -format UDZO "$DIST/$NAME.dmg"
(cd "$DIST" && shasum -a 256 "$NAME.dmg" > "$NAME.dmg.sha256")
echo "dist/$NAME.dmg"
