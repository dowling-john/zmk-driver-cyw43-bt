#!/bin/sh
# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

# Fail if a tracked source file has no SPDX-License-Identifier line.

missing=$(git ls-files '*.c' '*.h' '*.dts' '*.dtsi' '*.overlay' '*.keymap' \
    'CMakeLists.txt' 'Kconfig*' '*.py' '*.sh' | while read -r f; do
    head -n 10 "$f" | grep -q 'SPDX-License-Identifier:' || echo "$f"
done)

if [ -n "$missing" ]; then
    echo "Missing SPDX-License-Identifier:" >&2
    echo "$missing" >&2
    exit 1
fi
