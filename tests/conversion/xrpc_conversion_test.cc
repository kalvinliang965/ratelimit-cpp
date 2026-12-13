#include "xrpc_conversion.h"

#include <limits>
#include <stdexcept>
#include <utility>

#include <gtest/gtest.h>

namespace {

using xrpc_conversion::Bytes;
using xrpc_conversion::Statuses;
using Request = rlc::RateLimitRequest;
using Response = rlc::RateLimitResponse;

class XrpcConversionTest : public ::testing::Test {
protected:
    // The packet budget includes a 34-byte DPO header.
    static constexpr size_t kHeaderSize = 34;
    static constexpr size_t kMaxPacketBytes = 1500;
    static constexpr size_t kMaxPayloadBytes = kMaxPacketBytes - kHeaderSize;

    static Bytes encode_request(const Request& request) {
        return xrpc_conversion::encode_request(request, kMaxPayloadBytes);
    }

    static Request decode_request(const uint8_t* data, size_t size) {
        return xrpc_conversion::decode_request(data, size, kMaxPayloadBytes);
    }

    static Bytes encode_response(const Response& response) {
        return xrpc_conversion::encode_response(response, kMaxPayloadBytes);
    }

    static Response decode_response(const uint8_t* data, size_t size, Response::Code code) {
        return xrpc_conversion::decode_response(data, size, code, kMaxPayloadBytes);
    }

    static Bytes encode_statuses(const Statuses& statuses) {
        return xrpc_conversion::encode_statuses(statuses, kMaxPayloadBytes);
    }

