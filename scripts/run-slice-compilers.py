#!/usr/bin/env python3
# Copyright (c) ZeroC, Inc.

"""
Runs every Slice compiler on every Slice file in the repository, once for each of its modes.

The C++ code coverage scripts run it so that the report covers each Slice compiler on every input the repository has,
and not only on the inputs and options of its own language mapping's build. Many inputs are meant to fail, such as the
Slice error detection tests, so the script accepts the compilers' failure exit status and fails only when a compiler
crashes.

usage: run-slice-compilers.py BINDIR
"""

import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

# The options of each run on every Slice file, by compiler. Each mode gets its own run.
FILE_RUNS = {
    "slice2cpp": [
        [],
        # The parser's trace output, which is the same for every compiler.
        ["--debug"],
        [
            "--header-ext=hpp",
            "--source-ext=cxx",
            "--add-header=pch.h,PCH_H",
            "--include-dir=include",
            "--dll-export=EXPORT",
        ],
        ["--depend"],
        ["--depend-xml"],
    ],
    "slice2cs": [
        [],
        # slice2cs generates the same code for IceRPC 0.6 and 0.7.
        ["--icerpc=0.6"],
        ["--icerpc=0.8"],
        ["--enable-analysis"],
        ["--depend"],
        ["--depend-xml"],
    ],
    "slice2java": [
        [],
        ["--list-generated"],
        ["--depend-xml"],
    ],
    "slice2js": [
        [],
        ["--typescript"],
        ["--stdout"],
        ["--depend"],
        ["--depend-xml"],
        ["--depend-json"],
    ],
    "slice2matlab": [
        [],
        ["--all"],
        ["--list-generated"],
        ["--depend-xml"],
    ],
    "slice2php": [
        [],
        ["--all"],
        ["--depend"],
        ["--depend-xml"],
    ],
    "slice2py": [
        [],
        ["--build=modules"],
        ["--build=index"],
        ["--list-generated=all"],
        ["--depend"],
        ["--depend-xml"],
    ],
    "slice2rb": [
        [],
        ["--all"],
        ["--depend"],
        ["--depend-xml"],
    ],
    "slice2swift": [
        [],
        ["--depend"],
        ["--depend-xml"],
    ],
}

# The options of each run without a Slice file, for every compiler.
COMMAND_LINE_RUNS = [
    [],
    ["--help"],
    ["--version"],
    ["--validate"],
    ["--validate", "--unknown-option"],
]


def run(command: list[str]) -> int:
    # Each run writes to its own directory, so runs on files with the same name don't overwrite each other.
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as output_dir:
        return subprocess.run(
            command + ["--output-dir", output_dir],
            cwd=output_dir,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        ).returncode


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit("usage: run-slice-compilers.py BINDIR")
    bin_dir = os.path.abspath(sys.argv[1])
    root_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    slice_dir = os.path.join(root_dir, "slice")

    slice_files = subprocess.run(
        ["git", "ls-files", "-z", "--", "*.ice"], cwd=root_dir, check=True, capture_output=True, text=True
    ).stdout.split("\0")[:-1]

    commands = []
    for compiler, runs in FILE_RUNS.items():
        executable = os.path.join(bin_dir, compiler)
        for options in COMMAND_LINE_RUNS:
            commands.append([executable] + options)
        for slice_file in slice_files:
            path = os.path.join(root_dir, slice_file)
            includes = ["-I" + slice_dir, "-I" + os.path.dirname(path)]
            for options in runs:
                commands.append([executable] + options + includes + [path])

    print(f"Running the Slice compilers {len(commands)} times on {len(slice_files)} Slice files...", flush=True)
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as executor:
        # Iterating the results re-raises the exception of a run that couldn't start, such as a missing compiler.
        exit_statuses = list(executor.map(run, commands))

    # The compilers exit with 0 or 1, so any other exit status is a crash.
    crashes = [(command, status) for command, status in zip(commands, exit_statuses) if status not in (0, 1)]
    for command, status in crashes:
        print(f"exit status {status}: {subprocess.list2cmdline(command)}")
    if crashes:
        sys.exit(f"{len(crashes)} Slice compiler runs crashed")


if __name__ == "__main__":
    main()
