#include "xrpc_conversion.h"
#include "request_json.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace {

// Example budget; a transport should calculate its own limit.
constexpr size_t kMaxPayload = 1500 - 34;
using json = nlohmann::json;

// Response fixtures use raw strings and structured times. Keep these helpers
// separate from the DPO client's protobuf JSON output.

// Read a JSON integer without silently wrapping negative or oversized values.
uint64_t ReadUnsigned(const json& value, const std::string& name, uint64_t maximum) {
    uint64_t result;
    if (value.is_number_unsigned()) {
        result = value.get<uint64_t>();
    } else if (value.is_number_integer()) {
        const auto number = value.get<int64_t>();
        if (number < 0) throw std::runtime_error(name + " must be non-negative");
        result = static_cast<uint64_t>(number);
    } else {
        throw std::runtime_error(name + " must be an integer");
    }
    if (result > maximum) throw std::runtime_error(name + " is too large");
    return result;
}

using Response = rlc::RateLimitResponse;
using ResponseUnit = Response::RateLimit::Unit;

Response::Code MakeCode(const json& value) {
    const auto name = value.get<std::string>();
    if (name == "UNKNOWN") return Response::Code::UNKNOWN;
    if (name == "OK") return Response::Code::OK;
    if (name == "OVER_LIMIT") return Response::Code::OVER_LIMIT;
    throw std::runtime_error("invalid response code: " + name);
}

std::string CodeName(Response::Code code) {
    switch (code) {
        case Response::Code::UNKNOWN: return "UNKNOWN";
        case Response::Code::OK: return "OK";
        case Response::Code::OVER_LIMIT: return "OVER_LIMIT";
    }
    throw std::runtime_error("invalid response code");
}

ResponseUnit MakeResponseUnit(const json& value) {
    const auto name = value.get<std::string>();
    // The response enum includes WEEK, unlike the request override enum.
    for (int i = 0; i <= 7; ++i) {
        const auto unit = static_cast<ResponseUnit>(i);
        if (rlc::to_string(unit) == name) return unit;
    }
    throw std::runtime_error("invalid response unit: " + name);
}

bool HasValue(const json& document, const char* name) {
    return document.contains(name) && !document.at(name).is_null();
}

uint32_t ReadU32(const json& value, const std::string& name) {
    return static_cast<uint32_t>(
        ReadUnsigned(value, name, std::numeric_limits<uint32_t>::max()));
}

int64_t ReadSigned(const json& value, int64_t minimum, int64_t maximum) {
    if (!value.is_number_integer()) throw std::runtime_error("time must be an integer");
    if (value.is_number_unsigned()) {
        const auto number = value.get<uint64_t>();
        if (number > static_cast<uint64_t>(maximum))
            throw std::runtime_error("time integer is too large");
        return static_cast<int64_t>(number);
    }
    const auto number = value.get<int64_t>();
    if (number < minimum || number > maximum)
        throw std::runtime_error("time integer is out of range");
    return number;
}

// Timestamp and duration share the same fields, but remain distinct C++ types.
Response::Timestamp MakeTimeFromJson(const json& document) {
    return {
        ReadSigned(document.at("seconds"), INT64_MIN, INT64_MAX),
        static_cast<int32_t>(ReadSigned(document.at("nanos"), INT32_MIN, INT32_MAX))
    };
}

json WriteTimeToJson(int64_t seconds, int32_t nanos) {
    return {{"seconds", seconds}, {"nanos", nanos}};
}

Response::RateLimit MakeLimitFromJson(const json& document) {
    Response::RateLimit limit;
    limit.set_name(document.at("name").get<std::string>());
    limit.set_requests_per_unit(ReadU32(document.at("requests_per_unit"), "requests_per_unit"));
    limit.set_unit(MakeResponseUnit(document.at("unit")));
    return limit;
}

json WriteLimitToJson(const Response::RateLimit& limit) {
    return {{"name", limit.name()}, {"requests_per_unit", limit.requests_per_unit()},
            {"unit", rlc::to_string(limit.unit())}};
}

Response::Quota MakeQuotaFromJson(const json& document) {
    Response::Quota quota;
    quota.requests_ = ReadU32(document.at("requests"), "quota requests");
    quota.id_ = document.at("id").get<std::string>();
    if (HasValue(document, "valid_until"))
        quota.valid_until_ = MakeTimeFromJson(document.at("valid_until"));
    return quota;
}

json WriteQuotaToJson(const Response::Quota& quota) {
    json result = {{"requests", quota.requests_}, {"id", quota.id_}};
    if (quota.valid_until_)
        result["valid_until"] = WriteTimeToJson(quota.valid_until_->seconds_,
                                                quota.valid_until_->nanos_);
    return result;
}

Response::DescriptorStatus MakeStatusFromJson(const json& document) {
    Response::DescriptorStatus status;
    status.set_code(MakeCode(document.at("code")));
    status.set_limit_remaining(ReadU32(document.at("limit_remaining"), "limit_remaining"));
    if (HasValue(document, "current_limit"))
        status.set_current_limit(MakeLimitFromJson(document.at("current_limit")));
    if (HasValue(document, "duration_until_reset")) {
        const auto time = MakeTimeFromJson(document.at("duration_until_reset"));
        status.duration_until_reset_.emplace(time.seconds_, time.nanos_);
    }
    if (HasValue(document, "quota"))
        status.quota_ = MakeQuotaFromJson(document.at("quota"));
    return status;
}

