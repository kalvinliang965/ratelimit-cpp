# Rate-limit wire codec

The codec converts between rate-limit C++ types and a bounded binary payload.
It does not include gRPC, Protobuf, or generated DPO headers.

- `include/xrpc_conversion.h` declares the interface and payload limits.
- `src/xrpc_conversion.cc` implements the encoder and decoder.
- `include/request_json.h` exposes `rlc::MakeRequestFromJson` and
  `rlc::MakeJsonFromRequest` for the request fixture format.
- `tests/conversion/xrpc_conversion_test.cc` uses GoogleTest for known bytes, optional
  fields, malformed input, binary data, and payload boundaries.
- `tests/conversion/xrpc_conversion_json_test.cc` checks both native and wire
  round trips against the original fixtures.
- `tests/fixtures/ratelimit_wire/` contains example JSON inputs.

From the repository root:

```sh
make test-conversion
./build/default/xrpc-conversion-json --request
./build/default/xrpc-conversion-json --response
```

The JSON GoogleTests write their results to `$(BUILD)/ratelimit_wire_output/`
(default `build/default/ratelimit_wire_output/`). Pass a fixture path after the mode to test
another input. Response fixtures use JSON text strings for raw body and header
values and objects for times. The codec supports arbitrary bytes. The DPO
client's `--json` output follows protobuf JSON conventions, including base64
for bytes and strings for timestamps and durations.

The response's `overall_code` belongs in the DPO header rather than the
payload. The test passes it separately to `decode_response`, just as a DPO
handler must do. Callers pass the maximum payload size to each codec function. The
DPO caller subtracts its header size from its packet buffer budget; that budget
is separate from the network MTU.

Fields must fit their wire length/count types and the caller-provided payload budget.
The DPO application and its client must use limits that fit their packet
buffers and agree on the payload format.

For linking from another C++ program, `make build/default/libxrpc_conversion.a` builds
a standalone static library. Include `xrpc_conversion.h` and link that library.
