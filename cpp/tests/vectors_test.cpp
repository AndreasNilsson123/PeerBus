// Checks the shared test vectors in interop/vectors.
#include <fstream>
#include <iterator>
#include <string>

#include <google/protobuf/text_format.h>
#include <google/protobuf/util/message_differencer.h>
#include <gtest/gtest.h>

#include "peerbus/v1/envelope.pb.h"

namespace {

using google::protobuf::util::MessageDifferencer;

std::string read_file(const std::string& name) {
    std::ifstream file(std::string(PEERBUS_VECTOR_DIR) + "/" + name, std::ios::binary);
    EXPECT_TRUE(file.is_open()) << "cannot open " << name;
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

class VectorTest : public ::testing::TestWithParam<const char*> {};

TEST_P(VectorTest, ReadsAndReproducesTheEnvelope) {
    const std::string name = GetParam();

    peerbus::v1::Envelope expected;
    ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(read_file(name + ".textproto"),
                                                              &expected));

    peerbus::v1::Envelope decoded;
    ASSERT_TRUE(decoded.ParseFromString(read_file(name + ".bin")));
    EXPECT_TRUE(MessageDifferencer::Equals(decoded, expected)) << decoded.DebugString();

    peerbus::v1::Envelope reproduced;
    ASSERT_TRUE(reproduced.ParseFromString(expected.SerializeAsString()));
    EXPECT_TRUE(MessageDifferencer::Equals(reproduced, decoded));
}

INSTANTIATE_TEST_SUITE_P(Envelopes, VectorTest,
                         ::testing::Values("event", "request", "reply", "reply-error", "work"));

}  // namespace
