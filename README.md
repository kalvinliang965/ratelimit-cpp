# C++ Envoy Rate Limit Service

This is a standalone C++17 implementation of the upstream `ratelimit` Go
service. It keeps the Envoy v3 RateLimitService gRPC wire API, the policy YAML
format, Redis key layout, counter updates, and environment-variable interface.
It can replace the `ratelimit` container in `ratelimit-lab` by changing only the
image or executable.

## Build and run

On a Debian/Ubuntu host with C++ development packages installed:

```sh
sudo apt-get install build-essential pkg-config protobuf-compiler protobuf-compiler-grpc \
  libboost-system-dev libgrpc++-dev libprotobuf-dev libyaml-cpp-dev libssl-dev nlohmann-json3-dev
make -j"$(nproc)"
```

The default build writes binaries, generated files and test outputs to
`build/default/`. The sanitizer targets use separate directories,
`build/asan/` for `make asan` and `build/tsan/` for `make tsan`.

Use `make BUILD=build/custom test` to select another output directory.
The sanitizer targets have independent `ASAN_BUILD` and `TSAN_BUILD`
overrides. `make clean` removes only the selected `BUILD` directory.

If system package installation is unavailable, `make deps` downloads the gRPC
and Redis development packages into `.deps/` without root access. It does not
modify the host. The host still needs the standard compiler, Protobuf,
yaml-cpp, OpenSSL, and package downloader.

The service accepts the same normal runtime layout as Go:

```sh
RUNTIME_ROOT=$PWD/../ratelimit-lab/messaging \
RUNTIME_SUBDIRECTORY=. \
RUNTIME_APPDIRECTORY=. \
RUNTIME_WATCH_ROOT=false \
REDIS_SOCKET_TYPE=tcp REDIS_URL=127.0.0.1:6379 \
./build/default/ratelimit-cpp
```

For the existing lab compose files, mount the policy at
`/data/ratelimit/config/policy.yaml` and use:

```text
CONFIG_TYPE=FILE
RUNTIME_ROOT=/data
RUNTIME_SUBDIRECTORY=ratelimit
RUNTIME_APPDIRECTORY=config
RUNTIME_WATCH_ROOT=false
GRPC_PORT=8081
```

The standalone executable registers the generated, typed Envoy v3
`GrpcService` and the gRPC health service. gRPC deserializes requests before
the handler calls the shared rate-limit implementation. The server listens on
TCP port `8081` by default and supports `GRPC_UDS` and TLS/mTLS.

```text
/envoy.service.ratelimit.v3.RateLimitService/ShouldRateLimit
```

The runtime loads policies through `CONFIG_TYPE=FILE`. ADS SotW startup and
the HTTP and debug listeners are pending in this entry point.

## Compatibility coverage

The implementation supports file-policy reloads, hierarchical descriptors,
exact/default/middle/trailing wildcards, `share_threshold`, descriptor
overrides, unlimited/shadow/quota modes, named replacements, metadata,
response/request/per-unit headers, all rate units and opt-in calendar months,
hits addends and negative refunds.

Redis supports TCP and Unix sockets, Redis URLs/ACL credentials, TLS,
Sentinel discovery, Cluster MOVED/ASK redirection, separate per-second Redis,
pooling, pipelining, timeouts, local over-limit cache, jitter, and
`STOP_CACHE_KEY_INCREMENT_WHEN_OVERLIMIT`. Memcached is also supported with
the Go-compatible asynchronous-update semantics.

## Wire codec

The rate-limit wire codec can be built and tested without starting Redis or
gRPC. Run `make test-conversion`. See [the wire codec guide](docs/ratelimit_wire.md)
for the JSON fixtures, output files, and standalone library.

## Verify

