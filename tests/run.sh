#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
fail=0
# CXX and CXXFLAGS choose the compiler and add flags, in both lanes
# Test binaries go in this worktree's gitignored build/ dir, not a fixed
# /tmp path, so parallel runs from different worktrees don't clobber each other
out_dir="../build/tests"
mkdir -p "$out_dir"
for d in shared mf20 loooop onbetap vespid lucarne shapes tune descartes; do
  [ -d "$d" ] || continue
  for t in "$d"/test_*.cpp; do
    [ -e "$t" ] || continue
    out="$out_dir/$(basename "$t" .cpp)"
    echo "== building $t =="
    # Some tests need non-header-only .cpp sources from src/ linked in
    # alongside the test file (e.g. LoopEngine.cpp). If a sibling
    # "<test>.cpp.extra" file exists, each line in it is an extra source
    # path (relative to this tests/ dir) appended to the g++ invocation.
    extra=()
    extra_file="$t.extra"
    if [ -f "$extra_file" ]; then
      while IFS= read -r line; do
        [ -n "$line" ] && extra+=("$line")
      done < "$extra_file"
    fi
    "${CXX:-g++}" ${CXXFLAGS:-} -std=c++20 -O2 -I../src -I../src/loooop -I../src/mf20 -I../src/beads -I../src/beads/vendor \
        -DTEST -Dstmlib=robotboy_stmlib -o "$out" "$t" "${extra[@]+"${extra[@]}"}" && "$out" || fail=1
  done
done

echo "== python guard tests =="
python3 -m unittest discover -s . -p 'test_*.py' -v || fail=1

echo "== Beads engine (Catch2) =="
./beads_engine/run.sh || fail=1

exit $fail
