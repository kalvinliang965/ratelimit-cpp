#include "grpc_conversion.h"
#include <google/protobuf/util/message_differencer.h>
#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>

namespace {

using rlc::grpc_conversion::FromProto;
using rlc::grpc_conversion::ToProto;
using Response = rlc::RateLimitResponse;
using Proto = rlc::GrpcRateLimitResponse;
using Json = nlohmann::json;

TEST(GrpcResponseConversionTest, EmptyAndPresence) {
    const auto empty = FromProto(Proto{});
    ASSERT_EQ(empty.overall_code_, Response::Code::UNKNOWN);
    ASSERT_TRUE(empty.statuses_.empty());
    ASSERT_TRUE(!empty.dynamic_metadata_ && !empty.quota_);
    ASSERT_TRUE(ToProto(empty).SerializeAsString().empty());

    Proto source;
    source.mutable_dynamic_metadata();
    source.mutable_quota()->mutable_valid_until();
    auto* status = source.add_statuses();
    status->mutable_current_limit();
    status->mutable_duration_until_reset();
    status->mutable_quota();
    const auto native = FromProto(source);
    ASSERT_TRUE(native.dynamic_metadata_ && native.dynamic_metadata_->empty());
    ASSERT_TRUE(native.quota_ && native.quota_->valid_until_);
    ASSERT_EQ(native.quota_->valid_until_->seconds_, 0);
    ASSERT_EQ(native.statuses_.size(), 1u);
    ASSERT_TRUE(native.statuses_[0].current_limit_);
    ASSERT_TRUE(native.statuses_[0].duration_until_reset_);
    ASSERT_TRUE(native.statuses_[0].quota_ && !native.statuses_[0].quota_->valid_until_);
    ASSERT_TRUE(google::protobuf::util::MessageDifferencer::Equals(source, ToProto(native)));
}

TEST(GrpcResponseConversionTest, ComplexResponse) {
    Response source;
    source.overall_code_ = Response::Code::OVER_LIMIT;
    Response::DescriptorStatus status;
    status.code_ = Response::Code::OVER_LIMIT;
    status.current_limit_ = Response::RateLimit{"weekly", 5, Response::RateLimit::Unit::WEEK};
    status.limit_remaining_ = std::numeric_limits<uint32_t>::max();
    status.duration_until_reset_ = Response::Duration{42, 123456789};
    status.quota_ = Response::Quota{7, "descriptor-quota", Response::Timestamp{1700000000, 987654321}};
    source.statuses_.push_back(status);
    source.statuses_.push_back(Response::DescriptorStatus{});
    source.response_headers_to_add_.push_back({"x-limit", "5", std::string("a\0b", 3)});
    source.response_headers_to_add_.push_back({"x-second", "yes", ""});
    source.request_headers_to_add_.push_back({"x-request", "allowed", ""});
    source.raw_body_ = std::string("\0\xffx", 3);
    source.quota_ = Response::Quota{9, "overall-quota", std::nullopt};

    Json metadata = {
        {"null", nullptr}, {"number", 3.25}, {"string", "hello"}, {"bool", false},
        {"integer", -42}, {"unsigned", uint64_t{123}},
        {"empty-object", Json::object()}, {"empty-list", Json::array()},
        {"nested", {{"items", Json::array({true, nullptr, {{"n", 2.0}}})}}}
    };
    source.dynamic_metadata_ = metadata;

    const auto proto = ToProto(source);
    ASSERT_EQ(proto.overall_code(), Proto::OVER_LIMIT);
    ASSERT_EQ(proto.statuses_size(), 2);
    const auto& first = proto.statuses(0);
    ASSERT_EQ(first.code(), Proto::OVER_LIMIT);
    ASSERT_EQ(first.current_limit().name(), "weekly");
    ASSERT_EQ(first.current_limit().requests_per_unit(), 5u);
    ASSERT_EQ(first.current_limit().unit(), Proto::RateLimit::WEEK);
    ASSERT_EQ(first.limit_remaining(), std::numeric_limits<uint32_t>::max());
    ASSERT_EQ(first.duration_until_reset().seconds(), 42);
    ASSERT_EQ(first.duration_until_reset().nanos(), 123456789);
    ASSERT_TRUE(first.quota().requests() == 7 && first.quota().id() == "descriptor-quota");
    ASSERT_EQ(first.quota().valid_until().seconds(), 1700000000);
    ASSERT_EQ(first.quota().valid_until().nanos(), 987654321);
    ASSERT_FALSE(proto.statuses(1).has_current_limit());
    ASSERT_EQ(proto.response_headers_to_add_size(), 2);
    ASSERT_EQ(proto.response_headers_to_add(0).raw_value(), source.response_headers_to_add_[0].raw_value_);
    ASSERT_EQ(proto.response_headers_to_add(1).key(), "x-second");
    ASSERT_EQ(proto.request_headers_to_add_size(), 1);
    ASSERT_EQ(proto.request_headers_to_add(0).value(), "allowed");
    ASSERT_EQ(proto.raw_body(), source.raw_body_);
    ASSERT_TRUE(proto.quota().requests() == 9 && !proto.quota().has_valid_until());
    const auto& fields = proto.dynamic_metadata().fields();
    ASSERT_EQ(fields.at("null").kind_case(), google::protobuf::Value::kNullValue);
    ASSERT_EQ(fields.at("number").number_value(), 3.25);
    ASSERT_EQ(fields.at("bool").kind_case(), google::protobuf::Value::kBoolValue);
    ASSERT_TRUE(fields.at("empty-object").has_struct_value());
    ASSERT_TRUE(fields.at("empty-list").has_list_value());
    ASSERT_EQ(fields.at("nested").struct_value().fields().at("items").list_value().values_size(), 3);

    const auto native = FromProto(proto);
    ASSERT_EQ(native.raw_body_, source.raw_body_);
    ASSERT_EQ(native.statuses_.size(), 2u);
    ASSERT_TRUE(native.statuses_[0].current_limit_);
    ASSERT_TRUE(native.quota_);
    ASSERT_TRUE(native.dynamic_metadata_);
    ASSERT_EQ(native.statuses_[0].current_limit_->unit_, Response::RateLimit::Unit::WEEK);
    ASSERT_EQ(native.quota_->id_, "overall-quota");
    ASSERT_TRUE(native.dynamic_metadata_->at("null").is_null());
    ASSERT_EQ(native.dynamic_metadata_->at("string").get<std::string>(), "hello");
    // Compare messages, not serialized bytes: metadata maps have no wire order.
    ASSERT_TRUE(google::protobuf::util::MessageDifferencer::Equals(proto, ToProto(native)));
}

TEST(GrpcResponseConversionTest, ReusableHelpers) {
    for (int unit : {0, 1, 2, 3, 4, 5, 6, 7, 99}) {
        Proto::RateLimit proto;
        proto.set_unit(static_cast<rlc::GrpcRateLimitUnit>(unit));
        ASSERT_EQ(static_cast<int>(FromProto(proto).unit_), unit);
        ASSERT_EQ(static_cast<int>(ToProto(FromProto(proto)).unit()), unit);
    }
    for (int code : {0, 1, 2, 99}) {
        rlc::GrpcRateLimitDescriptorStatus status;
        status.set_code(static_cast<Proto::Code>(code));
        ASSERT_EQ(static_cast<int>(FromProto(status).code_), code);
        ASSERT_EQ(static_cast<int>(ToProto(FromProto(status)).code()), code);
        Proto response;
        response.set_overall_code(static_cast<Proto::Code>(code));
        ASSERT_EQ(static_cast<int>(ToProto(FromProto(response)).overall_code()), code);
    }
    Response::Duration duration{-10, -123};
    ASSERT_EQ(FromProto(ToProto(duration)).seconds_, -10);
    ASSERT_EQ(FromProto(ToProto(duration)).nanos_, -123);
    Response::Timestamp timestamp{-10, 123};
    ASSERT_EQ(FromProto(ToProto(timestamp)).seconds_, -10);
    ASSERT_EQ(FromProto(ToProto(timestamp)).nanos_, 123);
}

TEST(GrpcResponseConversionTest, JsonMetadata) {
    using namespace rlc::grpc_conversion;
    google::protobuf::Value unset;
    ASSERT_TRUE(FromProto(unset).is_null());
    ASSERT_EQ(ToProtoValue(FromProto(unset)).kind_case(), google::protobuf::Value::kNullValue);
    ASSERT_EQ(ToProtoValue(Json(-42)).number_value(), -42.0);
    ASSERT_EQ(ToProtoValue(Json(uint64_t{123})).number_value(), 123.0);
    ASSERT_EQ(ToProtoList(Json::array()).values_size(), 0);
    EXPECT_THROW(ToProtoStruct(Json::array()), std::invalid_argument);
    EXPECT_THROW(ToProtoList(Json::object()), std::invalid_argument);
    EXPECT_THROW(ToProtoValue(Json(std::numeric_limits<double>::infinity())), std::invalid_argument);
    Response response;
    response.dynamic_metadata_ = Json(nullptr);
    EXPECT_THROW(ToProto(response), std::invalid_argument);
}

} // namespace
