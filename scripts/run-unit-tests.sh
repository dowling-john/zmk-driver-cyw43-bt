#!/bin/bash
# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

# Build and run every test under tests/ on native_sim. Run it from the top of a
# west workspace that has Zephyr, such as one made from test-config/west.yml.
# The same tests also run under twister, which needs more Python packages than
# ZMK's build container has.

set -u

module=$(cd "$(dirname "$0")/.." && pwd)
build_root=${BUILD_ROOT:-build/unit-tests}
failed=()

for test in $(find "$module/tests" -name testcase.yaml -exec dirname {} \; | sort); do
    name=${test#"$module/tests/"}
    build=$build_root/$name
    mkdir -p "$build"

    # The first integration platform from testcase.yaml, as twister would pick
    board=$(python3 -c 'import sys, yaml
for t in yaml.safe_load(open(sys.argv[1]))["tests"].values():
    print(t["integration_platforms"][0]); break' "$test/testcase.yaml")

    echo "=== $name ($board)"
    if ! west build -p -b $board -d "$build" "$test" >"$build/build.log" 2>&1; then
        tail -n 40 "$build/build.log"
        failed+=("$name (build)")
        continue
    fi

    # In the build directory, which is where the flash simulator keeps flash.bin
    (cd "$build" && timeout 120 ./zephyr/zephyr.exe >run.log 2>&1)
    status=$?
    grep -E '^SUITE (PASS|FAIL)| - FAIL - ' "$build/run.log"
    if [ $status -ne 0 ] || ! grep -q 'PROJECT EXECUTION SUCCESSFUL' "$build/run.log"; then
        grep -B 5 -A 10 'Assertion failed' "$build/run.log" | head -n 60
        failed+=("$name")
    fi
done

if [ ${#failed[@]} -gt 0 ]; then
    printf 'FAILED: %s\n' "${failed[@]}"
    exit 1
fi
echo "All tests passed"
