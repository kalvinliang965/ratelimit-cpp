# parity_suite/hints.py

from google.protobuf.message import Message

RpcError = tuple[str, str | None]
RpcResponse = Message | RpcError
RawResponse = bytes | RpcError
Response = RpcResponse | RawResponse
