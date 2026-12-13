import time

import subprocess
from pathlib import Path

from common.support import free_port
from .server import Server as _BaseServer
from . import scenarios
import socket

from envoy.service.ratelimit.v3.rls_pb2 import RateLimitRequest  # pyright: ignore[reportAttributeAccessIssue]
from google.protobuf.json_format import Parse

from .hints import RpcResponse


class DpoServer(_BaseServer):
    def __init__(self, binary, directory, config, settings, client, network_config):
        super().__init__(binary, directory, config, settings)
        self.client = client
        self.port = free_port(socket.SOCK_DGRAM)
        self.network_config = network_config

    def start(self):
        env = self.prepare(
            {
                "RATELIMIT_CONFIG": str(self.config_dir),
            }
        )
        process = self.launch(
            [
                self.binary,
                "-f",
                str(self.network_config),
                "-n",
                "local",
                "-P",
                "1",
                "-t",
                "1",
            ],
            "server",
            env,
        )
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise AssertionError("Server exited with code %s" % process.returncode)

    def call(self, request: RateLimitRequest) -> RpcResponse:
        # TODO: parse to json and pass to dpo client
        _ = request

        request_path: Path = Path("tests/fixtures/dpo/request.json").resolve()
        result: subprocess.CompletedProcess[str] = subprocess.run(
            [
                self.client,
                "--host",
                "127.0.0.1",
                "--port",
                str(self.port),
                "--json",
                str(request_path),
            ],
            capture_output=True,
            text=True,
            timeout=5,
        )
        if result.returncode != 0:
            raise RuntimeError(
                f"DPO client exited with code {result.returncode}\n"
                f"stdout: {result.stdout}\n"
                f"stderr: {result.stderr}"
            )
        return Parse(result.stdout, scenarios.rls.RateLimitResponse())  # pyright: ignore[reportAttributeAccessIssue]

    def close(self):
        super().close()
