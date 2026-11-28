// Checks that code generation and the dependencies work together.
#include <string>

#include <gtest/gtest.h>
#include <zmq.hpp>

#include "peerbus/protocol.hpp"
#include "peerbus/v1/envelope.pb.h"

TEST(Smoke, EnvelopeCrossesAZeroMqSocket) {
    zmq::context_t context;
    zmq::socket_t receiver(context, zmq::socket_type::pair);
    zmq::socket_t sender(context, zmq::socket_type::pair);
    receiver.bind("inproc://smoke");
    sender.connect("inproc://smoke");

    peerbus::v1::Envelope sent;
    sent.set_protocol_version(peerbus::kProtocolVersion);
    sent.set_kind(peerbus::v1::KIND_REQUEST);
    sent.set_subject("quote.get");
    sender.send(zmq::buffer(sent.SerializeAsString()), zmq::send_flags::none);

    zmq::message_t frame;
    ASSERT_TRUE(receiver.recv(frame, zmq::recv_flags::none).has_value());

    peerbus::v1::Envelope received;
    ASSERT_TRUE(received.ParseFromString(frame.to_string()));
    EXPECT_EQ(received.protocol_version(), peerbus::kProtocolVersion);
    EXPECT_EQ(received.kind(), peerbus::v1::KIND_REQUEST);
    EXPECT_EQ(received.subject(), "quote.get");
}