The Python test environment is pinned in `pyproject.toml` and `uv.lock`. The
Makefile uses [uv](https://docs.astral.sh/uv/) when available and falls back to
`python3` with `grpcio`, `protobuf`, and `pytest` installed. Set `PYTHON=...`
to choose the interpreter. On Debian/Ubuntu, install `libgtest-dev` for the
GoogleTests, `redis-server` for the local suites, and `openssl` for TLS fixtures.
The Redis pool tests use Linux `/proc`. Docker and Docker Compose are needed for
the container suites.

The Go reference is pinned as a submodule at `third_party/ratelimit`. Clone with
`--recurse-submodules`, or run `git submodule update --init --recursive` in an
existing checkout to get the pinned revision. The Go toolchain requirement is
listed in `third_party/ratelimit/go.mod`.

```sh
uv sync --locked          # once: create .venv from uv.lock
make test                 # config, C++ smoke scenarios and conversion GoogleTests
make test-conversion      # JSON, protobuf, xRPC, fast path, and packet codec
make test-grpc-conversion # protobuf request and response conversions only
make test-grpc-service    # typed service GoogleTest with a temporary Redis container
make test-parity          # build the Go reference and run pytest parity
make test-redis-pool      # Redis connection reuse, capacity, and recovery
make test-load            # C++/Go concurrency and restart suite
make test-all             # local C++ and pytest suites
make docker-test          # independent containerized client and C++/Go parity
make test-parity PYTEST_ARGS='-k malformed -s'  # show runtime error details
```

`test-grpc-service` uses `TEST_REDIS_IMAGE=redis:7-alpine` and
`TEST_REDIS_PORT=16379` by default. Both are configurable Make variables.

`make help` lists the individual suites (`test-load`, `test-integration`,
`test-go-reference-vectors`, `test-redis-pool`, `test-dpo-client`), the
Docker-based `test-backend-modes`, and the sanitizer builds.

Tests are grouped by what they exercise: `tests/parity/` (C++/Go scenario
parity and the comparator), `tests/integration/` (black-box integration, Go
reference vectors, Redis Cluster/Sentinel), `tests/resilience/` (load,
restarts, Redis connection pool), `tests/dpo/` (DPO socket client),
`tests/conversion/` (C++ conversion GoogleTests), and `tests/cpp/` (config).
The typed service test lives in `tests/grpc_service_test.cc`. Shared code lives in
`tests/parity_suite/`, `tests/common/` and `tests/conftest.py`; data files in
`tests/fixtures/`.

The suites are pytest modules (`tests/*/test_*.py`, one test per scenario), and
`--generated` points at the protobuf modules `make python-protos` writes to
`build/default/python`; they are not Python dependencies. pytest can be run directly
after building. For a custom build, pass the corresponding `--cpp`, `--generated`,
`--go` and `--dpo-client` paths as needed. Make passes the paths automatically.

```sh
uv run --locked pytest -v                                    # C++ only
uv run --locked pytest --go=build/default/ratelimit-go -v            # plus C++/Go parity and integration
uv run --locked pytest tests/parity/test_parity.py --go=build/default/ratelimit-go -k metadata -v
uv run --locked pytest --go=build/default/ratelimit-go --docker-backends -k backend_mode   # Cluster/Sentinel
```

Write these options as `--option=value` (for example
`--dpo-root=../smartnic-generic-rpc`): pytest reads command-line paths before
it loads the options from `tests/conftest.py`, so a separate value outside the
repository would be taken as a test path.

The pytest comparator handles Go protobuf's variable whitespace in text-form
`dynamic_metadata` descriptor limits and after `proto:` in error details.
Both pytest and Docker require `INTERNAL` for malformed protobuf requests and
log differences in runtime-generated error details. Docker still compares
metadata exactly. The valid request with an unknown field still uses an exact
response byte comparison.

To inspect the Redis pool on one or more service builds, repeat `--cpp` with
each executable. Add `--tls` to use a TLS-only Redis fixture.

```sh
make all python-protos
uv run --locked python scripts/diagnostics/redis_pool.py --cpp=build/default/ratelimit-cpp
```

The checked-in `proto/reference.pb` pins the exact API descriptors imported by
the Go reference. `scripts/vendor_protos.py` creates the C++ schemas from that
descriptor set. It is a maintenance operation, not part of the normal build.
