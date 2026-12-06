#!/usr/bin/env python3
# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

"""Check that the CI test manifest pins cyw43-driver to the same revision as the module."""

import sys

import yaml


def projects(path):
    with open(path) as f:
        manifest = yaml.safe_load(f)["manifest"]
    return {p["name"]: p for p in manifest.get("projects", [])}


module = projects("west.yml")
test = projects("test-config/west.yml")

errors = []
for name, project in module.items():
    if name not in test:
        errors.append(f"{name} is missing from test-config/west.yml")
    elif test[name].get("revision") != project.get("revision"):
        errors.append(
            f"{name}: test-config/west.yml has revision {test[name].get('revision')}, "
            f"west.yml has {project.get('revision')}"
        )

for error in errors:
    print(error, file=sys.stderr)
sys.exit(1 if errors else 0)
