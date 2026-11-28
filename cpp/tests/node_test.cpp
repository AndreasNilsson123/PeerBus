#include <atomic>
#include <chrono>
#include <future>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "peerbus/node.hpp"
#include "peerbus/protocol.hpp"
#include "peerbus/v1/envelope.pb.h"

namespace {

using namespace std::chrono_literals;
using peerbus::ErrorCode;
using peerbus::LogLevel;
using peerbus::Message;
using peerbus::Node;

// Long enough for a slow build machine. Tests that succeed never wait this long.
constexpr auto kPatience = 10s;

// Handlers that block wait on this. It is released when destroyed, so that a
// failing test does not hang. Declare it after the node whose handlers use it.
class Gate {
public:
    std::shared_future<void> future() const { return future_; }

    void open() { signal_.set_value(); }

private:
    std::promise<void> signal_;
    std::shared_future<void> future_ = signal_.get_future().share();
};

using LogEntries = std::vector<std::pair<LogLevel, std::string>>;

// Collects log messages. Declare it before the node that uses it.
class LogRecorder {
public:
    peerbus::NodeOptions options() {
        peerbus::NodeOptions options;
        options.logger = [this](LogLevel level, const std::string& message) {
            const std::lock_guard<std::mutex> lock(mutex_);
            entries_.emplace_back(level, message);
        };
        return options;
    }

    LogEntries entries() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return entries_;
    }

private:
    mutable std::mutex mutex_;
    LogEntries entries_;
};

ErrorCode remote_error_code(std::future<peerbus::Reply>& result) {
    try {
        result.get();
    } catch (const peerbus::RemoteError& error) {
        return error.code();
    }
    ADD_FAILURE() << "expected a RemoteError";
    return ErrorCode{};
}

void serve_echo(Node& node) {
    node.serve("echo", [](const Message& request) { return request; });
}

class NodeTest : public ::testing::Test {
protected:
    // Starts the server and connects a started client to it.
    void connect() {
        server_.start();
        client_.add_peer("server", server_.endpoint());
        client_.start();
    }

    peerbus::Reply call(const std::string& operation, const std::string& payload = "") {
        return client_.request("server", operation, {"text/plain", payload}, kPatience);
    }

    std::future<peerbus::Reply> call_async(const std::string& operation,
                                           const std::string& payload = "") {
        return client_.request_async("server", operation, {"text/plain", payload}, kPatience);
    }

    Node server_{"server"};
    Node client_{"client"};
};

TEST_F(NodeTest, RepliesToARequest) {
    serve_echo(server_);
    connect();

    const peerbus::Reply reply = call("echo", "hello");

    EXPECT_EQ(reply.payload, "hello");
    EXPECT_EQ(reply.content_type, "text/plain");
    EXPECT_EQ(reply.source_service, "server");
    EXPECT_EQ(reply.source_instance, server_.instance());
    EXPECT_EQ(server_.instance().size(), 32u);
    EXPECT_NE(server_.instance(), client_.instance());
}

TEST_F(NodeTest, MatchesConcurrentRequestsToTheirReplies) {
    serve_echo(server_);
    connect();

    std::vector<std::future<peerbus::Reply>> results;
    for (int i = 0; i < 200; ++i) {
        results.push_back(call_async("echo", std::to_string(i)));
    }
    for (int i = 0; i < 200; ++i) {
        EXPECT_EQ(results[i].get().payload, std::to_string(i));
    }
}

TEST_F(NodeTest, ReportsAnUnknownOperation) {
    serve_echo(server_);
    connect();

    auto result = call_async("missing");

    EXPECT_EQ(remote_error_code(result), ErrorCode::kNotFound);
}

TEST_F(NodeTest, ReportsAHandlerFailure) {
    server_.serve("fail", [](const Message&) -> Message {
        throw std::runtime_error("handler broke");
    });
    connect();

    try {
        call("fail");
        FAIL() << "expected a RemoteError";
    } catch (const peerbus::RemoteError& error) {
        EXPECT_EQ(error.code(), ErrorCode::kHandlerFailed);
        EXPECT_STREQ(error.what(), "handler broke");
    }
}

TEST_F(NodeTest, ReportsAHandlerThatTriesToStopItsNode) {
    server_.serve("stop", [this](const Message&) -> Message {
        server_.stop();
        return {};
    });
    connect();

    auto result = call_async("stop");

    EXPECT_EQ(remote_error_code(result), ErrorCode::kHandlerFailed);
}

