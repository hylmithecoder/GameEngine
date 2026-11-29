#!/usr/bin/env bash
# Prepares the Android SDK/NDK the engine builds with, using pinned versions.
#
#   scripts/android/setup-sdk.sh            check, then install what is missing
#   scripts/android/setup-sdk.sh --check    only report, never download
#   eval "$(scripts/android/setup-sdk.sh --env)"   setup + export ANDROID_HOME / ANDROID_NDK
#
# NDK: an NDK that is already installed is REUSED (ANDROID_NDK, ANDROID_NDK_HOME,
# ANDROID_NDK_ROOT, $ANDROID_HOME/ndk/*, $ANDROID_HOME/ndk-bundle; the pinned
# version first, else the newest r27+). Only when none is usable is the pinned
# NDK installed through sdkmanager.
#
# Everything else is pinned so builds are reproducible:
#   cmdline-tools 20.0 (bootstrap, SHA-1 from Google's repository2-3.xml)
#   platforms;android-35 + build-tools;35.0.0  (android/template compileSdk 35)
#   platform-tools (adb)
#
# Licenses: installing needs the Android SDK licenses accepted. With a terminal
# sdkmanager asks you; without one set ILMEEE_ANDROID_ACCEPT_LICENSES=1 to
# accept them (only if you agree to them).
#
# Environment: ANDROID_HOME (default ~/Android/Sdk), ANDROID_NDK (force an NDK).
# Messages go to stderr; --env prints only shell assignments on stdout.
set -euo pipefail

NDK_PINNED="27.1.12297006"   # r27b — what build-player.sh / script metadata expect
NDK_MIN_MAJOR=27             # ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES needs r27+
PLATFORM="platforms;android-35"
BUILD_TOOLS="build-tools;35.0.0"
CMDLINE_VERSION="20.0"
CMDLINE_URL="https://dl.google.com/android/repository/commandlinetools-linux-14742923_latest.zip"
CMDLINE_SHA1="48833c34b761c10cb20bcd16582129395d121b27"

MODE=install
case "${1:-}" in
  --check) MODE=check ;;
  --env) MODE=env ;;
  "" ) ;;
  -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
  *) echo "unknown option: $1" >&2; exit 2 ;;
esac

say() { echo "[android-setup] $*" >&2; }
die() { echo "[android-setup] error: $*" >&2; exit 1; }

[[ "$(uname -s)" == Linux ]] || die "this script supports Linux hosts only"
[[ "$(uname -m)" == x86_64 ]] || die "Google ships the NDK/SDK tools for x86_64 Linux only"

if [[ -z "${ANDROID_HOME:-}" ]]; then
  ANDROID_HOME="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
fi
export ANDROID_HOME

