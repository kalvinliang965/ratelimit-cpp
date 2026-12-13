CXX ?= c++

AR ?= ar
PROTOC ?= /usr/bin/protoc
# Python: uv's locked environment (pyproject.toml, uv.lock) when uv is
# installed, otherwise python3 with grpcio, protobuf and pytest installed.
ifneq ($(shell command -v uv 2>/dev/null),)
PYTHON ?= uv run --locked python
else
PYTHON ?= python3
endif
BUILD ?= build/default
PREFIX ?= /usr/local

GO_BUILD_CACHE ?= $(CURDIR)/.cache/go-build
GO_MODULE_CACHE ?= $(CURDIR)/.cache/go-mod

LOCAL_DEPS := $(CURDIR)/.deps/usr
LOCAL_CPPFLAGS :=
LOCAL_LDFLAGS :=

ifneq ($(wildcard $(LOCAL_DEPS)/include/grpcpp/grpcpp.h),)
  GRPC_CPP_PLUGIN ?= $(LOCAL_DEPS)/bin/grpc_cpp_plugin
  LOCAL_CPPFLAGS += -I$(LOCAL_DEPS)/include
  LOCAL_LDFLAGS += -L$(LOCAL_DEPS)/lib/x86_64-linux-gnu -Wl,-rpath,$(LOCAL_DEPS)/lib/x86_64-linux-gnu
else
  GRPC_CPP_PLUGIN ?= $(shell command -v grpc_cpp_plugin)
endif

CPPFLAGS += $(LOCAL_CPPFLAGS) -Iinclude -I$(BUILD)/generated
LDFLAGS += $(LOCAL_LDFLAGS)

CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -pthread -Wall -Wextra
DEPFLAGS := -MMD -MP

# Debian's gRPC package deliberately does not expose all of its Abseil
# dependencies through libgrpc++.  Prefer its pkg-config closure when it is
# present; retain the compact fallback used by the vendored local packages.
GRPC_LDLIBS := $(shell pkg-config --libs grpc++ 2>/dev/null)
ifeq ($(strip $(GRPC_LDLIBS)),)
  GRPC_LDLIBS := -lgrpc++ -lgrpc -lgpr
endif

LDLIBS += $(GRPC_LDLIBS) -lprotobuf -lyaml-cpp -lssl -lcrypto -lresolv -lpthread

PROTO_FILES := $(shell find proto -name '*.proto' | sort)
PROTO_NAMES := $(patsubst proto/%,%,$(PROTO_FILES))
PROTO_CC := $(addprefix $(BUILD)/generated/,$(PROTO_NAMES:.proto=.pb.cc))

GRPC_NAMES := envoy/service/ratelimit/v3/rls envoy/service/discovery/v3/ads grpc/health/v1/health
GRPC_CC := $(addprefix $(BUILD)/generated/,$(addsuffix .grpc.pb.cc,$(GRPC_NAMES)))

PROTO_OBJS := $(PROTO_CC:.cc=.o) $(GRPC_CC:.cc=.o)

