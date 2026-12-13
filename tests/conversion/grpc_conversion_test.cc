#include <cstdint>
#include <string>

#include <gtest/gtest.h>

#include "grpc_conversion.h"
#include "types.h"


namespace {

using rlc::RateLimitRequest;
using rlc::RateLimitDescriptor;
using rlc::RateLimitUnit;

using rlc::grpc_conversion::FromProto;
using rlc::grpc_conversion::ToProto;

class GrpcRequestConversionTest: public ::testing::Test {
protected:
    rlc::GrpcRateLimitRequest request;
    RateLimitRequest converted;
    rlc::GrpcRateLimitRequest restored; 
    void SetUp() override {
	    request.set_domain("messaging");
	    request.set_hits_addend(3);

	    auto* first = request.add_descriptors();
	    auto* entry = first->add_entries();
	    entry->set_key("message_type");
	    entry->set_value("marketing");
	    entry = first->add_entries();
	    entry->set_key("to_number");
	    entry->set_value("12345");
	    first->mutable_limit()->set_requests_per_unit(5);
	    first->mutable_limit()->set_unit(envoy::type::v3::DAY);
	    first->mutable_hits_addend()->set_value(0);
	    first->set_is_negative_hits(true);

	    // A second descriptor deliberately leaves both optional fields absent.
	    auto* second = request.add_descriptors();
	    entry = second->add_entries();
	    entry->set_key("user");
	    entry->set_value("alice");

	    converted = FromProto(request);
            restored = ToProto(converted);
    }

}; // GrpcRequestConversionTest

} // inner namespace 

TEST_F(GrpcRequestConversionTest, PreservePresentFields) {
    ASSERT_EQ(converted.descriptors_size(), 2);
    const auto& descriptor = converted.descriptors(0);

    ASSERT_TRUE(descriptor.has_limit());
    EXPECT_EQ(descriptor.limit().requests_per_unit(), 5);
    EXPECT_EQ(descriptor.limit().unit(), RateLimitUnit::DAY);

    ASSERT_TRUE(descriptor.has_hits_addend());
    EXPECT_EQ(descriptor.hits_addend().value(), 0);

    EXPECT_TRUE(descriptor.is_negative_hits());
}

TEST_F(GrpcRequestConversionTest, PreservesAbsentFields) {
    ASSERT_EQ(converted.descriptors_size(), 2);

    const auto& descriptor = converted.descriptors(1);

    EXPECT_FALSE(descriptor.has_limit());
    EXPECT_FALSE(descriptor.has_hits_addend());
    EXPECT_FALSE(descriptor.is_negative_hits());
}

TEST_F(GrpcRequestConversionTest, FromProtoPreservesFields) {
    ASSERT_EQ(converted.descriptors_.size(), 2u);

    // First descriptor: optional fields present.
    const auto& a = converted.descriptors(0);

    ASSERT_EQ(a.entries_.size(), 2u);
    EXPECT_EQ(a.entries_[0].key_, "message_type");
    EXPECT_EQ(a.entries_[0].value_, "marketing");
    EXPECT_EQ(a.entries_[1].key_, "to_number");
    EXPECT_EQ(a.entries_[1].value_, "12345");

    ASSERT_TRUE(a.limit_.has_value());
    EXPECT_EQ(a.limit_->requests_per_unit_, 5u);
    EXPECT_EQ(a.limit_->unit_, RateLimitUnit::DAY);

    ASSERT_TRUE(a.hits_addend_.has_value());
    EXPECT_EQ(*a.hits_addend_, 0u);

    EXPECT_TRUE(a.is_negative_hits_);

    // Second descriptor: optional fields absent.
    const auto& b = converted.descriptors_[1];

    ASSERT_EQ(b.entries_.size(), 1u);

    EXPECT_EQ(b.entries_[0].key_, "user");
    EXPECT_EQ(b.entries_[0].value_, "alice");

    EXPECT_FALSE(b.limit_.has_value());
    EXPECT_FALSE(b.hits_addend_.has_value());
    EXPECT_FALSE(b.is_negative_hits_);
}


// Build a native request directly, including an explicitly present default
// override and a count that would be truncated if converted through uint32.
TEST_F(GrpcRequestConversionTest, RequestRoundTrip) {
    const auto round_trip = ToProto(converted);

    EXPECT_EQ(
        round_trip.SerializeAsString(),
        request.SerializeAsString()
    );

    ASSERT_EQ(round_trip.descriptors_size(), 2);

    const auto& a = round_trip.descriptors(0);

    EXPECT_TRUE(a.has_limit());

    ASSERT_TRUE(a.has_hits_addend());
    EXPECT_EQ(a.hits_addend().value(), 0u);

    const auto& b = round_trip.descriptors(1);

    EXPECT_FALSE(b.has_limit());
    EXPECT_FALSE(b.has_hits_addend());
}

TEST_F(GrpcRequestConversionTest, PopulatedRequestPointer) {
    const auto result = FromProto(&request);

    EXPECT_EQ(result.domain(), "messaging");
    EXPECT_EQ(result.hits_addend(), 3u);
    EXPECT_EQ(result.descriptors_size(), 2);
}

TEST_F(GrpcRequestConversionTest, PointerReferenceEquivalence) {
    const auto from_pointer = FromProto(&request);
    const auto from_reference = FromProto(request);

    EXPECT_EQ(
        ToProto(from_pointer).SerializeAsString(),
        ToProto(from_reference).SerializeAsString()
    );
}