# ---- NDK detection ---------------------------------------------------------
ndk_version() { # prints Pkg.Revision of an NDK dir, or nothing
  sed -n 's/^Pkg\.Revision *= *//p' "$1/source.properties" 2>/dev/null | head -1
}
ndk_usable() {
  local dir="$1" ver
  [[ -f "$dir/build/cmake/android.toolchain.cmake" ]] || return 1
  [[ -x "$dir/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++" ]] || return 1
  ver="$(ndk_version "$dir")"
  [[ -n "$ver" && "${ver%%.*}" -ge $NDK_MIN_MAJOR ]] 2>/dev/null
}
find_ndk() {
  local c
  # An explicit choice wins, but must be usable.
  for c in "${ANDROID_NDK:-}" "${ANDROID_NDK_HOME:-}" "${ANDROID_NDK_ROOT:-}"; do
    [[ -n "$c" ]] || continue
    if ndk_usable "$c"; then echo "$c"; return 0; fi
    say "ignoring NDK at $c (missing, broken or older than r$NDK_MIN_MAJOR)"
  done
  if ndk_usable "$ANDROID_HOME/ndk/$NDK_PINNED"; then
    echo "$ANDROID_HOME/ndk/$NDK_PINNED"; return 0
  fi
  local best="" bestv=""
  for c in "$ANDROID_HOME"/ndk/* "$ANDROID_HOME/ndk-bundle"; do
    [[ -d "$c" ]] && ndk_usable "$c" || continue
    local v; v="$(ndk_version "$c")"
    if [[ -z "$bestv" ]] || [[ "$(printf '%s\n%s\n' "$bestv" "$v" | sort -V | tail -1)" == "$v" ]]; then
      best="$c"; bestv="$v"
    fi
  done
  [[ -n "$best" ]] && echo "$best"
}

# ---- sdkmanager ------------------------------------------------------------
SDKMANAGER=""
find_sdkmanager() {
  local c
  for c in "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" \
           "$ANDROID_HOME/cmdline-tools/$CMDLINE_VERSION/bin/sdkmanager"; do
    [[ -x "$c" ]] && { SDKMANAGER="$c"; return 0; }
  done
  return 1
}
need_java() {
  command -v java >/dev/null 2>&1 || die "Java 17+ is required by sdkmanager (install a JDK, e.g. openjdk 17/21)"
  local major
  major="$(java -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -1)"
  [[ -n "$major" && "$major" -ge 17 ]] 2>/dev/null ||
    die "sdkmanager needs Java 17 or newer (found: $(java -version 2>&1 | head -1))"
}
install_cmdline_tools() {
  command -v curl >/dev/null || die "curl is required"
  command -v unzip >/dev/null || die "unzip is required"
  command -v sha1sum >/dev/null || die "sha1sum is required"
  local tmp; tmp="$(mktemp -d)"
  say "downloading Android cmdline-tools $CMDLINE_VERSION ..."
  curl -fL --retry 3 -sS -o "$tmp/tools.zip" "$CMDLINE_URL"
  echo "$CMDLINE_SHA1  $tmp/tools.zip" | sha1sum -c --status ||
    { rm -rf "$tmp"; die "cmdline-tools checksum mismatch (download corrupted or tampered)"; }
  unzip -q "$tmp/tools.zip" -d "$tmp/x"
  mkdir -p "$ANDROID_HOME/cmdline-tools"
  rm -rf "$ANDROID_HOME/cmdline-tools/latest"
  mv "$tmp/x/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
  rm -rf "$tmp"
  SDKMANAGER="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
}
accept_licenses() {
  # Already accepted on this machine (sdkmanager / Android Studio wrote it)?
  [[ -s "$ANDROID_HOME/licenses/android-sdk-license" ]] && return 0
  if [[ -t 0 && -t 2 ]]; then
    say "review and accept the Android SDK licenses:"
    "$SDKMANAGER" --sdk_root="$ANDROID_HOME" --licenses >&2
  elif [[ "${ILMEEE_ANDROID_ACCEPT_LICENSES:-}" == 1 ]]; then
    say "accepting Android SDK licenses (ILMEEE_ANDROID_ACCEPT_LICENSES=1)"
    yes | "$SDKMANAGER" --sdk_root="$ANDROID_HOME" --licenses >/dev/null 2>&1 || true
  else
    die "Android SDK licenses not accepted yet: run scripts/android/setup-sdk.sh in a terminal, or set ILMEEE_ANDROID_ACCEPT_LICENSES=1"
  fi
}
sdk_install() { # packages...
  say "installing: $*"
  "$SDKMANAGER" --sdk_root="$ANDROID_HOME" --install "$@" >&2 ||
    die "sdkmanager failed to install: $*"
}

# ---- report / install --------------------------------------------------------
NDK_DIR="$(find_ndk || true)"
missing=()
[[ -n "$NDK_DIR" ]] || missing+=("ndk;$NDK_PINNED")
[[ -f "$ANDROID_HOME/platforms/android-35/android.jar" ]] || missing+=("$PLATFORM")
[[ -x "$ANDROID_HOME/build-tools/35.0.0/aapt2" ]] || missing+=("$BUILD_TOOLS")
[[ -x "$ANDROID_HOME/platform-tools/adb" ]] || missing+=("platform-tools")

if [[ -n "$NDK_DIR" ]]; then
  say "NDK: using existing $(ndk_version "$NDK_DIR") at $NDK_DIR"
  [[ "$(ndk_version "$NDK_DIR")" == "$NDK_PINNED" ]] ||
    say "note: pinned NDK is $NDK_PINNED; rebuild the Android player after switching NDKs"
fi

if ((${#missing[@]})); then
  if [[ "$MODE" == check ]]; then
    say "missing: ${missing[*]} (run scripts/android/setup-sdk.sh to install)"
    exit 1
  fi
  need_java
  find_sdkmanager || install_cmdline_tools
  accept_licenses
  sdk_install "${missing[@]}"
  [[ -n "$NDK_DIR" ]] || NDK_DIR="$ANDROID_HOME/ndk/$NDK_PINNED"
  ndk_usable "$NDK_DIR" || die "NDK install finished but $NDK_DIR is not usable"
else
  say "SDK OK ($ANDROID_HOME): $PLATFORM, $BUILD_TOOLS, platform-tools"
fi

if [[ "$MODE" == env ]]; then
  printf 'export ANDROID_HOME=%q\nexport ANDROID_NDK=%q\n' "$ANDROID_HOME" "$NDK_DIR"
fi
