#pragma once

#include "types.h"
#include <nlohmann/json.hpp>

namespace rlc {
// The xRPC request format uses numeric hit counts and symbolic limit units.
// Absent descriptor overrides and hit counts are omitted on output.
RateLimitRequest MakeRequestFromJson(const nlohmann::json& document);
nlohmann::json MakeJsonFromRequest(const RateLimitRequest& request);
}
