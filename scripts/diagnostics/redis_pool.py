#!/usr/bin/env python3
"""Compare the Redis client listing with the service process's sockets on Linux."""

import argparse
import os
from pathlib import Path
import sys


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpp", type=Path, action="append", required=True,
                        help="C++ service executable (repeat to compare builds)")
    parser.add_argument("--generated", type=Path, default=repo / "build/default/python",
                        help="Directory created by make python-protos")
    parser.add_argument("--tls", action="store_true", help="Start a TLS-only Redis")
    parser.add_argument("--requests", type=int, default=24, help="Number of warm-up RPCs")
    parser.add_argument("--workers", type=int, default=12, help="Concurrent warm-up clients")
    parser.add_argument("--keep-logs", action="store_true")
    args = parser.parse_args()
    if not sys.platform.startswith("linux"):
        parser.error("the socket inspection requires Linux /proc")
    if args.requests < 1 or args.workers < 1:
        parser.error("--requests and --workers must be positive")
    binaries = [path.resolve() for path in args.cpp]
    for path in binaries:
        if not path.is_file() or not os.access(path, os.X_OK):
            parser.error(f"invalid service executable: {path}")

    sys.path.insert(0, str(repo / "tests/resilience"))
    import redis_pool_test as pool

    pool.scenarios.load_protos(args.generated.resolve())
    for binary in binaries:
        args.cpp = str(binary)
        with pool.Fixture(args, "diagnostic", tls=args.tls) as fixture:
            fixture.burst(args.requests, "warm-up", workers=args.workers)
            info = dict(line.split(":", 1) for line in fixture.admin("INFO", "server").splitlines()
                        if line and not line.startswith("#"))
            own_id, clients = fixture.admin.client_list()
            states = pool.sockets_to_port(fixture.server.app_process.pid, fixture.port)
            print(f"{binary} using Redis {info['redis_version']}")
            print(f"  CLIENT LIST rows (id, command): {[(row['id'], row['cmd']) for row in clients]}")
            print(f"  Inspection client ID: {own_id}")
            service_ids = fixture.ids_within_pool("after warm-up")
            established = states.count("01")
            print(f"  Service client IDs: {sorted(service_ids)}")
            print(f"  Established service sockets: {established}")
            pool.check(len(service_ids) == established, "Redis client and service socket counts differ")


if __name__ == "__main__":
    main()
