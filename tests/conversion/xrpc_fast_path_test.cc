#include "xrpc_conversion.h"

#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

namespace {
using namespace xrpc_conversion;
using Response = rlc::RateLimitResponse;

rlc::RateLimitRequest EligibleRequest() {
    rlc::RateLimitRequest request;
    request.domain_ = std::string(kFastPathStringBytes, 'd');
    request.hits_addend_ = 1;
    rlc::RateLimitDescriptor descriptor;
    descriptor.entries_.emplace_back("key", std::string("a\0b", 3));
    descriptor.limit_.emplace(5, rlc::RateLimitUnit::MINUTE);
    request.descriptors_.push_back(descriptor);
    return request;
}

TEST(XrpcFastPathTest, RequestPreservesPayloadAndEmbeddedNulls) {
    const auto request = EligibleRequest();
    const auto encoded = encode_request_with_fast_path(request, 1500);
    ASSERT_TRUE(encoded.fast_path);
    EXPECT_EQ(encoded.fast_path->domain.length, 16);
    EXPECT_EQ(encoded.fast_path->entry_value.length, 3);
    EXPECT_EQ(encoded.fast_path->entry_value.bytes[1], 0);
    EXPECT_EQ(encoded.fast_path->entry_key.bytes[15], 0);  // Unused bytes are zero.
    EXPECT_EQ(encoded.fast_path->override_unit, static_cast<uint8_t>(rlc::RateLimitUnit::MINUTE));
    EXPECT_EQ(encoded.fast_path->override_requests_per_unit, 5u);
    EXPECT_EQ(encoded.payload, encode_request(request, 1500));

    const auto decoded = decode_request(encoded.payload.data(), encoded.payload.size(), 1500);
    EXPECT_EQ(decoded.domain(), request.domain());
    EXPECT_EQ(decoded.descriptors(0).entries(0).value(), std::string("a\0b", 3));
}

TEST(XrpcFastPathTest, RequestStringBounds) {
    auto request = EligibleRequest();
    for (int which = 0; which < 2; ++which) {
        auto candidate = request;
        auto& entry = candidate.descriptors_[0].entries_[0];
        auto& field = which == 0 ? entry.key_ : entry.value_;
        field = std::string(16, 'a');
        EXPECT_TRUE(encode_request_with_fast_path(candidate, 1500).fast_path);
        field.push_back('b');
        EXPECT_FALSE(encode_request_with_fast_path(candidate, 1500).fast_path);
    }
    request.domain_.push_back('x');
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
}

TEST(XrpcFastPathTest, RequiresOneDescriptorAndOneEntry) {
    auto request = EligibleRequest();
    const auto descriptor = request.descriptors_[0];
    request.descriptors_.clear();
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
    request.descriptors_.push_back(descriptor);
    request.descriptors_[0].entries_.clear();
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);

    request.descriptors_[0] = descriptor;
    request.domain_ = "d";
    request.descriptors_[0].entries_.emplace_back("second", "entry");
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
    request.descriptors_[0].entries_.pop_back();
    EXPECT_TRUE(encode_request_with_fast_path(request, 1500).fast_path);
    request.descriptors_.push_back(descriptor);
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
    EXPECT_THROW(encode_request_with_fast_path(request, 1), std::runtime_error);
}

TEST(XrpcFastPathTest, RejectsNegativeHitsAndInvalidOverrides) {
    auto request = EligibleRequest();
    request.domain_ = "d";
    auto& descriptor = request.descriptors_[0];
    descriptor.is_negative_hits_ = true;
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
    descriptor.is_negative_hits_ = false;
    descriptor.limit_.reset();
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
    descriptor.limit_.emplace(5, rlc::RateLimitUnit::UNKNOWN);
    EXPECT_FALSE(encode_request_with_fast_path(request, 1500).fast_path);
    for (int unit : {7, 258, -254}) {
        descriptor.limit_.emplace(5, static_cast<rlc::RateLimitUnit>(unit));
        EXPECT_FALSE(fast_path_from_request(request).has_value()) << unit;
    }
}

