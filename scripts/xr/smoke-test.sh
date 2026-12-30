#!/usr/bin/env bash
# Plays a built game in VR for a few frames against Monado's simulated headset
# (no headset, no compositor window) and saves what both eyes saw.
#
#   nix-shell --run 'scripts/xr/smoke-test.sh <game folder> [out.png]'
#
# Fails when the VR session does not come up, the player exits with an error,
# or the Vulkan validation layer reports one (VALIDATE=0 turns that off).
set -euo pipefail

game=${1:?usage: smoke-test.sh <game folder> [out.png]}
out=${2:-/tmp/ilmeee-vr.png}
engine=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
player=${PLAYER:-$engine/build/bin/IlmeeePlayer}
monado=${ILMEEE_MONADO:?run this from the nix-shell, or set ILMEEE_MONADO to the prefix Monado is installed in}

# A private runtime dir: never touches a Monado that is already running.
work=$(mktemp -d)
service=
cleanup() {
  [[ -n $service ]] && kill "$service" 2>/dev/null || true
  rm -rf "$work"
}
trap cleanup EXIT
session_dir=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}

# Monado quits when stdin closes and refuses /dev/null: give it a silent pipe.
mkfifo "$work/stdin"
exec 9<>"$work/stdin"
XDG_RUNTIME_DIR=$work XRT_COMPOSITOR_NULL=1 \
  env "${MONADO_DRIVER:-SIMULATED_ENABLE}=1" \
  "$monado/bin/monado-service" >"$work/service.log" 2>&1 <&9 &
service=$!
for _ in $(seq 100); do
  [[ -e $work/monado_comp_ipc ]] && break
  sleep 0.1
done
[[ -e $work/monado_comp_ipc ]] || { cat "$work/service.log"; echo 'Monado did not start' >&2; exit 1; }

env_args=(XDG_RUNTIME_DIR="$work"
          XR_RUNTIME_JSON="$monado/share/openxr/1/openxr_monado.json")
# The window still belongs to the real desktop session.
[[ -n ${WAYLAND_DISPLAY:-} ]] && env_args+=(WAYLAND_DISPLAY="$session_dir/${WAYLAND_DISPLAY##*/}")
[[ ${VALIDATE:-1} == 1 ]] && env_args+=(VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation)

status=0
env "${env_args[@]}" timeout 60 "$player" --game "$game" --vr \
  --screenshot "$out" --frames "${FRAMES:-30}" >"$work/player.log" 2>&1 || status=$?
grep -vE '^\s|^LOG in' "$work/player.log" | tail -n "${LINES_SHOWN:-25}"
if ((status != 0)); then echo "FAIL: player exit code $status" >&2; exit 1; fi
grep -q 'VR session created' "$work/player.log" || { echo 'FAIL: no VR session' >&2; exit 1; }
errors=$(grep -c 'Validation Error' "$work/player.log" || true)
if ((errors > 0)); then
  cp "$work/player.log" "$out.log"
  echo "FAIL: $errors Vulkan validation error(s), see $out.log" >&2
  exit 1
fi
echo "OK: both eyes in $out"
