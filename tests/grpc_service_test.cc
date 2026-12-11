#include <gtest/gtest.h>

#include "grpc_service.h"
#include "grpc_types.h"
#include "service.h"
#include "config.h"

namespace {

class GrpcServiceTest : public ::testing::Test {
protected:
    rlc::Service implementation;
    rlc::GrpcService grpc_service{implementation};

    void SetUp() override {
        auto config = rlc::Config::load({
            {"test.yaml", R"(
domain: messaging
descriptors:
  - key: message_type
    value: marketing
    rate_limit:
      unit: minute
      requests_per_unit: 5
)"}
        });

        ASSERT_NE(config, nullptr);
        ASSERT_FALSE(config->empty());

        implementation.setConfig(config);
    }
};

TEST_F(GrpcServiceTest, ValidRequest) {
    grpc::ServerContext context;
    rlc::GrpcRateLimitRequest request;
    rlc::GrpcRateLimitResponse response;

    request.set_domain("messaging");
    request.set_hits_addend(1);

    auto* descriptor = request.add_descriptors();
    auto* entry = descriptor->add_entries();

    entry->set_key("message_type");
    entry->set_value("marketing");

    const auto status = grpc_service.ShouldRateLimit(
        &context,
        &request,
        &response
    );

    ASSERT_TRUE(status.ok()) << status.error_message();

    EXPECT_EQ(
        response.overall_code(),
        rlc::GrpcRateLimitResponse::OK
    );
}

} // namespace