TEST(Node, IsBusyWhenItsQueueIsFull) {
    std::promise<void> started;
    std::atomic<int> calls{0};
    Node server("server", {"tcp://127.0.0.1:*", 1});
    Node client("client");
    Gate gate;
    server.serve("wait", [&, released = gate.future()](const Message& request) {
        if (calls++ == 0) {
            started.set_value();
        }
        released.wait();
        return request;
    });
    server.start();
    client.add_peer("server", server.endpoint());
    client.start();

    auto running = client.request_async("server", "wait", {}, kPatience);
    ASSERT_EQ(started.get_future().wait_for(kPatience), std::future_status::ready);
    auto waiting = client.request_async("server", "wait", {}, kPatience);
    auto refused = client.request_async("server", "wait", {}, kPatience);

    EXPECT_EQ(remote_error_code(refused), ErrorCode::kBusy);
    gate.open();
    EXPECT_NO_THROW(running.get());
    EXPECT_NO_THROW(waiting.get());
}

TEST(Node, AcceptsAVeryLongTimeout) {
    Node server("server");
    serve_echo(server);
    server.start();
    Node client("client");
    client.add_peer("server", server.endpoint());
    client.start();

    auto result = client.request_async("server", "echo", {"", "patient"},
                                       std::chrono::milliseconds::max());

    ASSERT_EQ(result.wait_for(kPatience), std::future_status::ready);
    EXPECT_EQ(result.get().payload, "patient");
}

TEST(Node, TimesOutWhenTheReplyIsLate) {
    Node server("server");
    Node client("client");
    Gate gate;
    serve_echo(server);
    server.serve("wait", [released = gate.future()](const Message& request) {
        released.wait();
        return request;
    });
    server.start();
    client.add_peer("server", server.endpoint());
    client.start();
    // Connect first, so that the short timeout below covers only the reply.
    client.request("server", "echo", {}, kPatience);

    EXPECT_THROW(client.request("server", "wait", {}, 200ms), peerbus::RequestTimeoutError);

    gate.open();
    // The late reply is dropped and later requests still work.
    EXPECT_EQ(client.request("server", "echo", {"", "again"}, kPatience).payload, "again");
}

TEST(Node, FailsASentRequestWithATimeoutWhenStopped) {
    std::promise<void> started;
    Node server("server");
    Node client("client");
    Gate gate;
    server.serve("wait", [&, released = gate.future()](const Message& request) {
        started.set_value();
        released.wait();
        return request;
    });
    server.start();
    client.add_peer("server", server.endpoint());
    client.start();

    auto result = client.request_async("server", "wait", {}, kPatience);
    ASSERT_EQ(started.get_future().wait_for(kPatience), std::future_status::ready);
    client.stop();

    EXPECT_THROW(result.get(), peerbus::RequestTimeoutError);
}

TEST(Node, FailsAnUnsentRequestAsUnavailableWhenStopped) {
    Node client("client");
    client.start();

    auto result = client.request_async("server", "echo", {}, kPatience);
    client.stop();

    EXPECT_THROW(result.get(), peerbus::UnavailableError);
}

TEST(Node, IsUnavailableWithoutAPeer) {
    Node client("client");
    client.start();

    EXPECT_THROW(client.request("server", "echo", {}, 100ms), peerbus::UnavailableError);
}

TEST(Node, IsUnavailableWhenNothingListens) {
    std::string address;
    {
        Node server("server");
        server.start();
        address = server.endpoint();
    }
    Node client("client");
    client.add_peer("server", address);
    client.start();

    EXPECT_THROW(client.request("server", "echo", {}, 200ms), peerbus::UnavailableError);
}

TEST(Node, SendsAWaitingRequestToAPeerAddedLater) {
    Node server("server");
    serve_echo(server);
    server.start();
    Node client("client");
    client.start();

    auto result = client.request_async("server", "echo", {"", "early"}, kPatience);
    client.add_peer("server", server.endpoint());

    EXPECT_EQ(result.get().payload, "early");
}

TEST(Node, RotatesBetweenInstances) {
    Node first("server");
    Node second("server");
    Node client("client");
    for (Node* server : {&first, &second}) {
        serve_echo(*server);
        server->start();
        client.add_peer("server", server->endpoint());
    }
    client.start();

    // The instances may connect at different times.
    std::set<std::string> seen;
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (seen.size() < 2 && std::chrono::steady_clock::now() < deadline) {
        seen.insert(client.request("server", "echo", {}, kPatience).source_instance);
    }

    EXPECT_EQ(seen, (std::set<std::string>{first.instance(), second.instance()}));
}

