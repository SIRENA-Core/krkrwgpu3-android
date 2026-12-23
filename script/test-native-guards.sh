#!/usr/bin/env bash
# Negative rejection self-test for script/check-native.py.
# Usage: bash script/test-native-guards.sh <build-dir> <dist-dir> [extra check-native args...]
# <dist-dir> must be a fresh valid package produced by script/package-native.sh
# (group C / wgpu unless --expect-wgpu off is forwarded).
set -euo pipefail

die() {
  echo "error: $*" >&2
  exit 1
}

if [[ $# -lt 2 ]]; then
  die "usage: $0 <build-dir> <dist-dir> [extra check-native args...]"
fi

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
checker="$script_dir/check-native.py"
[[ -f "$checker" ]] || die "missing $checker"

build=$1
dist=$2
shift 2
extra=("$@")

[[ -d "$build" ]] || die "build directory not found: $build"
[[ -d "$dist" ]] || die "dist directory not found: $dist"
for required in libkrkrwgpu3.so SHA256SUMS runtime.md; do
  [[ -f "$dist/$required" ]] || die "dist is missing $required; run script/package-native.sh first"
done
command -v python3 >/dev/null 2>&1 || die "python3 is required"

# Forward only dist-only-relevant options (--bin, --expect-wgpu) to the
# dist-only positive and negative checks.
dist_args=()
has_bin=0
i=0
while (( i < ${#extra[@]} )); do
  arg=${extra[$i]}
  case "$arg" in
    --bin)
      (( i + 1 < ${#extra[@]} )) || die "--bin requires a value"
      dist_args+=(--bin "${extra[$((i + 1))]}")
      has_bin=1
      i=$((i + 2))
      ;;
    --bin=*)
      dist_args+=("$arg")
      has_bin=1
      i=$((i + 1))
      ;;
    --expect-wgpu)
      (( i + 1 < ${#extra[@]} )) || die "--expect-wgpu requires a value"
      dist_args+=(--expect-wgpu "${extra[$((i + 1))]}")
      i=$((i + 2))
      ;;
    --expect-wgpu=*)
      dist_args+=("$arg")
      i=$((i + 1))
      ;;
    *)
      i=$((i + 1))
      ;;
  esac
done

if [[ -z "${ANDROID_NDK_HOME:-}" && $has_bin -eq 0 ]]; then
  die "ANDROID_NDK_HOME is not set; export it or pass --bin <ndk-llvm-bin>"
fi

sha256_file() {
  local file=$1
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$file" | awk '{ print $1 }'
  elif command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$file" | awk '{ print $1 }'
  else
    die "neither shasum nor sha256sum is available"
  fi
}

write_sums() {
  local dir=$1 digest
  digest=$(sha256_file "$dir/libkrkrwgpu3.so")
  printf '%s  libkrkrwgpu3.so\n' "$digest" > "$dir/SHA256SUMS"
}

positive_full() {
  echo "positive: build + dist check"
  python3 "$checker" --build "$build" --dist "$dist" ${extra[@]+"${extra[@]}"}
}

positive_dist_only() {
  echo "positive: dist-only check"
  python3 "$checker" --dist-only --dist "$dist" ${dist_args[@]+"${dist_args[@]}"}
}

positive_full
positive_dist_only

tmp=$(mktemp -d "${TMPDIR:-/tmp}/native-guards.XXXXXX")
cleanup() {
  rm -rf "$tmp"
}
trap cleanup EXIT

reject_case() {
  local name=$1 target=$2 output status
  set +e
  output=$(python3 "$checker" --dist-only --dist "$target" \
    ${dist_args[@]+"${dist_args[@]}"} 2>&1)
  status=$?
  set -e
  if [[ $status -eq 0 ]]; then
    echo "FAIL: tampered dist '$name' was accepted by check-native.py" >&2
    printf '%s\n' "$output" >&2
    exit 1
  fi
  reason=$(printf '%s\n' "$output" | grep '^FAIL:' | head -n 1 || true)
  if [[ -z "$reason" ]]; then
    reason=$(printf '%s\n' "$output" | tail -n 1)
  fi
  echo "REJECTED $name: $reason"
}

# 1. Extra file next to the whitelisted package entries.
dir="$tmp/extra-file"
cp -R "$dist" "$dir"
printf 'unexpected\n' > "$dir/extra.txt"
reject_case extra-file "$dir"

# 2. Old SDL library mixed into the single-library directory.
dir="$tmp/old-sdl-library"
cp -R "$dist" "$dir"
cp "$dist/libkrkrwgpu3.so" "$dir/libSDL3.so"
reject_case old-sdl-library "$dir"

# 3. Wrong hash in SHA256SUMS while the library stays unchanged.
dir="$tmp/wrong-hash"
cp -R "$dist" "$dir"
python3 - "$dir/SHA256SUMS" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
digest, name = path.read_text(encoding="utf-8").strip().split(None, 1)
digest = ("0" if digest[0] != "0" else "1") + digest[1:]
path.write_text(f"{digest}  {name}\n", encoding="utf-8")
PY
reject_case wrong-hash "$dir"

# 4. Extra checksum entry (for another library name).
dir="$tmp/checksum-extra-entry"
cp -R "$dist" "$dir"
printf '%064d  libSDL3.so\n' 0 >> "$dir/SHA256SUMS"
reject_case checksum-extra-entry "$dir"

# 5. Wrong ABI: non-AArch64 binary with a rewritten matching checksum.
dir="$tmp/wrong-abi"
cp -R "$dist" "$dir"
if [[ -f /bin/true ]]; then
  cp /bin/true "$dir/libkrkrwgpu3.so"
else
  printf 'not an AArch64 ELF\n' > "$dir/libkrkrwgpu3.so"
fi
write_sums "$dir"
reject_case wrong-abi "$dir"

# 6. Missing runtime.md marker line.
dir="$tmp/missing-runtime-marker"
cp -R "$dist" "$dir"
python3 - "$dir/runtime.md" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
lines = path.read_text(encoding="utf-8").splitlines(keepends=True)
kept = [line for line in lines if not line.startswith("Minimum:")]
if len(kept) == len(lines):
    raise SystemExit("Minimum: line not found in runtime.md")
path.write_text("".join(kept), encoding="utf-8")
PY
reject_case missing-runtime-marker "$dir"

# 7. Symlink instead of a regular library file.
dir="$tmp/symlink"
cp -R "$dist" "$dir"
rm -f "$dir/libkrkrwgpu3.so"
ln -s "$(cd "$dist" && pwd)/libkrkrwgpu3.so" "$dir/libkrkrwgpu3.so"
reject_case symlink "$dir"

# 8. Stale EGL/GLES NEEDED entries must be rejected.
dir="$tmp/gl-needed"
cp -R "$dist" "$dir"
ndk_bin=""
for ((i=0; i<${#dist_args[@]}; i++)); do
  arg=${dist_args[$i]}
  if [[ "$arg" == --bin ]]; then
    ndk_bin=${dist_args[$((i + 1))]}
  elif [[ "$arg" == --bin=* ]]; then
    ndk_bin=${arg#--bin=}
  fi
done
compiler=""
for candidate in \
  "${ANDROID_NDK_HOME:-}/toolchains/llvm/prebuilt/"*/bin/aarch64-linux-android28-clang \
  "${ndk_bin:+$ndk_bin/aarch64-linux-android28-clang}"; do
  if [[ -n "$candidate" && -x "$candidate" ]]; then
    compiler=$candidate
    break
  fi
done
if [[ -z "$compiler" ]]; then
  echo "SKIP gl-needed: aarch64-linux-android28-clang not found"
else
  cat > "$tmp/gl_probe.c" <<'C'
#include <EGL/egl.h>
#include <GLES3/gl3.h>
void kr_gl_guard_probe(void) { (void)eglGetDisplay(EGL_DEFAULT_DISPLAY); glClear(0); }
C
  "$compiler" -shared -fPIC -O2 -Wl,-soname,libkrkrwgpu3.so \
    -Wl,--build-id=sha1 -Wl,-z,max-page-size=16384 \
    "$tmp/gl_probe.c" -lEGL -lGLESv3 -o "$dir/libkrkrwgpu3.so"
  write_sums "$dir"
  reject_case gl-needed "$dir"
fi

echo "native package guard checks passed"
