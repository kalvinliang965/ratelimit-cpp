#ifndef  GRPC_SERVICE_H
#define  GRPC_SERVICE_H

#include "service.h"
#include "grpc_types.h"
#include "envoy/service/ratelimit/v3/rls.grpc.pb.h"

#include <grpcpp/grpcpp.h>

namespace rlc {

class GrpcService final: public GrpcRateLimitService::Service {
private:
	rlc::Service& implementation_;

public:
	explicit GrpcService(rlc::Service& implementation) 
		:implementation_(implementation) {}

	grpc::Status ShouldRateLimit(
	    grpc::ServerContext* context,
	    const GrpcRateLimitRequest* request,
	    GrpcRateLimitResponse* response
	) override;
};

} // namespace

#endif 
