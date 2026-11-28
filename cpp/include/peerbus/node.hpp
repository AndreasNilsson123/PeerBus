#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <string>

#include "peerbus/errors.hpp"
#include "peerbus/log.hpp"
#include "peerbus/message.hpp"
#include "peerbus/protocol.hpp"

namespace peerbus {

struct NodeOptions {
    // Where the node accepts requests. A port of "*" picks a free one.
    std::string address = "tcp://127.0.0.1:*";
    // How many requests may wait for the callback thread. Further requests are
    // answered with ErrorCode::kBusy.
    std::size_t queue_capacity = 1000;
    // The largest payload the node sends, in bytes.
    std::size_t max_payload = kDefaultMaxPayload;
    // Receives the node's log messages. Set to nullptr to discard them.
    Logger logger = log_to_stderr;
};

// A member of the mesh. It answers requests and sends them.
//
// A node runs one thread that does all networking and one that runs handlers,
// one at a time.
//
// Call serve(), start() and stop() from the thread that owns the node. The other
// functions may be called from any thread, including from handlers.
//
// Service and operation names are one or more segments separated by '.', each
// made of a-z, 0-9 and '-'. Functions that take a name throw
// std::invalid_argument for any other.
class Node {
public:
    // Returns the reply. An exception is reported to the caller as
    // ErrorCode::kHandlerFailed, with the exception's text. So is a reply that
    // cannot be sent: see request_async().
    using Handler = std::function<Message(const Message& request)>;

    // `service` is the logical name shared by all instances of this program.
    explicit Node(std::string service, NodeOptions options = NodeOptions());

    // Stops the node.
    ~Node();

    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    // Sets the handler for an operation. Must be called before start().
    void serve(const std::string& operation, Handler handler);

    // Adds an instance of `service` that listens on `address`. Throws
    // zmq::error_t if the address is not valid. Discovery will replace this in
    // milestone M5.
    void add_peer(const std::string& service, const std::string& address);

    // Binds the address and starts the threads. A node can be started once.
    void start();

    // Stops the node. Waiting calls fail, and requests that a handler has not
    // started are discarded. Does nothing if the node is not running. Must not
    // be called from a handler.
    void stop();

    // The address actually bound. Empty before start().
    std::string endpoint() const;

    // Identifies this node. Different every time a process starts.
    const std::string& instance() const;

    // Sends a request to one instance of `service`, rotating between them. If
    // none is connected, waits for one until the timeout.
    //
    // The future throws UnavailableError, RequestTimeoutError or RemoteError.
    // The request is never retried. Requires a started node.
    //
    // Throws std::invalid_argument for a payload larger than
    // NodeOptions::max_payload or a content type that is not valid UTF-8.
    std::future<Reply> request_async(const std::string& service, const std::string& operation,
                                     Message message, std::chrono::milliseconds timeout);

    // Like request_async(), but waits for the result. In a handler it delays all
    // other handlers, and a request to this same node cannot be answered.
    Reply request(const std::string& service, const std::string& operation, Message message,
                  std::chrono::milliseconds timeout);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace peerbus
