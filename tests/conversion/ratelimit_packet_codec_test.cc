#include "ratelimit_packet_codec.h"
#include "dpo_socket_packet.h"

#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

namespace {
using namespace ratelimit_packet_codec;

TEST(PacketCodecTest, RequestLayoutFallbackAndCapacity) {
    rlc::RateLimitRequest request;
    request.domain_ = std::string(16, 'd');
    rlc::RateLimitDescriptor descriptor;
    descriptor.entries_.emplace_back(std::string(16, 'k'), std::string("a\0b", 3));
    descriptor.limit_.emplace(0x12345678, rlc::RateLimitUnit::MINUTE);
    request.descriptors_.push_back(descriptor);
    const auto packet = encode_request_packet(request, 0x1234, 0x5678, 1, 1500);
    ASSERT_GE(packet.size(), dpo_socket::kHeaderSize);
    EXPECT_EQ(packet[14], 0x34);
    EXPECT_EQ(packet[15], 0x12);
    EXPECT_EQ(packet[22], 0x78);
    EXPECT_EQ(packet[32], 1);
    EXPECT_EQ(packet[33], 16);
    EXPECT_EQ(packet[50], 16);
    EXPECT_EQ(packet[67], 3);
    EXPECT_EQ(packet[68], 'a');
    EXPECT_EQ(packet[69], 0);
    EXPECT_EQ(packet[70], 'b');
    EXPECT_EQ(packet[85], 0x78);
    EXPECT_EQ(packet[88], 0x12);
    auto fallback = request;
    fallback.domain_.push_back('x');
    EXPECT_EQ(encode_request_packet(fallback, 0, 0, 1, 1500).at(32), 0);
    EXPECT_THROW(encode_request_packet(request, 0, 0, 1, packet.size() - 1), std::runtime_error);
}

// Construct the reply independently of the packet encoder.
xrpc_conversion::Bytes Reply() {
    auto reply = xrpc_conversion::Bytes(dpo_socket::kHeaderSize, 0);
    reply[0] = 1;
    reply[14] = 0x34;
    reply[15] = 0x12;
    reply[22] = 0x78;
    reply[23] = 0x56;
    reply[31] = 2;
    reply[89] = 1;
    reply[90] = 2;
    reply[91] = 1;
    reply[92] = 'n';
    reply[108] = 5;
    reply[112] = 2;
    reply[117] = 12;
    return reply;
}

TEST(PacketCodecTest, FastResponseWithAndWithoutPayload) {
    auto reply = Reply();
    const auto decoded = decode_response_packet(reply.data(), reply.size(), 0x1234, 0x5678, 1500);
    EXPECT_EQ(decoded.statuses_.at(0).current_limit().name(), "n");
    reply.push_back(0);
    const auto with_payload = decode_response_packet(reply.data(), reply.size(), 0x1234, 0x5678, 1500);
    EXPECT_EQ(with_payload.statuses_.at(0).current_limit().name(), "n");
}

TEST(PacketCodecTest, RejectsMalformedOrMismatchedReply) {
    auto reply = Reply();
    EXPECT_THROW(decode_response_packet(reply.data(), reply.size() - 1, 0x1234, 0x5678, 1500),
                 std::runtime_error);
    EXPECT_THROW(decode_response_packet(reply.data(), reply.size(), 0x1235, 0x5678, 1500),
                 std::runtime_error);
    EXPECT_THROW(decode_response_packet(reply.data(), reply.size(), 0x1234, 0x5678, reply.size() - 1),
                 std::runtime_error);
    reply[0] = 0;
    EXPECT_THROW(decode_response_packet(reply.data(), reply.size(), 0x1234, 0x5678, 1500),
                 std::runtime_error);
    reply[0] = 1;
    reply[89] = 2;
    EXPECT_THROW(decode_response_packet(reply.data(), reply.size(), 0x1234, 0x5678, 1500),
                 std::runtime_error);
    reply[89] = 1;
    reply[91] = 17;
    EXPECT_THROW(decode_response_packet(reply.data(), reply.size(), 0x1234, 0x5678, 1500),
                 std::runtime_error);
}

} // namespace