    static Statuses decode_statuses(const uint8_t* data, size_t size) {
        return xrpc_conversion::decode_statuses(data, size, kMaxPayloadBytes);
    }
};

Bytes metadata_payload(const std::string& json) {
    // No statuses/headers/body/quota; metadata is the only optional field.
    Bytes bytes = {0, 1, 0, 0, 0, 0,
                   static_cast<uint8_t>(json.size()), static_cast<uint8_t>(json.size() >> 8)};
    bytes.insert(bytes.end(), json.begin(), json.end());
    return bytes;
}

TEST_F(XrpcConversionTest, EmptyResponse) {
    Response empty;
    const Bytes empty_bytes(6, 0);
    EXPECT_EQ(encode_response(empty), empty_bytes);
    const auto decoded = decode_response(empty_bytes.data(), empty_bytes.size(), Response::Code::UNKNOWN);
    EXPECT_EQ(decoded.overall_code_, Response::Code::UNKNOWN);
    EXPECT_TRUE(decoded.statuses_.empty());
    EXPECT_TRUE(decoded.response_headers_to_add_.empty());
    EXPECT_TRUE(decoded.request_headers_to_add_.empty());
    EXPECT_TRUE(decoded.raw_body_.empty());
    EXPECT_FALSE(decoded.dynamic_metadata_);
    EXPECT_FALSE(decoded.quota_);
}

TEST_F(XrpcConversionTest, FullResponseRoundTripAndValidation) {
    Response response;
    response.overall_code_ = Response::Code::OVER_LIMIT;
    Response::DescriptorStatus status;
    status.set_code(Response::Code::OVER_LIMIT);
    status.set_limit_remaining(0);
    status.current_limit_ = Response::RateLimit{"named-limit", 5, Response::RateLimit::Unit::MINUTE};
    status.duration_until_reset_.emplace(17, 999);
    status.quota_ = Response::Quota{1, "descriptor-quota", Response::Timestamp{1234, 567}};
    response.statuses_ = {status};
    response.response_headers_to_add_ = {{"x-limit", "one", ""}, {"x-limit", "two", ""},
                                         {"x-binary", "", std::string("\0\xff", 2)}};
    response.request_headers_to_add_ = {{"x-policy", "basic", std::string("\0raw", 4)}};
    response.raw_body_ = std::string("\0denied\xff", 8);
    response.dynamic_metadata_ = nlohmann::json{
        {"tier", "gold"}, {"limited", true}, {"remaining", 0}, {"ratio", 0.5},
        {"nested", {{"empty", nlohmann::json::object()}}},
        {"list", nlohmann::json::array({1, nullptr, "hello"})}};
    response.quota_ = Response::Quota{17, "overall-quota", Response::Timestamp{-123, 456}};
    auto bytes = encode_response(response);
    const auto decoded = decode_response(bytes.data(), bytes.size(), response.overall_code_);
    EXPECT_EQ(decoded.overall_code_, Response::Code::OVER_LIMIT);
    ASSERT_EQ(decoded.statuses_.size(), 1u);
    const auto& decoded_status = decoded.statuses_.front();
    EXPECT_EQ(decoded_status.code(), status.code());
    ASSERT_TRUE(decoded_status.current_limit_);
    EXPECT_EQ(decoded_status.current_limit_->name(), "named-limit");
    ASSERT_TRUE(decoded_status.duration_until_reset_);
    EXPECT_EQ(decoded_status.duration_until_reset_->nanos_, 999);
    ASSERT_TRUE(decoded_status.quota_);
    EXPECT_EQ(decoded_status.quota_->id_, "descriptor-quota");

    const auto& response_headers = decoded.response_headers_to_add_;
    ASSERT_EQ(response_headers.size(), 3u);
    EXPECT_EQ(response_headers[0].key_, "x-limit");
    EXPECT_EQ(response_headers[0].value_, "one");
    EXPECT_EQ(response_headers[1].key_, "x-limit");
    EXPECT_EQ(response_headers[1].value_, "two");
    EXPECT_EQ(response_headers[2].raw_value_, std::string("\0\xff", 2));
    ASSERT_EQ(decoded.request_headers_to_add_.size(), 1u);
    const auto& request_header = decoded.request_headers_to_add_.front();
    EXPECT_EQ(request_header.key_, "x-policy");
    EXPECT_EQ(request_header.value_, "basic");
    EXPECT_EQ(request_header.raw_value_, std::string("\0raw", 4));
    EXPECT_EQ(decoded.raw_body_, response.raw_body_);
    EXPECT_EQ(decoded.dynamic_metadata_, response.dynamic_metadata_);
    ASSERT_TRUE(decoded.quota_);
    EXPECT_EQ(decoded.quota_->requests_, 17u);
    EXPECT_EQ(decoded.quota_->id_, "overall-quota");
    ASSERT_TRUE(decoded.quota_->valid_until_);
    EXPECT_EQ(decoded.quota_->valid_until_->seconds_, -123);
    EXPECT_EQ(decoded.quota_->valid_until_->nanos_, 456);

    for (size_t size = 0; size < bytes.size(); ++size) {
        SCOPED_TRACE(size);
        EXPECT_THROW(decode_response(bytes.data(), size, Response::Code::OVER_LIMIT), std::runtime_error);
    }
    bytes.push_back(0);
    EXPECT_THROW(decode_response(bytes.data(), bytes.size(), Response::Code::OVER_LIMIT), std::runtime_error);
    EXPECT_THROW(decode_response(nullptr, 1, Response::Code::OK), std::runtime_error);
    const Bytes empty_bytes(6, 0);
    EXPECT_THROW(decode_response(empty_bytes.data(), empty_bytes.size(), static_cast<Response::Code>(3)), std::runtime_error);
    response.overall_code_ = static_cast<Response::Code>(3);
    EXPECT_THROW(encode_response(response), std::runtime_error);
}

TEST_F(XrpcConversionTest, PreservesPresentEmptyResponseFields) {
    Response response;
    response.dynamic_metadata_ = nlohmann::json::object();
    response.quota_ = Response::Quota{};
    auto bytes = encode_response(response);
    auto decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    ASSERT_TRUE(decoded.dynamic_metadata_);
    EXPECT_TRUE(decoded.dynamic_metadata_->is_object());
    EXPECT_TRUE(decoded.dynamic_metadata_->empty());
    ASSERT_TRUE(decoded.quota_);
    EXPECT_EQ(decoded.quota_->requests_, 0u);
    EXPECT_TRUE(decoded.quota_->id_.empty());
    EXPECT_FALSE(decoded.quota_->valid_until_);
    response.quota_->valid_until_ = Response::Timestamp{0, 0};
    bytes = encode_response(response);
    decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    ASSERT_TRUE(decoded.quota_);
    ASSERT_TRUE(decoded.quota_->valid_until_);
    EXPECT_EQ(decoded.quota_->valid_until_->seconds_, 0);
}

TEST_F(XrpcConversionTest, RejectsMalformedResponseFieldsAndMetadata) {
    constexpr size_t kExampleHeaderCount = 16;
    const Bytes empty_bytes(6, 0);
    Bytes bytes;
    for (size_t offset : {size_t(1), size_t(2), size_t(3)}) {
        bytes = empty_bytes;
        bytes[offset] = offset == 1 ? 4 : static_cast<uint8_t>(kExampleHeaderCount + 1);
        EXPECT_THROW(decode_response(bytes.data(), bytes.size(), Response::Code::OK), std::runtime_error);
    }
    bytes = {0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
    EXPECT_THROW(decode_response(bytes.data(), bytes.size(), Response::Code::OK), std::runtime_error);

    for (const auto& bad_json : std::vector<std::string>{"{", "[]", "null", "42", "{\"x\":NaN}",
                                                       std::string("{\"x\":\"\xff\"}", 9), std::string("{}\0junk", 7)}) {
        bytes = metadata_payload(bad_json);
        EXPECT_THROW(decode_response(bytes.data(), bytes.size(), Response::Code::OK), std::runtime_error);
    }
    bytes = metadata_payload(R"({"zero":"\u0000"})");
    const auto decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    ASSERT_TRUE(decoded.dynamic_metadata_);
    EXPECT_EQ(decoded.dynamic_metadata_->at("zero").get<std::string>(), std::string("\0", 1));
    Response response;
    for (const auto& invalid : std::vector<nlohmann::json>{nullptr, nlohmann::json::array(), 7, "text"}) {
        response.dynamic_metadata_ = invalid;
        EXPECT_THROW(encode_response(response), std::runtime_error);
    }
    response.dynamic_metadata_ = nlohmann::json{{"bad", std::numeric_limits<double>::infinity()}};
    EXPECT_THROW(encode_response(response), std::runtime_error);
    response.dynamic_metadata_ = nlohmann::json{{"bad", std::numeric_limits<double>::quiet_NaN()}};
    EXPECT_THROW(encode_response(response), std::runtime_error);
    response.dynamic_metadata_ = nlohmann::json{{"bad", std::string("\xff", 1)}};
    EXPECT_THROW(encode_response(response), std::runtime_error);
    response.dynamic_metadata_ = nlohmann::json{{"binary", nlohmann::json::binary({0, 1, 2})}};
    EXPECT_THROW(encode_response(response), std::runtime_error);
}

TEST_F(XrpcConversionTest, NestedMetadataRoundTrip) {
    Response response;
    nlohmann::json deep = nlohmann::json::object();
    for (int i = 0; i < 40; ++i) deep = nlohmann::json{{"child", std::move(deep)}};
    // Nested metadata is limited by the payload budget.
    response.dynamic_metadata_ = deep;
    const auto bytes = encode_response(response);
    const auto decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    ASSERT_TRUE(decoded.dynamic_metadata_);
    EXPECT_EQ(*decoded.dynamic_metadata_, deep);
}

TEST_F(XrpcConversionTest, ResponsePayloadAndHeaderBounds) {
    constexpr size_t kExampleHeaderCount = 16;
    Response response;
    response.raw_body_ = std::string(kMaxPayloadBytes - xrpc_conversion::kEmptyResponseSize, '\xff');
    auto bytes = encode_response(response);
    EXPECT_EQ(bytes.size(), kMaxPayloadBytes);
    auto decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    EXPECT_EQ(decoded.raw_body_, response.raw_body_);
    response.raw_body_.push_back('x');
    EXPECT_THROW(encode_response(response), std::runtime_error);
    bytes.push_back('x');
    EXPECT_THROW(decode_response(bytes.data(), bytes.size(), Response::Code::OK), std::runtime_error);
    response = Response{};
    response.response_headers_to_add_.resize(kExampleHeaderCount);
    response.request_headers_to_add_.resize(kExampleHeaderCount);
    bytes = encode_response(response);
    decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    EXPECT_EQ(decoded.response_headers_to_add_.size(), kExampleHeaderCount);
    EXPECT_EQ(decoded.request_headers_to_add_.size(), kExampleHeaderCount);
    response.response_headers_to_add_.emplace_back();
    response.request_headers_to_add_.emplace_back();
    bytes = encode_response(response);
    decoded = decode_response(bytes.data(), bytes.size(), Response::Code::OK);
    EXPECT_EQ(decoded.response_headers_to_add_.size(), kExampleHeaderCount + 1);
    EXPECT_EQ(decoded.request_headers_to_add_.size(), kExampleHeaderCount + 1);
    response.response_headers_to_add_.resize(256);
    EXPECT_THROW(encode_response(response), std::runtime_error);
    response.response_headers_to_add_.clear();
    response.request_headers_to_add_.resize(256);
    EXPECT_THROW(encode_response(response), std::runtime_error);
    response = Response{};
    response.dynamic_metadata_ = nlohmann::json{{"large", std::string(kMaxPayloadBytes, 'x')}};
    EXPECT_THROW(encode_response(response), std::runtime_error);
}

// Test application payloads only. The 34-byte DPO header is added separately.
TEST_F(XrpcConversionTest, SmallPacketRoundTrip) {
    // A small request with one descriptor and one entry.
    Request small;
    small.domain_ = "m";
    small.hits_addend_ = 0;
    small.descriptors_.emplace_back().entries_.emplace_back("k", "v");
    const Bytes small_request_expected = {
        1, 'm', 0, 0, 0, 0, 1, 1, 0, 1, 'k', 1, 'v'
    };
    auto bytes = encode_request(small);
    EXPECT_EQ(bytes, small_request_expected);
    const auto decoded_request = decode_request(bytes.data(), bytes.size());
    EXPECT_EQ(decoded_request.domain_, "m");
    EXPECT_EQ(decoded_request.hits_addend_, 0u);
    ASSERT_EQ(decoded_request.descriptors_.size(), 1u);
    const auto& entries = decoded_request.descriptors_.front().entries_;
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().key_, "k");
    EXPECT_EQ(entries.front().value_, "v");

    // A small response: overall_code is supplied separately by the DPO header.
    Response small_response;
    small_response.overall_code_ = Response::Code::OK;
    auto& small_status = small_response.statuses_.emplace_back();
    small_status.set_code(Response::Code::OK);
    small_status.set_limit_remaining(4);
    const Bytes small_response_expected = {
        1, 1, 4, 0, 0, 0, 0, // one status: code, remaining, flags
        0, 0, 0, 0, 0       // response flags, header counts, empty body length
    };
    bytes = encode_response(small_response);
    EXPECT_EQ(bytes, small_response_expected);
    const auto decoded_response = decode_response(bytes.data(), bytes.size(), small_response.overall_code_);
    EXPECT_EQ(decoded_response.overall_code_, Response::Code::OK);
    ASSERT_EQ(decoded_response.statuses_.size(), 1u);
    EXPECT_EQ(decoded_response.statuses_.front().code(), Response::Code::OK);
    EXPECT_EQ(decoded_response.statuses_.front().limit_remaining(), 4u);
}

TEST_F(XrpcConversionTest, LargePacketRoundTrip) {
    // Three entries fill the request payload exactly to 1,466 bytes.
    // Each string length still fits in one byte.
    Request large;
    large.domain_ = "d";
    large.hits_addend_ = 0x12345678;
    auto& entries = large.descriptors_.emplace_back().entries_;
    entries.emplace_back(std::string(255, 'a'), std::string(255, 'b'));
    entries.emplace_back(std::string(255, 'c'), std::string(255, 'd'));
    entries.emplace_back(std::string(255, 'e'), std::string(176, 'f'));
    auto bytes = encode_request(large);
    EXPECT_EQ(bytes.size(), kMaxPayloadBytes);
    const auto decoded_request = decode_request(bytes.data(), bytes.size());
    EXPECT_EQ(decoded_request.domain_, large.domain_);
    EXPECT_EQ(decoded_request.hits_addend_, large.hits_addend_);
    ASSERT_EQ(decoded_request.descriptors_.size(), 1u);
    const auto& decoded_entries = decoded_request.descriptors_.front().entries_;
    ASSERT_EQ(decoded_entries.size(), entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(decoded_entries[i].key_, entries[i].key_);
        EXPECT_EQ(decoded_entries[i].value_, entries[i].value_);
    }
    EXPECT_EQ(encode_request(decoded_request), bytes);
    entries.back().value_.push_back('f');
    EXPECT_THROW(encode_request(large), std::runtime_error);
    bytes.push_back(0);
    EXPECT_THROW(decode_request(bytes.data(), bytes.size()), std::runtime_error);

    // Fill a realistic response (status, header, metadata and binary body) to
    // the same boundary. The six-byte empty-response check is covered above.
    Response large_response;
    large_response.overall_code_ = Response::Code::OVER_LIMIT;
    auto& status = large_response.statuses_.emplace_back();
    status.set_code(Response::Code::OVER_LIMIT);
    status.set_limit_remaining(7);
    large_response.response_headers_to_add_.push_back({"x-limit", "5", ""});
    large_response.dynamic_metadata_ = nlohmann::json{{"reason", "quota"}};
    const auto overhead = encode_response(large_response).size();
    ASSERT_LT(overhead, kMaxPayloadBytes);
    large_response.raw_body_.resize(kMaxPayloadBytes - overhead);
    for (size_t i = 0; i < large_response.raw_body_.size(); ++i)
        large_response.raw_body_[i] = static_cast<char>(i % 128);
    bytes = encode_response(large_response);
    EXPECT_EQ(bytes.size(), kMaxPayloadBytes);
    const auto decoded_response = decode_response(bytes.data(), bytes.size(), large_response.overall_code_);
    EXPECT_EQ(decoded_response.overall_code_, large_response.overall_code_);
    ASSERT_EQ(decoded_response.statuses_.size(), 1u);
    EXPECT_EQ(decoded_response.statuses_.front().code(), Response::Code::OVER_LIMIT);
    EXPECT_EQ(decoded_response.statuses_.front().limit_remaining(), 7u);
    ASSERT_EQ(decoded_response.response_headers_to_add_.size(), 1u);
    EXPECT_EQ(decoded_response.response_headers_to_add_.front().key_, "x-limit");
    EXPECT_EQ(decoded_response.response_headers_to_add_.front().value_, "5");
    EXPECT_EQ(decoded_response.dynamic_metadata_, large_response.dynamic_metadata_);
    EXPECT_EQ(decoded_response.raw_body_, large_response.raw_body_);
    EXPECT_EQ(encode_response(decoded_response), bytes);
    large_response.raw_body_.push_back('x');
    EXPECT_THROW(encode_response(large_response), std::runtime_error);
    bytes.push_back(0);
    EXPECT_THROW(decode_response(bytes.data(), bytes.size(), Response::Code::OVER_LIMIT), std::runtime_error);
}

TEST_F(XrpcConversionTest, HonorsCallerPayloadLimits) {
    Request request;
    request.domain_ = "m";
    request.descriptors_.emplace_back().entries_.emplace_back("k", "v");
    const auto bytes = xrpc_conversion::encode_request(request, 13);
    EXPECT_EQ(bytes.size(), 13u);
    EXPECT_EQ(xrpc_conversion::decode_request(bytes.data(), bytes.size(), 13).domain_, "m");
    EXPECT_THROW(xrpc_conversion::encode_request(request, 12), std::runtime_error);
    EXPECT_THROW(xrpc_conversion::decode_request(bytes.data(), bytes.size(), 12), std::runtime_error);
    EXPECT_THROW(xrpc_conversion::encode_request(request, 0), std::runtime_error);
    EXPECT_THROW(xrpc_conversion::decode_request(bytes.data(), bytes.size(), 0), std::runtime_error);

    Response response;
    response.overall_code_ = Response::Code::OK;
    response.raw_body_ = std::string(2048, 'x');
    const auto response_bytes = xrpc_conversion::encode_response(response, 4096);
    EXPECT_EQ(response_bytes.size(), 2054u);
    const auto decoded = xrpc_conversion::decode_response(response_bytes.data(), response_bytes.size(),
                                                          Response::Code::OK, 4096);
    EXPECT_EQ(decoded.raw_body_, response.raw_body_);
    EXPECT_THROW(xrpc_conversion::encode_response(response, 1466), std::runtime_error);
    EXPECT_THROW(xrpc_conversion::decode_response(response_bytes.data(), response_bytes.size(),
                                                   Response::Code::OK, 1466), std::runtime_error);

    Statuses statuses(1);
    const auto status_bytes = xrpc_conversion::encode_statuses(statuses, 7);
    EXPECT_EQ(xrpc_conversion::decode_statuses(status_bytes.data(), status_bytes.size(), 7).size(), 1u);
    EXPECT_THROW(xrpc_conversion::encode_statuses(statuses, 6), std::runtime_error);
    EXPECT_THROW(xrpc_conversion::decode_statuses(status_bytes.data(), status_bytes.size(), 6), std::runtime_error);
}

TEST_F(XrpcConversionTest, RequestWireFieldsAndBounds) {
    Request request;
    request.domain_ = "a";
    request.hits_addend_ = 2;
    auto& descriptor = request.descriptors_.emplace_back();
    descriptor.entries_.push_back({"k", "v"});
    descriptor.limit_ = rlc::RateLimitDescriptor::Override{5, rlc::RateLimitUnit::DAY};
    descriptor.hits_addend_ = 0;
    const Bytes expected = {
        1, 'a', 2, 0, 0, 0, 1, 1, 3, 5, 0, 0, 0, 4,
        0, 0, 0, 0, 0, 0, 0, 0, 1, 'k', 1, 'v'
    };
    EXPECT_EQ(encode_request(request), expected);
    auto decoded = decode_request(expected.data(), expected.size());
    EXPECT_EQ(decoded.domain(), "a");
    EXPECT_EQ(decoded.hits_addend(), 2u);
    ASSERT_EQ(decoded.descriptors().size(), 1u);
    EXPECT_EQ(decoded.descriptors().front().hits_addend_, 0u);
    request.descriptors_[0].hits_addend_.reset();
    request.descriptors_[0].is_negative_hits_ = true;
    auto bytes = encode_request(request);
    decoded = decode_request(bytes.data(), bytes.size());
    ASSERT_EQ(decoded.descriptors().size(), 1u);
    EXPECT_FALSE(decoded.descriptors().front().has_hits_addend());
    EXPECT_TRUE(decoded.descriptors().front().is_negative_hits());
    for (size_t size = 0; size < expected.size(); ++size) {
        SCOPED_TRACE(size);
        EXPECT_THROW(decode_request(expected.data(), size), std::runtime_error);
    }
    bytes = expected;
    bytes.push_back(0);
    EXPECT_THROW(decode_request(bytes.data(), bytes.size()), std::runtime_error);
    bytes = expected;
    bytes[8] = 8;
    EXPECT_THROW(decode_request(bytes.data(), bytes.size()), std::runtime_error);
    bytes = expected;
    bytes[13] = 7; // WEEK is response-only.
    EXPECT_THROW(decode_request(bytes.data(), bytes.size()), std::runtime_error);
    request.domain_ = std::string(255, 'd');
    bytes = encode_request(request);
    EXPECT_EQ(decode_request(bytes.data(), bytes.size()).domain(), request.domain_);
    request.domain_.push_back('d');
    EXPECT_THROW(encode_request(request), std::runtime_error);

    // Maximal request still fits the current 1500-byte socket buffer.
    request.domain_ = std::string(64, 'd');
    request.descriptors_.resize(5, request.descriptors_.front());
    for (auto& item : request.descriptors_) {
        item.entries_ = {{std::string(64, 'k'), std::string(64, 'v')},
                         {std::string(64, 'x'), std::string(64, 'y')}};
        item.hits_addend_ = std::numeric_limits<uint64_t>::max();
    }
    bytes = encode_request(request);
    EXPECT_EQ(bytes.size(), 1445u);
    EXPECT_LE(bytes.size() + kHeaderSize, kMaxPacketBytes);
    decoded = decode_request(bytes.data(), bytes.size());
    ASSERT_EQ(decoded.descriptors().size(), 5u);
    ASSERT_GT(decoded.descriptors().back().entries().size(), 1u);
    EXPECT_EQ(decoded.descriptors().back().entries()[1].value().size(), 64u);
    request.descriptors_[0].entries_.push_back({"extra", "entry"});
    bytes = encode_request(request);
    decoded = decode_request(bytes.data(), bytes.size());
    ASSERT_FALSE(decoded.descriptors().empty());
    EXPECT_EQ(decoded.descriptors().front().entries_size(), 3);
    request.descriptors_.resize(6);
    bytes = encode_request(request);
    EXPECT_EQ(decode_request(bytes.data(), bytes.size()).descriptors_size(), 6);
    request.descriptors_.resize(256);
    EXPECT_THROW(encode_request(request), std::runtime_error);

    EXPECT_THROW(decode_request(nullptr, 1), std::runtime_error);
}

TEST_F(XrpcConversionTest, StatusWireFieldsAndBounds) {
    Response::DescriptorStatus simple;
    simple.set_code(Response::Code::OK);
    simple.set_limit_remaining(4);
    const Bytes expected = {1, 1, 4, 0, 0, 0, 0};
    ASSERT_EQ(encode_statuses({simple}), expected);
    EXPECT_EQ(encode_statuses({}), Bytes{0});
    Response::DescriptorStatus full = simple;
    full.current_limit_ = Response::RateLimit{"weekly", 17, Response::RateLimit::Unit::WEEK};
    full.duration_until_reset_.emplace(-123, -456);
    full.quota_ = Response::Quota{0, std::string("q\0id", 4), Response::Timestamp{-42, 987}};
    auto bytes = encode_statuses({full, simple});
    const auto statuses = decode_statuses(bytes.data(), bytes.size());
    ASSERT_EQ(statuses.size(), 2u);
    const auto& first = statuses.front();
    ASSERT_TRUE(first.current_limit_);
    EXPECT_EQ(first.current_limit_->unit(), Response::RateLimit::Unit::WEEK);
    ASSERT_TRUE(first.duration_until_reset_);
    EXPECT_EQ(first.duration_until_reset_->seconds_, -123);
    EXPECT_EQ(first.duration_until_reset_->nanos_, -456);
    ASSERT_TRUE(first.quota_);
    EXPECT_EQ(first.quota_->id_, std::string("q\0id", 4));
    ASSERT_TRUE(first.quota_->valid_until_);
    EXPECT_EQ(first.quota_->valid_until_->seconds_, -42);
    EXPECT_FALSE(statuses.back().current_limit_);
    EXPECT_FALSE(statuses.back().duration_until_reset_);
    EXPECT_FALSE(statuses.back().quota_);
    for (size_t size = 0; size < bytes.size(); ++size) {
        SCOPED_TRACE(size);
        EXPECT_THROW(decode_statuses(bytes.data(), size), std::runtime_error);
    }
    bytes.push_back(0);
    EXPECT_THROW(decode_statuses(bytes.data(), bytes.size()), std::runtime_error);
    bytes = encode_statuses({simple});
    bytes[6] = 8;
    EXPECT_THROW(decode_statuses(bytes.data(), bytes.size()), std::runtime_error);
    bytes = encode_statuses({simple});
    bytes[1] = 3;
    EXPECT_THROW(decode_statuses(bytes.data(), bytes.size()), std::runtime_error);
    full.quota_->valid_until_.reset();
    full.duration_until_reset_.emplace(0, 0);
    bytes = encode_statuses({full});
    auto result = decode_statuses(bytes.data(), bytes.size());
    ASSERT_EQ(result.size(), 1u);
    ASSERT_TRUE(result.front().duration_until_reset_);
    EXPECT_EQ(result.front().duration_until_reset_->seconds_, 0);
    ASSERT_TRUE(result.front().quota_);
    EXPECT_FALSE(result.front().quota_->valid_until_);
    full.quota_->valid_until_ = Response::Timestamp{0, 0};
    full.current_limit_->set_name(std::string(64, 'n'));
    full.quota_->id_ = std::string(64, 'i');
    bytes = encode_statuses(Statuses(5, full));
    EXPECT_EQ(bytes.size(), 851u);
    EXPECT_LE(bytes.size() + kHeaderSize, kMaxPacketBytes);
    result = decode_statuses(bytes.data(), bytes.size());
    ASSERT_EQ(result.size(), 5u);
    ASSERT_TRUE(result.back().quota_);
    EXPECT_TRUE(result.back().quota_->valid_until_);
    bytes = encode_statuses(Statuses(6, full));
    EXPECT_EQ(decode_statuses(bytes.data(), bytes.size()).size(), 6u);
    EXPECT_THROW(encode_statuses(Statuses(256, full)), std::runtime_error);
    full.quota_->id_ = std::string(255, 'x');
    bytes = encode_statuses({full});
    result = decode_statuses(bytes.data(), bytes.size());
    ASSERT_EQ(result.size(), 1u);
    ASSERT_TRUE(result.front().quota_);
    EXPECT_EQ(result.front().quota_->id_, full.quota_->id_);
    full.quota_->id_.push_back('x');
    EXPECT_THROW(encode_statuses({full}), std::runtime_error);
    bytes.resize(kMaxPayloadBytes + 1);
    EXPECT_THROW(decode_statuses(bytes.data(), bytes.size()), std::runtime_error);
}

} // namespace
