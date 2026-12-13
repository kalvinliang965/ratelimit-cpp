#!/usr/bin/env python3
"""Run the shared parity suite from the standalone command line."""

import argparse
from pathlib import Path

from common.support import encoded
from parity_suite import scenarios
from parity_suite.runner import Runner


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpp", required=True, type=Path, help="Path to the standalone C++ binary")
    parser.add_argument("--go", type=Path, help="Optional Go reference binary for differential tests")
    parser.add_argument("--generated", type=Path, default=Path("build/default/python"),
                        help="Generated Python protobuf directory")
    parser.add_argument("--filter", default="", help="Run cases whose name contains this string")
    parser.add_argument("--keep-logs", action="store_true")
    args = parser.parse_args()
    args.cpp = str(args.cpp.resolve())
    if args.go:
        args.go = str(args.go.resolve())
    scenarios.load_protos(args.generated.resolve())

    runner = Runner(args, comparison_key=encoded)
    for case in scenarios.scenarios():
        if args.filter in case[0]:
            runner.run_scenario(case)
    if args.filter in "concurrent_atomic_counters":
        runner.concurrency()
    if args.filter in "valid_and_invalid_config_reload":
        runner.reload()
    if args.filter in "malformed_grpc_payloads":
        runner.malformed_grpc()
    if not runner.passed:
        parser.error("No scenarios matched --filter")
    mode = "C++/Go differential" if args.go else "C++ smoke"
    print("%s: %d scenarios, %d request comparisons passed" %
          (mode, runner.passed, runner.comparisons))


if __name__ == "__main__":
    main()
