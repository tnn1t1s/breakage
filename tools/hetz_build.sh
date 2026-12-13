# Build job for hetzner-ax41 (runs in a fresh task sandbox; nothing outside it is touched).
# tools/hetz_build_submit.sh fills in BASE_COMMIT, BUNDLE_URL and BUNDLE_SHA above this line.
set -euo pipefail
W=$PWD
t0=$(date +%s); step() { echo "== $(( $(date +%s) - t0 ))s $*"; }

step "uv + Pillow"
curl -fsSL https://github.com/astral-sh/uv/releases/download/0.9.5/uv-x86_64-unknown-linux-gnu.tar.gz | tar -xz -C "$W"
UV="$W/uv-x86_64-unknown-linux-gnu/uv"
"$UV" venv -q "$W/py"
"$UV" pip install -q --python "$W/py/bin/python" pillow
"$W/py/bin/python" -c 'from PIL import features; print("raqm", features.check("raqm"))'

step "JieLi toolchain"
sh -c "$(curl -fsSL https://raw.githubusercontent.com/charlesvestal/fm1-base/${BASE_COMMIT}/tools/get_toolchain.sh)" get_toolchain "$W/jieli" | tail -1

step "AC79 SDK"
SDK_URL=https://github.com/tnn1t1s/fw-AC79_AIoT_SDK.git
SDK_TAG=AC79NN_SDK_V1.2.1_2023-12-13
SDK_COMMIT=d179b4484759423312073f5fbb232501aa491047
SDK_CACHE=/var/tmp/fm1-sdk-cache.git
sdk_from_cache() {
  [ -d "$SDK_CACHE" ] || return 1
  rm -rf "$W/sdk"
  git clone -q --shared --branch "$SDK_TAG" "$SDK_CACHE" "$W/sdk" 2>"$W/sdk_err" \
    && [ "$(git -C "$W/sdk" rev-parse HEAD)" = "$SDK_COMMIT" ]
}
if ! sdk_from_cache; then
  for try in 1 2 3; do
    rm -rf "$SDK_CACHE.new"
    if timeout 600 git -c http.lowSpeedLimit=10000 -c http.lowSpeedTime=30 clone -q --bare --depth 1 --branch "$SDK_TAG" \
         "$SDK_URL" "$SDK_CACHE.new" 2>"$W/sdk_err"; then
      rm -rf "$SDK_CACHE" && mv "$SDK_CACHE.new" "$SDK_CACHE"
      echo "SDK fetched into the host's cache"
      break
    fi
    echo "SDK try $try failed: $(tail -2 "$W/sdk_err" | tr '\n' ' ')"
    [ "$try" = 3 ] && exit 1
  done
  sdk_from_cache || { echo "SDK: the cache's copy is not $SDK_COMMIT"; exit 1; }
fi
echo "SDK $SDK_COMMIT from the host's cache ($SDK_CACHE)"
du -sh "$W/sdk"