Response EligibleResponse() {
    Response response;
    response.set_overall_code(Response::Code::OVER_LIMIT);
    auto& status = response.add_statuses();
    status.set_code(Response::Code::OVER_LIMIT);
    status.set_limit_remaining(0);
    status.set_current_limit({std::string(16, 'n'), 5, Response::RateLimit::Unit::MINUTE});
    status.set_duration_until_reset({12, 345});
    return response;
}

TEST(XrpcFastPathTest, ResponseMatchesFullPayload) {
    const auto response = EligibleResponse();
    const auto result = encode_response_with_fast_path(response, 1500);
    ASSERT_TRUE(result.fast_path);
    EXPECT_EQ(result.payload, encode_response(response, 1500));

    const auto full = decode_response(result.payload.data(), result.payload.size(),
                                      Response::Code::OVER_LIMIT, 1500);
    const auto fast = response_from_fast_path(*result.fast_path);
    EXPECT_EQ(fast.overall_code_, full.overall_code_);
    ASSERT_EQ(fast.statuses_.size(), 1u);
    ASSERT_EQ(full.statuses_.size(), 1u);
    const auto& status = fast.statuses_[0];
    EXPECT_EQ(status.code(), full.statuses_[0].code());
    EXPECT_EQ(status.current_limit().name(), full.statuses_[0].current_limit().name());
    EXPECT_EQ(status.current_limit().unit(), full.statuses_[0].current_limit().unit());
    EXPECT_EQ(status.current_limit().requests_per_unit(), 5u);
    EXPECT_EQ(status.duration_until_reset().seconds(), 12);
    EXPECT_EQ(status.duration_until_reset().nanos(), 345);
    EXPECT_EQ(encode_response(fast, 1500), result.payload);
}

TEST(XrpcFastPathTest, FallsBackForIneligibleResponse) {
    auto candidate = EligibleResponse();
    candidate.response_headers_to_add_.push_back({"x", "y", ""});
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.request_headers_to_add_.push_back({"x", "y", ""});
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.raw_body_ = "body";
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.quota_.emplace();
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.statuses_[0].quota_.emplace();
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.statuses_[0].current_limit_.reset();
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.statuses_[0].duration_until_reset_.reset();
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.statuses_.push_back(candidate.statuses_[0]);
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.statuses_[0].limit_remaining_ = 1;
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.dynamic_metadata_ = nlohmann::json::object();
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
    candidate = EligibleResponse();
    candidate.statuses_[0].current_limit_->set_name(std::string(17, 'n'));
    EXPECT_FALSE(encode_response_with_fast_path(candidate, 1500).fast_path);
}

TEST(XrpcFastPathTest, RejectsMalformedResponse) {
    const auto result = encode_response_with_fast_path(EligibleResponse(), 1500);
    ASSERT_TRUE(result.fast_path);
    auto bad = *result.fast_path;
    bad.overall_code = 1;
    EXPECT_THROW(response_from_fast_path(bad), std::runtime_error);
    bad = *result.fast_path;
    bad.status_code = 1;
    EXPECT_THROW(response_from_fast_path(bad), std::runtime_error);
    bad = *result.fast_path;
    bad.limit_remaining = 1;
    EXPECT_THROW(response_from_fast_path(bad), std::runtime_error);
    bad = *result.fast_path;
    bad.current_limit_unit = 8;
    EXPECT_THROW(response_from_fast_path(bad), std::runtime_error);
    bad = *result.fast_path;
    bad.duration_until_reset_seconds = -1;
    EXPECT_THROW(response_from_fast_path(bad), std::runtime_error);
    for (int nanos : {-1, 1000000000}) {
        bad = *result.fast_path;
        bad.duration_until_reset_nanos = nanos;
        EXPECT_THROW(response_from_fast_path(bad), std::runtime_error) << nanos;
    }
    bad = *result.fast_path;
    bad.current_limit_name.length = 17;
    EXPECT_THROW(response_from_fast_path(bad), std::runtime_error);
}

} // namespace