TEST(Node, LetsAHandlerSendARequest) {
    Node backend("backend");
    serve_echo(backend);
    backend.start();

    Node front("front");
    front.add_peer("backend", backend.endpoint());
    front.serve("forward", [&front](const Message& request) {
        const peerbus::Reply reply = front.request("backend", "echo", request, kPatience);
        return Message{reply.content_type, reply.payload};
    });
    front.start();

    Node client("client");
    client.add_peer("front", front.endpoint());
    client.start();

    EXPECT_EQ(client.request("front", "forward", {"", "through"}, kPatience).payload, "through");
}

TEST(Node, RejectsMisuse) {
    Node node("node");
    EXPECT_TRUE(node.endpoint().empty());
    EXPECT_THROW(node.request("server", "echo", {}, 100ms), std::logic_error);
    EXPECT_THROW(node.add_peer("server", "not an address"), zmq::error_t);

    node.start();
    EXPECT_THROW(node.start(), std::logic_error);
    EXPECT_THROW(serve_echo(node), std::logic_error);

    node.stop();
    node.stop();
    EXPECT_THROW(node.start(), std::logic_error);
    EXPECT_THROW(node.add_peer("server", "tcp://127.0.0.1:5555"), std::logic_error);
    EXPECT_THROW(node.request("server", "echo", {}, 100ms), peerbus::UnavailableError);
}

TEST(Node, RejectsInvalidNames) {
    EXPECT_THROW(Node{"Upper"}, std::invalid_argument);
    EXPECT_THROW(Node{""}, std::invalid_argument);

    Node node("good-1.name.2");
    EXPECT_THROW(node.serve("a..b", [](const Message& request) { return request; }),
                 std::invalid_argument);
    EXPECT_THROW(node.add_peer("bad name", "tcp://127.0.0.1:5555"), std::invalid_argument);
    node.start();
    EXPECT_THROW(node.request("bad name", "echo", {}, 100ms), std::invalid_argument);
    EXPECT_THROW(node.request("server", ".echo", {}, 100ms), std::invalid_argument);
}

TEST_F(NodeTest, SendsPayloadsUpToTheDefaultLimit) {
    serve_echo(server_);
    connect();
    const std::string largest(peerbus::kDefaultMaxPayload, 'x');

    EXPECT_EQ(call("echo", largest).payload, largest);
    EXPECT_THROW(call("echo", largest + 'x'), std::invalid_argument);
}

TEST_F(NodeTest, RejectsAContentTypeThatIsNotUtf8) {
    serve_echo(server_);
    connect();

    EXPECT_THROW(client_.request("server", "echo", {"\xff", ""}, kPatience),
                 std::invalid_argument);
}

TEST_F(NodeTest, ReportsAReplyThatCannotBeSent) {
    server_.serve("large", [](const Message&) {
        return Message{"", std::string(peerbus::kDefaultMaxPayload + 1, 'x')};
    });
    server_.serve("mistyped", [](const Message&) { return Message{"\xff", ""}; });
    serve_echo(server_);
    connect();

    for (const char* operation : {"large", "mistyped"}) {
        auto result = call_async(operation);
        EXPECT_EQ(remote_error_code(result), ErrorCode::kHandlerFailed) << operation;
    }
    EXPECT_EQ(call("echo", "alive").payload, "alive");
}

TEST_F(NodeTest, SendsAFailureTextThatIsNotUtf8) {
    server_.serve("fail", [](const Message&) -> Message {
        throw std::runtime_error("bad \xff text");
    });
    connect();

    try {
        call("fail");
        FAIL() << "expected a RemoteError";
    } catch (const peerbus::RemoteError& error) {
        EXPECT_STREQ(error.what(), "bad ? text");
    }
}

TEST(Node, UsesTheConfiguredPayloadLimit) {
    Node server("server");
    serve_echo(server);
    server.start();
    peerbus::NodeOptions options;
    options.max_payload = 4;
    Node client("client", options);
    client.add_peer("server", server.endpoint());
    client.start();

    EXPECT_EQ(client.request("server", "echo", {"", "1234"}, kPatience).payload, "1234");
    EXPECT_THROW(client.request("server", "echo", {"", "12345"}, kPatience),
                 std::invalid_argument);
}

TEST(Node, LogsAHandlerFailure) {
    LogRecorder log;
    Node server("server", log.options());
    server.serve("fail", [](const Message&) -> Message {
        throw std::runtime_error("handler broke");
    });
    server.start();
    Node client("client");
    client.add_peer("server", server.endpoint());
    client.start();

    EXPECT_THROW(client.request("server", "fail", {}, kPatience), peerbus::RemoteError);

    EXPECT_EQ(log.entries(),
              (LogEntries{{LogLevel::kError, "the handler for 'fail' failed: handler broke"}}));
}

