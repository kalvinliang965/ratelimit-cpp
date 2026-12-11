#include "grpc_service.h"
#include "grpc_conversion.h"

namespace rlc {

namespace {

} // inner namespace

grpc::Status GrpcService::ShouldRateLimit(
    grpc::ServerContext* context,
    const GrpcRateLimitRequest* grpc_request,
    GrpcRateLimitResponse* grpc_response
) {

    const RateLimitRequest request = rlc::grpc_conversion::FromProto(grpc_request);
    RateLimitResponse response;

    RateLimitStatus status = implementation_.ShouldRateLimit(
	&request,
	&response
    );

    grpc::Status grpc_status = rlc::grpc_conversion::ToProto(status);

    if (status.code() != RateLimitStatusCode::OK) {
	return grpc_status;
    }

    *grpc_response = rlc::grpc_conversion::ToProto(response);
    return grpc_status;
}

} // rlc namespace