step "fm1-base @ $BASE_COMMIT + breakage bundle"
mkdir -p "$W/src"
git clone -q https://github.com/charlesvestal/fm1-base.git "$W/src/base"
git -C "$W/src/base" -c advice.detachedHead=false checkout -q "$BASE_COMMIT"
git -C "$W/src/base" submodule update -q --init --recursive
cd "$W/src"
curl -fsS --max-time 60 "$BUNDLE_URL" -o "$W/bundle.tgz"
[ "$(sha256sum "$W/bundle.tgz" | cut -d' ' -f1)" = "$BUNDLE_SHA" ] || { echo "bundle: hash mismatch"; exit 1; }
tar xzf "$W/bundle.tgz"
for P in tools/base_patches/*.diff; do   # our changes to fm1-base (not ours to push): applied over BASE_COMMIT
  [ -f "$P" ] || continue
  git -C base apply "$W/src/$P" || { echo "base patch $P: does not apply"; exit 1; }
  echo "base patch $P applied"
done

if [ -n "${WEB_ONLY:-}" ]; then   # the browser emulator alone: no firmware, no device checks
  step "emsdk"
  git clone -q --depth 1 https://github.com/emscripten-core/emsdk.git "$W/emsdk"
  "$W/emsdk/emsdk" install 3.1.74 >/dev/null && "$W/emsdk/emsdk" activate 3.1.74 >/dev/null
  set +u; . "$W/emsdk/emsdk_env.sh" >/dev/null 2>&1; set -u
  step "emulator (wasm)"
  "$W/py/bin/python" base/tools/build.py app --web ${RELEASE:+--release "$RELEASE"} 2>&1 | tail -8
  rm -rf app/build/emu/o2
  tar czf "$W/emu.tgz" -C app/build/emu .
  base64 -w0 "$W/emu.tgz" > "$W/emu.tgz.b64"
  echo "EMU $(stat -c %s "$W/emu.tgz") bytes"
  step done
  exit 0
fi
step "build"
JIELI_TOOLCHAIN="$W/jieli/toolchain" AC79_SDK="$W/sdk" "$W/py/bin/python" base/tools/build.py app ${RELEASE:+--release "$RELEASE"} 2>&1 | tail -40

step "RAM: the largest .data/.bss objects"
E=$(ls app/build/*.elf | head -1)
"$W/jieli/toolchain/common/bin/objdump" -t "$E" > "$W/syms.txt" || true
"$W/py/bin/python" - "$W/syms.txt" <<'PYEOF' || true
import re, sys
rows = []
for line in open(sys.argv[1], errors="ignore"):
    m = re.match(r"^([0-9a-f]+)\s.{7}\s(\S+)\s+([0-9a-f]+)\s+(.*)$", line.rstrip())
    if m and m.group(2) in (".bss", ".data", ".pool", ".noinit"):
        rows.append((int(m.group(3), 16), m.group(2), m.group(1), m.group(4).split()[-1]))
secs = {}
for n, sec, *_ in rows:
    secs[sec] = secs.get(sec, 0) + n
print("sections:", secs)
for n, sec, addr, name in sorted(rows, reverse=True)[:45]:
    print(n, sec, addr, name)
PYEOF

if [ -n "${DIS_FN:-}" ]; then
  step "disassembly: $DIS_FN"
  D=$(ls app/build/*.dis | head -1)
  for fn in $DIS_FN; do awk -v f="$fn:" '$0 == f || index($0, "<" f) { on = 1 } on && /^$/ { on = 0; print "" } on' "$D"; done
fi

step "package"
F=$(ls app/build/*.fwsc | head -1)
sha256sum "$F"
base64 -w0 "$F" > "$W/out.fwsc.b64"
echo "OUT $(basename "$F") $(stat -c %s "$F") bytes"

if [ -n "${SITE:-}" ]; then
  step "emsdk"
  git clone -q --depth 1 https://github.com/emscripten-core/emsdk.git "$W/emsdk"
  "$W/emsdk/emsdk" install 3.1.74 >/dev/null && "$W/emsdk/emsdk" activate 3.1.74 >/dev/null
  set +u; . "$W/emsdk/emsdk_env.sh" >/dev/null 2>&1; set -u; which emcc
  step "emulator (wasm)"
  "$W/py/bin/python" base/tools/build.py app --web ${RELEASE:+--release "$RELEASE"} 2>&1 | tail -8
  step "site"
  N=$(sed -n 's/^name *= *"\([^"]*\)".*/\1/p' app/fm1.toml | tr 'A-Z' 'a-z')
  "$W/py/bin/python" base/tools/make_site.py app "app/build/$N-$RELEASE.fwsc" "$RELEASE" "$W/site" 2>&1 | tail -4
  tar czf "$W/site.tgz" -C "$W/site" .
  base64 -w0 "$W/site.tgz" > "$W/site.tgz.b64"
  echo "SITE $(stat -c %s "$W/site.tgz") bytes"
fi
step done
