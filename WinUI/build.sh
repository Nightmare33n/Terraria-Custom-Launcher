#!/bin/bash
# Compila (prioridad baja) y opcionalmente corre --selftest <filtro>
cd "$(dirname "$0")"
rm -f build.log
powershell -NoProfile -ExecutionPolicy Bypass -File build-lowprio.ps1
if grep -q -E "error [A-Z]+[0-9]+" build.log || ! grep -q -- "->" build.log; then grep -E "error [A-Z]+[0-9]+" build.log | sed 's/\[C:.*vcxproj\]//' | sort -u | head -20; echo "BUILD FAILED"; exit 2; fi
grep -E "warning C[0-9]+" build.log | sed 's/\[C:.*vcxproj\]//' | sort -u | head -10
echo "BUILD OK"
if [ -n "$1" ]; then
  out="$(pwd)/selftest-$1.txt"
  powershell -NoProfile -ExecutionPolicy Bypass -File test-lowprio.ps1 -Filter "$1" -Out "$(cygpath -w "$out")"; rc=$?
  cat "$out"; echo "exit=$rc"; exit $rc
fi
