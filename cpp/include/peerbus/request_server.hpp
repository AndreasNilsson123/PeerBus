#pragma once

#include <chrono>
#include <functional>
#include <string>

#include <zmq.hpp>

namespace peerbus {

// A payload and the type that describes it.
struct Message {
    std::string content_type;
    std::string payload;
};

// Answers requests for one operation on a fixed address.
//
// Like the ZeroMQ socket it owns, a server must be used from one thread at a
// time. Milestone M2 replaces this class with a node.
class RequestServer {
public:
    // Returns the reply. An exception is reported to the caller as
    // HANDLER_FAILED, with the exception's text.
    using Handler = std::function<Message(const Message& request)>;

    // Binds to `address`, such as "tcp://127.0.0.1:5555". A port of "*" picks
    // a free one.
    RequestServer(zmq::context_t& context, const std::string& address, std::string service,
                  std::string operation, Handler handler);

    // The address actually bound.
    std::string endpoint() const;

    // Waits up to `timeout` for a message and handles it. Returns false if none
    // arrived. Messages that are not valid requests are dropped.
    bool poll_once(std::chrono::milliseconds timeout);

private:
    mutable zmq::socket_t socket_;
    std::string service_;
    std::string instance_;
    std::string operation_;
    Handler handler_;
};

}  // namespace peerbus
