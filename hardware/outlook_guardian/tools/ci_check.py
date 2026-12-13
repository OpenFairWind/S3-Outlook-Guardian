#!/usr/bin/env python3
"""Run ERC and DRC on the committed board design and fail on real problems.

Unlike check.sh and drc.sh, this neither regenerates the schematic nor
assumes a macOS KiCad install, so it runs in CI (kicad/kicad container):

    python3 tools/ci_check.py            # uses kicad-cli from PATH
    KICAD_CLI=/path/to/kicad-cli python3 tools/ci_check.py

The check fails on any violation of error severity, any unconnected item and
any difference between the schematic and the board. Warnings are listed but
do not fail it: the library-link warnings only say that KiCad's global
libraries are not installed, and the remaining ones are reviewed by hand.
"""

import collections
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
BUILD = os.path.join(PROJECT, "build")
CLI = os.environ.get("KICAD_CLI", "kicad-cli")
# Warnings caused by the missing global libraries, not by the design.
LIBRARY_WARNINGS = {"lib_symbol_issues", "footprint_link_issues",
                    "lib_footprint_issues"}


def run(*args):
    result = subprocess.run([CLI, *args], cwd=PROJECT, capture_output=True,
                            text=True)
    if result.returncode != 0:
        sys.stdout.write(result.stdout)
        sys.stderr.write(result.stderr)
        sys.exit("kicad-cli %s failed with status %d"
                 % (" ".join(args[:2]), result.returncode))


def summarize(name, violations):
    errors = [v for v in violations if v["severity"] == "error"]
    warnings = [v for v in violations if v["severity"] != "error"
                and v["type"] not in LIBRARY_WARNINGS]
    counts = collections.Counter((v["severity"], v["type"])
                                 for v in violations)
    print("%s: %s" % (name, dict(counts) or "no violations"))
    for v in errors + warnings:
        print("  %s %s: %s | %s" % (
            v["severity"], v["type"], v["description"],
            "; ".join(i["description"] for i in v.get("items", []))))
    return len(errors)


def main():
    os.makedirs(BUILD, exist_ok=True)
    erc_path = os.path.join(BUILD, "erc.json")
    drc_path = os.path.join(BUILD, "drc.json")
    run("sch", "erc", "--severity-all", "--format", "json", "-o", erc_path,
        "outlook_guardian.kicad_sch")
    run("pcb", "drc", "--severity-all", "--schematic-parity", "--format",
        "json", "-o", drc_path, "outlook_guardian.kicad_pcb")

    with open(erc_path) as f:
        erc = json.load(f)
    with open(drc_path) as f:
        drc = json.load(f)

    failures = summarize("ERC", [v for sheet in erc["sheets"]
                                 for v in sheet["violations"]])
    failures += summarize("DRC", drc.get("violations", []))
    unconnected = drc.get("unconnected_items", [])
    parity = drc.get("schematic_parity", [])
    print("Unconnected items: %d, schematic parity issues: %d"
          % (len(unconnected), len(parity)))
    for item in (unconnected + parity)[:20]:
        print("  %s | %s" % (item["description"], "; ".join(
            i["description"] for i in item.get("items", []))))
    failures += len(unconnected) + len(parity)

    if failures:
        sys.exit("Board check failed: %d problem(s)" % failures)
    print("Board check passed")


if __name__ == "__main__":
    main()
