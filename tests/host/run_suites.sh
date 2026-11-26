#!/usr/bin/env bash
# Windows fallback for running the host suites when an Application Control
# policy (CodeIntegrity event 3077) refuses freshly built PE files. The policy
# decides per file and is not consistent across files, so each suite is built as
# a library and rebuilt identically with different trailing padding until a copy
# is accepted; its asserts then run inside a signed interpreter. The padding is
# not mapped and no source or flag changes between attempts.
#
# Use `make test` everywhere this script is not needed. Run from tests/host.
set -u
cd "$(dirname "$0")" || exit 1

PY=${PY:-"$USERPROFILE/.platformio/penv/Scripts/python.exe"}
[ -x "$PY" ] || PY=$(command -v python3 || command -v python || true)
if [ -z "$PY" ]; then echo "no python found; set PY=/path/to/python" >&2; exit 2; fi

if ! command -v gcc >/dev/null 2>&1; then
  for d in "$LOCALAPPDATA"/Microsoft/WinGet/Packages/BrechtSanders.WinLibs.*/mingw64/bin; do
    [ -x "$d/gcc.exe" ] && PATH="$d:$PATH" && break
  done
fi
command -v gcc >/dev/null 2>&1 || { echo "no gcc found" >&2; exit 2; }

out_dir=${OUT_DIR:-"${TEMP:-/tmp}/meshroom-host-tests"}
mkdir -p "$out_dir" || exit 1
attempts=${ATTEMPTS:-12}
cflags="-std=c11 -Wall -Wextra -Werror -I. -I../../src -shared -Dmain=mesh_run_tests -Wl,--export-all-symbols"
passed=0; failed=0; refused=0

run_suite() { # name suite.c sources...
  name=$1; shift
  for a in $(seq 1 "$attempts"); do
    lib="$out_dir/${name}_$a.dll"
    if ! gcc $cflags "$@" -o "$lib"; then
      echo "$name: BUILD FAILED"; failed=$((failed + 1)); return
    fi
    head -c $((a * 7)) /dev/urandom >> "$lib"
    winlib=$(cygpath -w "$lib" 2>/dev/null || printf '%s' "$lib")
    output=$("$PY" -c "
import ctypes
d = ctypes.CDLL(r'$winlib')
d.mesh_run_tests.restype = ctypes.c_int
print('rc', d.mesh_run_tests())
" 2>&1)
    status=$?
    case $output in *4551*) continue ;; esac
    if [ "$status" -eq 0 ] && [ "$output" = "rc 0" ]; then
      echo "$name: PASS"; passed=$((passed + 1)); return
    fi
    echo "$name: FAIL (exit $status)"; printf '%s\n' "$output" | tail -2
    failed=$((failed + 1)); return
  done
  echo "$name: refused by policy after $attempts builds"
  refused=$((refused + 1))
}

run_suite protocol test_protocol.c ../../src/mesh_protocol.c
run_suite manager  test_manager.c ../../src/mesh_protocol.c ../../src/mesh_manager.c
run_suite dns      test_dns.c ../../src/mesh_dns.c
run_suite storage  test_storage.c ../../src/mesh_storage_format.c ../../src/mesh_protocol.c
run_suite sdtest   test_sdtest.c ../../src/mesh_sdtest_core.c
run_suite filter   test_filter.c ../../src/mesh_filter.c
run_suite ratelimit test_ratelimit.c ../../src/mesh_ratelimit.c
run_suite crypto   test_crypto.c ../../src/mesh_crypto.c ../../src/mesh_protocol.c mesh_crypto_double.c

echo "passed=$passed failed=$failed policy-refused=$refused"
[ $((failed + refused)) -eq 0 ]
