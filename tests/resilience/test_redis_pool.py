"""C++ Redis pool tests for idle connections Redis closed (redis_pool_test.py).
Linux only: they read /proc and need a TLS-capable redis-server and openssl."""

import sys

import pytest

import redis_pool_test

pytestmark = pytest.mark.skipif(not sys.platform.startswith("linux"), reason="reads /proc (Linux only)")


@pytest.mark.parametrize("command", ["client", "client|list"], ids=["redis6", "redis7"])
def test_service_client_ids_exclude_only_inspection_connection(command):
    class Admin(redis_pool_test.Admin):
        def _commands(self, *commands):
            assert commands == (("CLIENT", "ID"), ("CLIENT", "LIST"))
            return 42, f"id=17 cmd=expire\nid=42 cmd={command}\nid=55 cmd={command}\n"

    assert Admin(port=0).service_client_ids() == {17, 55}


@pytest.mark.parametrize("test, tls", [pytest.param(test, tls, id=name)
                                       for name, test, tls in redis_pool_test.TESTS_TO_RUN])
def test_redis_pool(options, request, test, tls):
    with redis_pool_test.Fixture(options, request.node.callspec.id, tls) as fixture:
        test(fixture)