TEST(GrpcConversionTest, EmptyDescriptorFromGrpc) {
    const auto empty = FromProto(rlc::GrpcRateLimitDescriptor{});

    EXPECT_TRUE(empty.entries().empty());
    EXPECT_FALSE(empty.has_limit()); 
    EXPECT_FALSE(empty.has_hits_addend());
    EXPECT_FALSE(empty.is_negative_hits());

    std::string bytes;
    ASSERT_TRUE(ToProto(empty).SerializeToString(&bytes));
    EXPECT_TRUE(bytes.empty());

}

// Test independently of request conversion, including every declared unit
// and an unknown proto3 enum value that must survive conversion unchanged.
TEST(GrpcConversionTest, VariedConversionUnit) {
    for (int unit : {0, 1, 2, 3, 4, 5, 6, 99}) {
        SCOPED_TRACE("Rate limit unit: " + std::to_string(unit));

        RateLimitDescriptor native;
        native.entries_ = {
            {"message_type", "marketing"},
            {"to_number", "12345"}
        };
        native.limit_ = RateLimitDescriptor::Override{
            5, static_cast<RateLimitUnit>(unit)
        };
        native.hits_addend_ = uint64_t{1} << 40;
        native.is_negative_hits_ = true;

        const auto proto = ToProto(native);

        ASSERT_EQ(proto.entries_size(), 2);

        EXPECT_EQ(proto.entries(0).key(), "message_type");
        EXPECT_EQ(proto.entries(0).value(), "marketing");
        EXPECT_EQ(proto.entries(1).key(), "to_number");
        EXPECT_EQ(proto.entries(1).value(), "12345");

        ASSERT_TRUE(proto.has_limit());
        EXPECT_EQ(proto.limit().requests_per_unit(), 5u);
        EXPECT_EQ(static_cast<int>(proto.limit().unit()), unit);

        ASSERT_TRUE(proto.has_hits_addend());
        EXPECT_EQ(proto.hits_addend().value(), uint64_t{1} << 40);
        EXPECT_TRUE(proto.is_negative_hits());

        const auto restored = FromProto(proto);

        ASSERT_EQ(restored.entries_size(), 2);

        EXPECT_EQ(restored.entries(0).key(), "message_type");
        EXPECT_EQ(restored.entries(0).value(), "marketing");
        EXPECT_EQ(restored.entries(1).key(), "to_number");
        EXPECT_EQ(restored.entries(1).value(), "12345");

        ASSERT_TRUE(restored.has_limit());
        EXPECT_EQ(restored.limit().requests_per_unit(), 5u);
        EXPECT_EQ(static_cast<int>(restored.limit().unit()), unit);

        ASSERT_TRUE(restored.has_hits_addend());
        EXPECT_EQ(restored.hits_addend().value(), uint64_t{1} << 40);

        EXPECT_TRUE(restored.is_negative_hits());
    }
}

TEST(GrpcConversionTest, DescriptorZeroLimitCase) {
    rlc::GrpcRateLimitDescriptor present_zero;
    present_zero.mutable_limit();
    present_zero.mutable_hits_addend()->set_value(0);

    const auto native_zero = FromProto(present_zero);
    ASSERT_TRUE(native_zero.has_limit());
    EXPECT_TRUE(native_zero.limit().requests_per_unit() == 0);

    ASSERT_TRUE(native_zero.has_hits_addend());
    EXPECT_TRUE(native_zero.hits_addend().value() == 0);

    const auto proto_zero = ToProto(native_zero);
    ASSERT_TRUE(proto_zero.has_limit());
    EXPECT_TRUE(proto_zero.has_hits_addend());
    EXPECT_TRUE(proto_zero.SerializeAsString() == present_zero.SerializeAsString());
}

TEST(GrpcConversionTest, NativeRequestToProto) {
    RateLimitRequest native;
    native.domain_ = "native";
    native.hits_addend_ = 2;

    RateLimitDescriptor descriptor;
    descriptor.entries_.push_back({"user", "bob"});
    descriptor.limit_ = RateLimitDescriptor::Override{};
    descriptor.hits_addend_ = uint64_t{1} << 40;

    native.descriptors_.push_back(descriptor);

    const auto proto = ToProto(native);

    EXPECT_EQ(proto.domain(), "native");
    EXPECT_EQ(proto.hits_addend(), 2u);

    ASSERT_EQ(proto.descriptors_size(), 1);

    const auto& output = proto.descriptors(0);

    ASSERT_EQ(output.entries_size(), 1);
    EXPECT_EQ(output.entries(0).key(), "user");
    EXPECT_EQ(output.entries(0).value(), "bob");

    ASSERT_TRUE(output.has_limit());
    EXPECT_EQ(output.limit().requests_per_unit(), 0u);
    EXPECT_EQ(output.limit().unit(), envoy::type::v3::UNKNOWN);

    ASSERT_TRUE(output.has_hits_addend());
    EXPECT_EQ(output.hits_addend().value(), uint64_t{1} << 40);

    EXPECT_FALSE(output.is_negative_hits());
}

TEST(GrpcConversionTest, EmptyRequestPointer) {
    const rlc::GrpcRateLimitRequest request;

    const auto converted = FromProto(&request);

    EXPECT_TRUE(converted.domain().empty());
    EXPECT_EQ(converted.hits_addend(), 0u);
    EXPECT_EQ(converted.descriptors_size(), 0);
}

#ifndef NDEBUG
TEST(GrpcConversionDeathTest, NullRequestPointer) {
    const rlc::GrpcRateLimitRequest* request = nullptr;

    EXPECT_DEATH(FromProto(request), "request");
}
#endif