SOURCES := $(wildcard src/*.cc src/backend/*.cc)
OBJECTS := $(patsubst src/%.cc,$(BUILD)/obj/%.o,$(SOURCES))

SERVICE_OBJECTS := $(filter-out $(BUILD)/obj/main.o,$(OBJECTS))

ASAN_BUILD ?= build/asan
TSAN_BUILD ?= build/tsan

ASAN_CXXFLAGS := -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined
ASAN_LDFLAGS := $(LOCAL_LDFLAGS) -fsanitize=address,undefined
TSAN_CXXFLAGS := -O1 -g -fno-omit-frame-pointer -fsanitize=thread
TSAN_LDFLAGS := $(LOCAL_LDFLAGS) -fsanitize=thread

# Gtest variables
GTEST_CPPFLAGS ?= $(shell pkg-config --cflags gtest_main 2>/dev/null)
GTEST_LDLIBS ?= $(shell pkg-config --libs gtest_main)

CONVERSION_OBJ := $(BUILD)/obj/tests/conversion
GRPC_CONVERSION_TEST_OBJS := $(CONVERSION_OBJ)/grpc_conversion_test.o \
	$(CONVERSION_OBJ)/response_conversion_test.o
GTEST_SOURCES := $(wildcard tests/conversion/*_test.cc) tests/grpc_service_test.cc
GTEST_OBJECTS := $(patsubst tests/%.cc,$(BUILD)/obj/tests/%.o,$(GTEST_SOURCES))

TEST_REDIS_PORT ?= 16379
TEST_REDIS_IMAGE ?= redis:7-alpine

DEPS := $(OBJECTS:.o=.d) \
	$(PROTO_OBJS:.o=.d) \
	$(GTEST_OBJECTS:.o=.d)


.PHONY: all clean run test test-all test-unit test-smoke test-conversion test-packet-codec dpo-client test-dpo-client test-redis-pool test-parity test-go-reference-vectors test-integration test-load test-backend-modes backend-client-image asan test-asan tsan test-tsan python-protos install help check-deps deps docker-build docker-test test-grpc-conversion test-grpc-service

all: $(BUILD)/ratelimit-cpp

help:
	@echo 'make [-j4]           Build the standalone C++ service in $(BUILD)'

	@echo 'make test            Config, C++ smoke scenarios and conversion GoogleTests'
	@echo 'make test-all        Local C++ and pytest suites (Go required)'
	@echo 'make test-conversion JSON, protobuf, xRPC, fast-path and packet codec GoogleTests'
	@echo 'make test-packet-codec Run packet codec GoogleTests only'
	@echo 'make test-grpc-conversion Run protobuf conversion GoogleTests'
	@echo 'make test-grpc-service Run the typed gRPC service GoogleTest with Docker Redis'
	@echo 'make test-parity     Compare C++ and the pinned Go reference on every parity scenario'
	@echo 'make test-load       Multi-client concurrency, restart and Redis recovery (C++/Go)'
	@echo 'make test-integration Black-box Redis/gRPC/restart/failure checks (C++/Go)'
	@echo 'make test-go-reference-vectors Unmodified Go test fixtures through real C++/Go services'
	@echo 'make test-redis-pool C++ Redis pool tests for idle connections Redis closed (Linux, openssl)'
	@echo 'make dpo-client      Build the DPO UDP socket client ($(BUILD)/ratelimit-client-socket)'
	@echo 'make test-dpo-client Packet codec test plus captured-packet checks against a mock UDP peer'
	@echo 'make test-backend-modes Redis Cluster/Sentinel C++/Go parity (starts Docker containers)'
	@echo 'make asan            Build with ASan/UBSan in $(ASAN_BUILD)'
	@echo 'make tsan            Build with TSan in $(TSAN_BUILD)'
	@echo 'make test-asan       ASan/UBSan build, then the C++ load suite'
	@echo 'make test-tsan       TSan build, then the C++ load suite (if the runtime supports it)'
	@echo 'make run             Run using environment configuration'
	@echo 'make install         Install binary under PREFIX (default /usr/local)'
	@echo 'make deps            Download unprivileged Ubuntu build dependencies into .deps/'
	@echo 'make docker-build    Build the C++ runtime and external gRPC client images cleanly'
	@echo 'make docker-test     Run the Docker Redis/gRPC/restart/Go-parity validation'
	@echo 'make clean           Remove the selected build directory ($(BUILD))'
	@echo ''
	@echo 'Override output directories with BUILD, ASAN_BUILD and TSAN_BUILD.'
	@echo 'Python suites use uv (uv.lock) if installed, else python3; PYTHON=... overrides.'
	@echo 'Pass pytest options with PYTEST_ARGS, e.g. make test-parity PYTEST_ARGS="-k metadata -v"'

check-deps:
	@command -v $(CXX) >/dev/null
	@test -x '$(PROTOC)' || { echo 'Install protobuf-compiler or set PROTOC'; exit 1; }
	@test -x '$(GRPC_CPP_PLUGIN)' || { echo 'Install protobuf-compiler-grpc or set GRPC_CPP_PLUGIN'; exit 1; }

deps:
	@mkdir -p .deps/packages .deps
	cd .deps/packages && apt-get download libgrpc++-dev libgrpc-dev libgrpc++1 libgrpc10 protobuf-compiler-grpc libhiredis-dev libhiredis0.14 libabsl-dev libre2-dev libc-ares-dev
	@for package in .deps/packages/*.deb; do dpkg-deb -x "$$package" .deps; done


##################### handle grpc dependency #############

# Python message generation needs the descriptor set but no C++ gRPC plugin.
$(BUILD)/api.pb: $(PROTO_FILES)
	@mkdir -p $(@D)
	$(PROTOC) --experimental_allow_proto3_optional -Iproto --include_imports --descriptor_set_out=$@ $(PROTO_FILES)

$(BUILD)/generated/.stamp: $(PROTO_FILES) $(BUILD)/api.pb | check-deps
	@mkdir -p $(BUILD)/generated
	$(PROTOC) --experimental_allow_proto3_optional -Iproto --cpp_out=$(BUILD)/generated $(PROTO_FILES)
	$(PROTOC) --experimental_allow_proto3_optional -Iproto --grpc_out=$(BUILD)/generated --plugin=protoc-gen-grpc=$(GRPC_CPP_PLUGIN) $(addprefix proto/,$(addsuffix .proto,$(GRPC_NAMES)))
	@touch $@

$(PROTO_CC) $(GRPC_CC): $(BUILD)/generated/.stamp

$(BUILD)/generated/%.o: $(BUILD)/generated/%.cc $(BUILD)/generated/.stamp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -Wno-deprecated-declarations -MMD -MP -c $< -o $@

$(BUILD)/obj/%.o: src/%.cc $(BUILD)/generated/.stamp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/ratelimit-cpp: $(OBJECTS) $(PROTO_OBJS)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

# The wire codec has no gRPC/Protobuf dependency and can be tested or linked
# independently.  The main service also picks up src/xrpc_conversion.cc.
$(BUILD)/obj/xrpc_conversion.o: src/xrpc_conversion.cc include/xrpc_conversion.h include/xrpc_fast_path.h include/types.h
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/libxrpc_conversion.a: $(BUILD)/obj/xrpc_conversion.o
	$(AR) rcs $@ $^

# Only protobuf conversion and service tests include generated headers.
$(GRPC_CONVERSION_TEST_OBJS) $(BUILD)/obj/tests/grpc_service_test.o: $(BUILD)/generated/.stamp

$(BUILD)/obj/tests/%.o: tests/%.cc
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(GTEST_CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(CONVERSION_OBJ)/xrpc_conversion_json_test.o: CPPFLAGS += -DWIRE_OUTPUT_DIR='"$(BUILD)/ratelimit_wire_output"'

$(BUILD)/xrpc-conversion-test: $(CONVERSION_OBJ)/xrpc_conversion_test.o $(BUILD)/libxrpc_conversion.a
	$(CXX) $(LDFLAGS) $^ $(GTEST_LDLIBS) -o $@

$(BUILD)/xrpc-fast-path-test: $(CONVERSION_OBJ)/xrpc_fast_path_test.o $(BUILD)/libxrpc_conversion.a
	$(CXX) $(LDFLAGS) $^ $(GTEST_LDLIBS) -o $@

$(BUILD)/xrpc-conversion-json: $(CONVERSION_OBJ)/xrpc_conversion_json_test.o \
	$(CONVERSION_OBJ)/request_json_test.o $(BUILD)/obj/request_json.o $(BUILD)/libxrpc_conversion.a
	$(CXX) $(LDFLAGS) $^ $(GTEST_LDLIBS) -o $@

$(BUILD)/grpc-conversion-test: $(GRPC_CONVERSION_TEST_OBJS) $(BUILD)/obj/grpc_conversion.o $(PROTO_OBJS)
	$(CXX) $(LDFLAGS) $^ $(GTEST_LDLIBS) $(LDLIBS) -o $@

######## grpc service test ###########
$(BUILD)/grpc-service-test: $(BUILD)/obj/tests/grpc_service_test.o $(SERVICE_OBJECTS) $(PROTO_OBJS)
	$(CXX) $(LDFLAGS) $^ $(GTEST_LDLIBS) $(LDLIBS) -o $@

test-grpc-service: $(BUILD)/grpc-service-test
	@set -e; \
	cid=$$(docker run --rm -d \
		-p 127.0.0.1:$(TEST_REDIS_PORT):6379 \
		$(TEST_REDIS_IMAGE)); \
	trap 'docker rm -f "$$cid" >/dev/null 2>&1 || true' EXIT; \
	attempts=0; \
	until docker exec "$$cid" redis-cli ping 2>/dev/null | grep -qx PONG; do \
		attempts=$$((attempts + 1)); \
		if [ "$$attempts" -ge 20 ]; then exit 1; fi; \
		sleep 1; \
	done; \
	REDIS_SOCKET_TYPE=tcp \
	REDIS_URL=127.0.0.1:$(TEST_REDIS_PORT) \
	REDIS_TYPE=SINGLE \
	$(BUILD)/grpc-service-test

test-grpc-conversion: $(BUILD)/grpc-conversion-test
	$(BUILD)/grpc-conversion-test

test-conversion: test-grpc-conversion test-packet-codec \
	$(BUILD)/xrpc-conversion-test $(BUILD)/xrpc-fast-path-test $(BUILD)/xrpc-conversion-json
	$(BUILD)/xrpc-conversion-test
	$(BUILD)/xrpc-fast-path-test
	$(BUILD)/xrpc-conversion-json

# DPO UDP socket client (dpo_client/).  It links only the xrpc payload codec and
# the JSON request reader: no gRPC, Protobuf, Redis, or DPO runtime, and nothing
# here is part of the service binary.  DPO_ROOT optionally points at a
# smartnic-generic-rpc checkout so the layout test also reads ratelimit.dpo and
# the generated ratelimit_header.h.
DPO_ROOT ?=
DPO_CLIENT_CPPFLAGS := -Idpo_client
DPO_CLIENT_OBJS := $(BUILD)/obj/dpo_client/ratelimit_client_socket.o $(BUILD)/obj/dpo_client/ratelimit_packet_codec.o
$(BUILD)/obj/dpo_client/%.o: dpo_client/%.cc
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(DPO_CLIENT_CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

# request_json.cc uses no generated Protobuf headers; spell out its inputs so
# the standalone client does not require protoc.
$(BUILD)/obj/request_json.o: src/request_json.cc include/request_json.h include/types.h
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/ratelimit-client-socket: $(DPO_CLIENT_OBJS) $(BUILD)/obj/request_json.o $(BUILD)/libxrpc_conversion.a
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@

$(CONVERSION_OBJ)/ratelimit_packet_codec_test.o: CPPFLAGS += $(DPO_CLIENT_CPPFLAGS)
$(BUILD)/ratelimit-packet-codec-test: $(CONVERSION_OBJ)/ratelimit_packet_codec_test.o \
	$(BUILD)/obj/dpo_client/ratelimit_packet_codec.o $(BUILD)/libxrpc_conversion.a
	$(CXX) $(LDFLAGS) $^ $(GTEST_LDLIBS) -o $@

test-packet-codec: $(BUILD)/ratelimit-packet-codec-test
	$(BUILD)/ratelimit-packet-codec-test

dpo-client: $(BUILD)/ratelimit-client-socket

# The response test parses --json output using the generated Python messages.
test-dpo-client: test-packet-codec $(BUILD)/ratelimit-client-socket python-protos
	$(PYTEST) tests/dpo/test_dpo_client.py --dpo-client=$(BUILD)/ratelimit-client-socket \
		--generated=$(BUILD)/python $(if $(DPO_ROOT),--dpo-root=$(DPO_ROOT)) $(PYTEST_ARGS)

-include $(DPO_CLIENT_OBJS:.o=.d)

$(BUILD)/config-test: tests/cpp/config_test.cc $(BUILD)/obj/config.o $(PROTO_OBJS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

test-unit: $(BUILD)/config-test
	$(BUILD)/config-test

python-protos: $(BUILD)/api.pb
	$(PYTHON) scripts/python_protos.py $< $(BUILD)/python

.PHONY: $(BUILD)/ratelimit-go

$(BUILD)/ratelimit-go:
	@test -f third_party/ratelimit/go.mod || { echo 'Run git submodule update --init --recursive first'; exit 1; }
	@mkdir -p $(BUILD)
	cd third_party/ratelimit && GOCACHE=$(GO_BUILD_CACHE) GOMODCACHE=$(GO_MODULE_CACHE) go build -o $(abspath $@) ./src/service_cmd

# Python suites run under pytest (tests/test_*.py).  Add pytest options with
# PYTEST_ARGS, for example: make test-parity PYTEST_ARGS='-k metadata -v'
PYTEST = $(PYTHON) -m pytest
PYTEST_ARGS ?=
CPP_TEST_ARGS = --cpp=$(BUILD)/ratelimit-cpp --generated=$(BUILD)/python
GO_TEST_ARGS = $(CPP_TEST_ARGS) --go=$(BUILD)/ratelimit-go

test-smoke: all python-protos
	$(PYTEST) tests/parity/test_parity.py tests/parity/test_comparison.py $(CPP_TEST_ARGS) $(PYTEST_ARGS)
test-parity: all python-protos $(BUILD)/ratelimit-go
	$(PYTEST) tests/parity/test_parity.py $(GO_TEST_ARGS) $(PYTEST_ARGS)

test-go-reference-vectors: all python-protos $(BUILD)/ratelimit-go
	$(PYTEST) tests/integration/test_go_reference_vectors.py $(GO_TEST_ARGS) $(PYTEST_ARGS)
test-integration: all python-protos $(BUILD)/ratelimit-go
	$(PYTEST) tests/integration/test_integration.py $(GO_TEST_ARGS) $(PYTEST_ARGS)
test-load: all python-protos $(BUILD)/ratelimit-go
	$(PYTEST) tests/resilience/test_load.py $(GO_TEST_ARGS) $(PYTEST_ARGS)
test-redis-pool: all python-protos
	$(PYTEST) tests/resilience/test_redis_pool.py $(CPP_TEST_ARGS) $(PYTEST_ARGS)
backend-client-image:
	docker build --tag ratelimit-cpp-validation-client:latest --file docker/client.Dockerfile .
test-backend-modes: all python-protos $(BUILD)/ratelimit-go backend-client-image
	$(PYTEST) tests/integration/test_backend_modes.py $(GO_TEST_ARGS) --docker-backends $(PYTEST_ARGS)
# Local C++ and pytest suites. Docker and sanitizer suites run separately.
test-all: test-unit test-conversion all dpo-client python-protos $(BUILD)/ratelimit-go
	$(PYTEST) tests $(GO_TEST_ARGS) --dpo-client=$(BUILD)/ratelimit-client-socket $(PYTEST_ARGS)
asan:
	$(MAKE) BUILD=$(ASAN_BUILD) CXXFLAGS='$(ASAN_CXXFLAGS)' LDFLAGS='$(ASAN_LDFLAGS)' all
test-asan: asan
	$(MAKE) BUILD=$(ASAN_BUILD) python-protos
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		$(PYTEST) tests/resilience/test_load.py --cpp=$(ASAN_BUILD)/ratelimit-cpp --generated=$(ASAN_BUILD)/python $(PYTEST_ARGS)
tsan:
	$(MAKE) BUILD=$(TSAN_BUILD) CXXFLAGS='$(TSAN_CXXFLAGS)' LDFLAGS='$(TSAN_LDFLAGS)' all
test-tsan: tsan
	$(MAKE) BUILD=$(TSAN_BUILD) python-protos
	TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
		$(PYTEST) tests/resilience/test_load.py --cpp=$(TSAN_BUILD)/ratelimit-cpp --generated=$(TSAN_BUILD)/python $(PYTEST_ARGS)
test: test-unit test-smoke test-conversion
run: all
	$(BUILD)/ratelimit-cpp
install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m755 $(BUILD)/ratelimit-cpp $(DESTDIR)$(PREFIX)/bin/ratelimit
docker-build:
	docker compose -f docker-compose.validation.yml build --no-cache
docker-test:
	bash docker/validate.sh
clean:
	$(PYTHON) -c 'import shutil; shutil.rmtree("$(BUILD)", ignore_errors=True)'

-include $(DEPS)
