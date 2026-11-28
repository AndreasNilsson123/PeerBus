#include <chrono>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "peerbus/protocol.hpp"
#include "peerbus/request_server.hpp"
#include "peerbus/v1/envelope.pb.h"

namespace {

using namespace std::chrono_literals;

peerbus::Message echo_or_throw(const peerbus::Message& request) {
    if (request.payload == "throw") {
        throw std::runtime_error("handler broke");
    }
    return request;
}

class RequestServerTest : public ::testing::Test {
protected:
    RequestServerTest() {
        client_.set(zmq::sockopt::linger, 0);
        client_.set(zmq::sockopt::rcvtimeo, 1000);
        client_.connect(server_.endpoint());
    }

    static peerbus::v1::Envelope make_request(const std::string& operation) {
        peerbus::v1::Envelope envelope;
        envelope.set_protocol_version(peerbus::kProtocolVersion);
        envelope.set_kind(peerbus::v1::KIND_REQUEST);
        envelope.set_id(7);
        envelope.set_subject(operation);
        envelope.set_content_type("text/plain");
        return envelope;
    }

    void send(const peerbus::v1::Envelope& envelope, const std::string& payload) {
        const std::string bytes = envelope.SerializeAsString();
        client_.send(zmq::buffer(bytes), zmq::send_flags::sndmore);
        client_.send(zmq::buffer(payload), zmq::send_flags::none);
    }

    void receive(peerbus::v1::Envelope& envelope, std::string& payload) {
        std::vector<zmq::message_t> frames;
        ASSERT_TRUE(zmq::recv_multipart(client_, std::back_inserter(frames)).has_value());
        ASSERT_EQ(frames.size(), 2u);
        ASSERT_TRUE(envelope.ParseFromString(frames[0].to_string()));
        payload = frames[1].to_string();
    }

    zmq::context_t context_;
    peerbus::RequestServer server_{context_, "inproc://request-server", "echo-server", "echo",
                                   echo_or_throw};
    zmq::socket_t client_{context_, zmq::socket_type::dealer};
};

TEST_F(RequestServerTest, RepliesToARequest) {
    send(make_request("echo"), "hello");
    ASSERT_TRUE(server_.poll_once(1000ms));

    peerbus::v1::Envelope reply;
    std::string payload;
    ASSERT_NO_FATAL_FAILURE(receive(reply, payload));
    EXPECT_EQ(reply.protocol_version(), peerbus::kProtocolVersion);
    EXPECT_EQ(reply.kind(), peerbus::v1::KIND_REPLY);
    EXPECT_EQ(reply.id(), 7u);
    EXPECT_EQ(reply.source_service(), "echo-server");
    EXPECT_EQ(reply.source_instance().size(), 32u);
    EXPECT_EQ(reply.subject(), "echo");
    EXPECT_EQ(reply.content_type(), "text/plain");
    EXPECT_FALSE(reply.has_error());
    EXPECT_EQ(payload, "hello");
}

TEST_F(RequestServerTest, ReportsAnUnknownOperation) {
    send(make_request("missing"), "");
    ASSERT_TRUE(server_.poll_once(1000ms));

    peerbus::v1::Envelope reply;
    std::string payload;
    ASSERT_NO_FATAL_FAILURE(receive(reply, payload));
    EXPECT_EQ(reply.error().code(), peerbus::v1::ERROR_CODE_NOT_FOUND);
}

TEST_F(RequestServerTest, ReportsAHandlerFailure) {
    send(make_request("echo"), "throw");
    ASSERT_TRUE(server_.poll_once(1000ms));

    peerbus::v1::Envelope reply;
    std::string payload;
    ASSERT_NO_FATAL_FAILURE(receive(reply, payload));
    EXPECT_EQ(reply.error().code(), peerbus::v1::ERROR_CODE_HANDLER_FAILED);
    EXPECT_EQ(reply.error().message(), "handler broke");
}

TEST_F(RequestServerTest, DropsInvalidMessages) {
    // One frame instead of two.
    client_.send(zmq::str_buffer("lonely"), zmq::send_flags::none);
    // An envelope that does not parse.
    client_.send(zmq::str_buffer("\xff\xff\xff"), zmq::send_flags::sndmore);
    client_.send(zmq::str_buffer(""), zmq::send_flags::none);
    // An unknown protocol version.
    auto wrong_version = make_request("echo");
    wrong_version.set_protocol_version(peerbus::kProtocolVersion + 1);
    send(wrong_version, "");
    // Not a request.
    auto wrong_kind = make_request("echo");
    wrong_kind.set_kind(peerbus::v1::KIND_EVENT);
    send(wrong_kind, "");

    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(server_.poll_once(1000ms));
    }

    zmq::message_t frame;
    client_.set(zmq::sockopt::rcvtimeo, 100);
    EXPECT_FALSE(client_.recv(frame).has_value());
}

TEST_F(RequestServerTest, ReturnsFalseWhenNothingArrives) {
    EXPECT_FALSE(server_.poll_once(10ms));
}

}  // namespace
