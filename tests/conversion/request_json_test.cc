#include "request_json.h"

#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using nlohmann::json;
using rlc::MakeJsonFromRequest;
using rlc::MakeRequestFromJson;

TEST(RequestJsonTest, EmptyRequestAndDefaultHits) {
    const json expected = {{"domain", ""}, {"hits_addend", 0}, {"descriptors", json::array()}};
    EXPECT_EQ(MakeJsonFromRequest(rlc::RateLimitRequest{}), expected);
    auto input = expected;
    input.erase("hits_addend");
    EXPECT_EQ(MakeJsonFromRequest(MakeRequestFromJson(input)), expected);
    input["hits_addend"] = nullptr;
    EXPECT_EQ(MakeJsonFromRequest(MakeRequestFromJson(input)), expected);
}

TEST(RequestJsonTest, PreservesAbsentAndPresentZeroOverrides) {
    const auto input = json::parse(R"({
        "domain":"test", "hits_addend":1, "descriptors":[
            {"entries":[], "hits_addend":null, "limit":null},
            {"entries":[], "hits_addend":0, "is_negative_hits":true,
             "limit":{"requests_per_unit":0, "unit":"UNKNOWN"}}
        ]
    })");
    const auto request = MakeRequestFromJson(input);
    ASSERT_EQ(request.descriptors_size(), 2);
    EXPECT_FALSE(request.descriptors(0).has_hits_addend());
    EXPECT_FALSE(request.descriptors(0).has_limit());
    ASSERT_TRUE(request.descriptors(1).has_hits_addend());
    EXPECT_EQ(*request.descriptors(1).hits_addend(), 0u);
    ASSERT_TRUE(request.descriptors(1).has_limit());
    EXPECT_EQ(request.descriptors(1).limit().unit(), rlc::RateLimitUnit::UNKNOWN);
    EXPECT_TRUE(request.descriptors(1).is_negative_hits());

    auto expected = input;
    expected["descriptors"][0] = {{"entries", json::array()}, {"is_negative_hits", false}};
    EXPECT_EQ(MakeJsonFromRequest(request), expected);
}

TEST(RequestJsonTest, PreservesUnsignedWidths) {
    const auto input = json::parse(R"({
        "domain":"test", "hits_addend":4294967295, "descriptors":[
            {"entries":[], "is_negative_hits":false, "hits_addend":18446744073709551615,
             "limit":{"requests_per_unit":4294967295, "unit":"YEAR"}}
        ]
    })");
    const auto request = MakeRequestFromJson(input);
    EXPECT_EQ(request.hits_addend(), std::numeric_limits<uint32_t>::max());
    const auto& descriptor = request.descriptors(0);
    ASSERT_TRUE(descriptor.has_hits_addend());
    EXPECT_EQ(*descriptor.hits_addend(), std::numeric_limits<uint64_t>::max());
    ASSERT_TRUE(descriptor.has_limit());
    EXPECT_EQ(descriptor.limit().requests_per_unit(), std::numeric_limits<uint32_t>::max());
    EXPECT_EQ(descriptor.limit().unit(), rlc::RateLimitUnit::YEAR);
    EXPECT_EQ(MakeJsonFromRequest(request).dump(), input.dump());
}

TEST(RequestJsonTest, UsesSymbolicRequestUnits) {
    using Unit = rlc::RateLimitUnit;
    const std::pair<Unit, const char*> units[] = {
        {Unit::UNKNOWN, "UNKNOWN"}, {Unit::SECOND, "SECOND"}, {Unit::MINUTE, "MINUTE"},
        {Unit::HOUR, "HOUR"}, {Unit::DAY, "DAY"}, {Unit::MONTH, "MONTH"}, {Unit::YEAR, "YEAR"}
    };
    for (const auto& [unit, name] : units) {
        SCOPED_TRACE(name);
        rlc::RateLimitRequest request;
        request.descriptors_.emplace_back().limit_.emplace(1, unit);
        const auto document = MakeJsonFromRequest(request);
        EXPECT_EQ(document.at("descriptors").at(0).at("limit").at("unit"), name);
        const auto parsed = MakeRequestFromJson(document);
        ASSERT_TRUE(parsed.descriptors(0).has_limit());
        EXPECT_EQ(parsed.descriptors(0).limit().unit(), unit);
    }
}

TEST(RequestJsonTest, RejectsInvalidNumbersAndUnits) {
    auto input = json::parse(R"({
        "domain":"test", "descriptors":[
            {"entries":[], "limit":{"requests_per_unit":1, "unit":"SECOND"}}
        ]
    })");
    for (const auto& value : json::array({-1, 1.5, "1", true, 4294967296ULL})) {
        SCOPED_TRACE(value.dump());
        input["hits_addend"] = value;
        EXPECT_THROW(MakeRequestFromJson(input), std::runtime_error);
        input.erase("hits_addend");
        auto& limit = input["descriptors"][0]["limit"];
        limit["requests_per_unit"] = value;
        EXPECT_THROW(MakeRequestFromJson(input), std::runtime_error);
        limit["requests_per_unit"] = 1;
    }
    for (const auto& value : json::array({-1, 1.5, "1", true, 1e20})) {
        SCOPED_TRACE(value.dump());
        input["descriptors"][0]["hits_addend"] = value;
        EXPECT_THROW(MakeRequestFromJson(input), std::runtime_error);
    }
    input["descriptors"][0].erase("hits_addend");
    input["descriptors"][0]["limit"]["unit"] = "WEEK";
    EXPECT_THROW(MakeRequestFromJson(input), std::runtime_error);
}

TEST(RequestJsonTest, RequiresArraysForDescriptorsAndEntries) {
    json input = {{"domain", "test"}, {"descriptors", json::object()}};
    EXPECT_THROW(MakeRequestFromJson(input), std::runtime_error);
    input["descriptors"] = json::array({{{"entries", json::object()}}});
    EXPECT_THROW(MakeRequestFromJson(input), std::runtime_error);
}

} // namespace