json WriteStatusToJson(const Response::DescriptorStatus& status) {
    json result = {{"code", CodeName(status.code())},
                   {"limit_remaining", status.limit_remaining()}};
    if (status.current_limit_)
        result["current_limit"] = WriteLimitToJson(*status.current_limit_);
    if (status.duration_until_reset_)
        result["duration_until_reset"] = WriteTimeToJson(status.duration_until_reset_->seconds_,
                                                         status.duration_until_reset_->nanos_);
    if (status.quota_) result["quota"] = WriteQuotaToJson(*status.quota_);
    return result;
}

std::vector<Response::HeaderValue> MakeHeadersFromJson(const json& document) {
    if (!document.is_array()) throw std::runtime_error("headers must be an array");
    std::vector<Response::HeaderValue> headers;
    for (const auto& item : document) {
        headers.push_back({item.at("key").get<std::string>(),
                           item.at("value").get<std::string>(),
                           item.at("raw_value").get<std::string>()});
    }
    return headers;
}

json WriteHeadersToJson(const std::vector<Response::HeaderValue>& headers) {
    json result = json::array();
    for (const auto& header : headers)
        result.push_back({{"key", header.key_}, {"value", header.value_},
                          {"raw_value", header.raw_value_}});
    return result;
}

Response MakeResponseFromJson(const json& document) {
    Response response;
    response.set_overall_code(MakeCode(document.at("overall_code")));
    const auto& statuses = document.at("statuses");
    if (!statuses.is_array()) throw std::runtime_error("statuses must be an array");
    for (const auto& status : statuses)
        response.statuses_.push_back(MakeStatusFromJson(status));
    response.response_headers_to_add_ = MakeHeadersFromJson(document.at("response_headers_to_add"));
    response.request_headers_to_add_ = MakeHeadersFromJson(document.at("request_headers_to_add"));
    response.raw_body_ = document.at("raw_body").get<std::string>();
    if (HasValue(document, "dynamic_metadata")) {
        const auto& metadata = document.at("dynamic_metadata");
        if (!metadata.is_object()) throw std::runtime_error("dynamic_metadata must be an object");
        response.dynamic_metadata_ = metadata;
    }
    if (HasValue(document, "quota"))
        response.quota_ = MakeQuotaFromJson(document.at("quota"));
    return response;
}

void WriteResponseToJson(json& output, const Response& response) {
    output = {{"overall_code", CodeName(response.overall_code_)},
              {"statuses", json::array()},
              {"response_headers_to_add", WriteHeadersToJson(response.response_headers_to_add_)},
              {"request_headers_to_add", WriteHeadersToJson(response.request_headers_to_add_)},
              {"raw_body", response.raw_body_}};
    for (const auto& status : response.statuses_)
        output["statuses"].push_back(WriteStatusToJson(status));
    if (response.dynamic_metadata_) output["dynamic_metadata"] = *response.dynamic_metadata_;
    if (response.quota_) output["quota"] = WriteQuotaToJson(*response.quota_);
}

// A path supplied with --request or --response replaces the corresponding fixture.
std::string fixture_path;

json ReadFixture(const std::string& name) {
    const auto path = fixture_path.empty() ? "tests/fixtures/ratelimit_wire/" + name : fixture_path;
    std::ifstream file(path);
    if (!file) throw std::runtime_error("could not open " + path);
    json document;
    file >> document;
    return document;
}

void WriteAndCompare(const std::string& name, const json& document, const json& output) {
    const std::filesystem::path directory = WIRE_OUTPUT_DIR;
    std::filesystem::create_directories(directory);
    const auto path = directory / name;
    std::ofstream file(path);
    ASSERT_TRUE(file) << path;
    file << output.dump(2) << '\n';
    file.close();
    ASSERT_TRUE(file) << path;
    EXPECT_EQ(document, output) << path;
}

TEST(XrpcJsonTest, Request) {
    const auto document = ReadFixture("request.json");
    const auto request = rlc::MakeRequestFromJson(document);
    WriteAndCompare("request_native.json", document, rlc::MakeJsonFromRequest(request));

    const auto bytes = xrpc_conversion::encode_request(request, kMaxPayload);
    const auto decoded = xrpc_conversion::decode_request(bytes.data(), bytes.size(), kMaxPayload);
    WriteAndCompare("request_out.json", document, rlc::MakeJsonFromRequest(decoded));
}

TEST(XrpcJsonTest, Response) {
    const auto document = ReadFixture("response.json");
    const auto response = MakeResponseFromJson(document);
    json native_json;
    WriteResponseToJson(native_json, response);
    WriteAndCompare("response_native.json", document, native_json);

    const auto bytes = xrpc_conversion::encode_response(response, kMaxPayload);
    // The overall code travels in the fixed DPO header.
    const auto decoded = xrpc_conversion::decode_response(
        bytes.data(), bytes.size(), response.overall_code_, kMaxPayload);
    json decoded_json;
    WriteResponseToJson(decoded_json, decoded);
    WriteAndCompare("response_out.json", document, decoded_json);
}

TEST(XrpcJsonTest, Descriptor) {
    const auto descriptor = ReadFixture("descriptor.json");
    const json document = {{"domain", ""}, {"hits_addend", 0},
                           {"descriptors", json::array({descriptor})}};
    EXPECT_EQ(rlc::MakeJsonFromRequest(rlc::MakeRequestFromJson(document)), document);
}

} // namespace

// Keep the documented single-fixture commands alongside GoogleTest's flags.
int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc > 1) {
        const std::string mode = argv[1];
        if ((mode != "--request" && mode != "--response") || argc > 3) {
            std::cerr << "usage: " << argv[0] << " [--request|--response [fixture.json]]\n";
            return 1;
        }
        ::testing::GTEST_FLAG(filter) = mode == "--request" ? "XrpcJsonTest.Request" : "XrpcJsonTest.Response";
        if (argc == 3) fixture_path = argv[2];
    }
    return RUN_ALL_TESTS();
}