TEST(Node, KeepsWorkingWhenTheLoggerThrows) {
    peerbus::NodeOptions options;
    options.logger = [](LogLevel, const std::string&) { throw std::runtime_error("no log"); };
    Node server("server", options);
    serve_echo(server);
    server.serve("fail", [](const Message&) -> Message {
        throw std::runtime_error("handler broke");
    });
    server.start();
    Node client("client");
    client.add_peer("server", server.endpoint());
    client.start();

    EXPECT_THROW(client.request("server", "fail", {}, kPatience), peerbus::RemoteError);
    EXPECT_EQ(client.request("server", "echo", {"", "alive"}, kPatience).payload, "alive");
}

TEST(Node, DropsAndLogsInvalidReplies) {
    zmq::context_t context;
    zmq::socket_t server(context, zmq::socket_type::router);
    server.set(zmq::sockopt::linger, 0);
    server.set(zmq::sockopt::rcvtimeo, 10'000);
    server.bind("tcp://127.0.0.1:*");
    const std::string address = server.get(zmq::sockopt::last_endpoint);

    LogRecorder log;
    Node client("client", log.options());
    client.add_peer("server", address);
    client.start();
    auto result = client.request_async("server", "echo", {}, kPatience);

    std::vector<zmq::message_t> frames;
    ASSERT_TRUE(zmq::recv_multipart(server, std::back_inserter(frames)).has_value());
    ASSERT_EQ(frames.size(), 3u);
    const std::string identity = frames[0].to_string();
    peerbus::v1::Envelope reply;
    ASSERT_TRUE(reply.ParseFromString(frames[1].to_string()));
    reply.set_kind(peerbus::v1::KIND_REPLY);
    const std::string envelope = reply.SerializeAsString();

    server.send(zmq::buffer(identity), zmq::send_flags::sndmore);
    server.send(zmq::str_buffer("lonely"), zmq::send_flags::none);
    server.send(zmq::buffer(identity), zmq::send_flags::sndmore);
    server.send(zmq::buffer(envelope), zmq::send_flags::sndmore);
    server.send(zmq::str_buffer("right"), zmq::send_flags::none);

    ASSERT_EQ(result.wait_for(kPatience), std::future_status::ready);
    EXPECT_EQ(result.get().payload, "right");
    EXPECT_EQ(log.entries(),
              (LogEntries{{LogLevel::kWarning,
                           "dropped a message from " + address + ": wrong number of frames"}}));
}

TEST(Node, DropsInvalidMessages) {
    LogRecorder log;
    Node server("server", log.options());
    serve_echo(server);
    server.start();

    zmq::context_t context;
    zmq::socket_t socket(context, zmq::socket_type::dealer);
    socket.set(zmq::sockopt::linger, 0);
    socket.set(zmq::sockopt::rcvtimeo, 10'000);
    socket.connect(server.endpoint());

    peerbus::v1::Envelope request;
    request.set_protocol_version(peerbus::kProtocolVersion);
    request.set_kind(peerbus::v1::KIND_REQUEST);
    request.set_subject("echo");
    const auto send = [&socket](const peerbus::v1::Envelope& envelope,
                                const std::string& payload) {
        const std::string bytes = envelope.SerializeAsString();
        socket.send(zmq::buffer(bytes), zmq::send_flags::sndmore);
        socket.send(zmq::buffer(payload), zmq::send_flags::none);
    };

    // One frame instead of two.
    socket.send(zmq::str_buffer("lonely"), zmq::send_flags::none);
    // An envelope that does not parse.
    socket.send(zmq::str_buffer("\xff\xff\xff"), zmq::send_flags::sndmore);
    socket.send(zmq::str_buffer(""), zmq::send_flags::none);
    // An unknown protocol version.
    auto wrong_version = request;
    wrong_version.set_protocol_version(peerbus::kProtocolVersion + 1);
    send(wrong_version, "wrong version");
    // Not a request.
    auto wrong_kind = request;
    wrong_kind.set_kind(peerbus::v1::KIND_EVENT);
    send(wrong_kind, "wrong kind");
    send(request, "valid");

    // One connection keeps its order, so the first answer is to the valid one.
    std::vector<zmq::message_t> frames;
    ASSERT_TRUE(zmq::recv_multipart(socket, std::back_inserter(frames)).has_value());
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[1].to_string(), "valid");

    const std::string dropped = "dropped an incoming message: ";
    EXPECT_EQ(log.entries(),
              (LogEntries{
                  {LogLevel::kWarning, dropped + "wrong number of frames"},
                  {LogLevel::kWarning, dropped + "the envelope does not parse"},
                  {LogLevel::kWarning, dropped + "unknown protocol version"},
                  {LogLevel::kWarning, dropped + "unexpected message kind"},
              }));
}

}  // namespace
