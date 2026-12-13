"""Run parity scenarios with a separate Redis and server for each policy.

Pass --go to compare responses, application errors, and final Redis state.
The malformed-wire case requires INTERNAL and logs error-detail differences.

    uv run --locked pytest tests/parity/test_parity.py --go=build/default/ratelimit-go -k metadata
"""

import pytest

from parity_suite.runner import Runner
from typing import List
from copy import copy


@pytest.fixture(scope="session")
def parity_runners(options, report_comparisons) -> List[Runner]:
    runners: List[Runner] = []

    if options.cpp:
        if options.go:
            go_options = copy(options)
            runners.append(report_comparisons("parity (C++/Go)", Runner(go_options)))

        cpp_options = copy(options)
        cpp_options.go = None
        # cpp only == our predefined behavior
        runners.append(report_comparisons("parity (C++ only)", Runner(cpp_options)))

    assert runners, "No parity runners configured"

    return runners


def test_scenario(parity_runners, parity_case):
    for runner in parity_runners:
        runner.run_scenario(parity_case)


def test_concurrent_atomic_counters(parity_runners):
    for runner in parity_runners:
        runner.concurrency()


def test_valid_and_invalid_config_reload(parity_runners):
    for runner in parity_runners:
        runner.reload()


def test_malformed_grpc_payloads(parity_runners):
    for runner in parity_runners:
        runner.malformed_grpc()
