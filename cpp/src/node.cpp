#include "peerbus/node.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <deque>
#include <exception>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "callback_queue.hpp"
#include "peerbus/protocol.hpp"
#include "peerbus/v1/envelope.pb.h"
#include "text.hpp"

namespace peerbus {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

// The longest timeout the protocol can carry.
constexpr milliseconds kMaxTimeout{(std::numeric_limits<std::uint32_t>::max)()};
// The longest single wait. ZeroMQ takes it as a long, 32 bits on Windows.
constexpr milliseconds kMaxWait{60'000};
// How long closing may wait for replies that are still being sent.
constexpr int kLingerMs = 500;
// Messages read from one socket before the others get a turn.
constexpr int kBatch = 100;
// Every node has its own ZeroMQ context, so the name need not be unique.
constexpr const char* kWakeAddress = "inproc://wake";

// 32 random hexadecimal characters.
std::string make_instance_id() {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::random_device random;
    std::uniform_int_distribution<int> digit(0, 15);

    std::string id(32, '0');
    for (char& c : id) {
        c = kDigits[digit(random)];
    }
    return id;
}

// Returns the frames of one waiting message, or none.
std::vector<zmq::message_t> receive(zmq::socket_t& socket) {
    std::vector<zmq::message_t> frames;
    static_cast<void>(
        zmq::recv_multipart(socket, std::back_inserter(frames), zmq::recv_flags::dontwait));
    return frames;
}

void check_name(const char* what, const std::string& name) {
    if (!detail::is_valid_name(name)) {
        throw std::invalid_argument("invalid " + std::string(what) + " name: '" + name + "'");
    }
}

// Parses a frame as an envelope of the expected kind and a known version.
// Returns why it cannot be used, or nullptr.
const char* parse_envelope(const zmq::message_t& frame, v1::Kind kind, v1::Envelope& envelope) {
    if (!envelope.ParseFromString(frame.to_string())) {
        return "the envelope does not parse";
    }
    if (envelope.protocol_version() != kProtocolVersion) {
        return "unknown protocol version";
    }
    if (envelope.kind() != kind) {
        return "unexpected message kind";
    }
    return nullptr;
}

}  // namespace

class Node::Impl {
public:
    Impl(std::string service, NodeOptions options)
        : service_(std::move(service)),
          instance_(make_instance_id()),
          options_(std::move(options)) {
        check_name("service", service_);
    }

    ~Impl() { stop(); }

    void serve(const std::string& operation, Handler handler) {
        check_name("operation", operation);
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::created) {
            throw std::logic_error("handlers must be set before the node starts");
        }
        handlers_[operation] = std::move(handler);
    }

    void add_peer(const std::string& service, const std::string& address) {
        check_name("service", service);
        // Connecting a throwaway socket reports a bad address to the caller.
        {
            zmq::socket_t probe(context_, zmq::socket_type::dealer);
            probe.set(zmq::sockopt::linger, 0);
            probe.connect(address);
        }
        const bool accepted = post([this, service, address] {
            std::vector<Peer>& peers = services_[service].peers;
            const bool known = std::any_of(peers.begin(), peers.end(), [&](const Peer& peer) {
                return peer.address == address;
            });
            if (!known) {
                peers.push_back(Peer{address, nullptr});
            }
        });
        if (!accepted) {
            throw std::logic_error("the node has stopped");
        }
    }

    void start() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::created) {
            throw std::logic_error("a node can be started once");
        }

        zmq::socket_t router(context_, zmq::socket_type::router);
        router.set(zmq::sockopt::linger, kLingerMs);
        router.bind(options_.address);

        zmq::socket_t wake_receiver(context_, zmq::socket_type::pair);
        wake_receiver.set(zmq::sockopt::linger, 0);
        wake_receiver.bind(kWakeAddress);
        zmq::socket_t wake_sender(context_, zmq::socket_type::pair);
        wake_sender.set(zmq::sockopt::linger, 0);
        wake_sender.connect(kWakeAddress);

        endpoint_ = router.get(zmq::sockopt::last_endpoint);
        router_ = std::move(router);
        wake_receiver_ = std::move(wake_receiver);
        wake_sender_ = std::move(wake_sender);

        callbacks_ = std::make_unique<detail::CallbackQueue>(options_.queue_capacity);
        // The new thread takes over router_, wake_receiver_ and the peers.
        io_thread_ = std::thread([this] { run(); });
        state_ = State::running;
    }

    void stop() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (state_ != State::running) {
                return;
            }
        }
        if (callbacks_->on_callback_thread()) {
            throw std::logic_error("a node cannot be stopped from a handler");
        }

        // Handlers first, so that the last reply can still be sent.
        callbacks_->stop();
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            state_ = State::stopped;
            commands_.push_back([this] { stopping_ = true; });
            wake();
        }
        io_thread_.join();
        wake_sender_.close();
    }

    std::string endpoint() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return endpoint_;
    }

    const std::string& instance() const { return instance_; }

    std::future<Reply> request_async(const std::string& service, const std::string& operation,
                                     Message message, milliseconds timeout) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (state_ == State::created) {
                throw std::logic_error("the node has not been started");
            }
        }
        check_name("service", service);
        check_name("operation", operation);
        check_sendable(message);

        auto pending = std::make_shared<Pending>();
        pending->service = service;
        pending->operation = operation;
        pending->message = std::move(message);
        pending->deadline = Clock::now() + (std::min)(timeout, kMaxTimeout);
        std::future<Reply> result = pending->promise.get_future();

        const std::uint64_t id = next_id_++;
        if (!post([this, id, pending] { pending_.emplace(id, pending); })) {
            pending->promise.set_exception(
                std::make_exception_ptr(UnavailableError("the node has stopped")));
        }
        return result;
    }

private:
    enum class State { created, running, stopped };

    // A request that waits to be sent, or for its reply.
    struct Pending {
        std::string service;
        std::string operation;
        Message message;
        Clock::time_point deadline;
        std::promise<Reply> promise;
        bool sent = false;
    };

    struct Peer {
        std::string address;
        // Created when the first request needs it.
        std::unique_ptr<zmq::socket_t> socket;
    };

    struct Service {
        std::vector<Peer> peers;
        // The peer to try first for the next request.
        std::size_t next = 0;
    };

    // Called from both of the node's threads.
    void log(LogLevel level, const std::string& message) const {
        if (!options_.logger) {
            return;
        }
        try {
            options_.logger(level, message);
        } catch (...) {
            // A failing logger must not stop the node.
        }
    }

    // Throws std::invalid_argument if the message must not be sent.
    void check_sendable(const Message& message) const {
        if (message.payload.size() > options_.max_payload) {
            throw std::invalid_argument(
                "the payload of " + std::to_string(message.payload.size()) +
                " bytes exceeds the limit of " + std::to_string(options_.max_payload));
        }
        if (!detail::is_valid_utf8(message.content_type)) {
            throw std::invalid_argument("the content type is not valid UTF-8");
        }
    }

    // Runs `command` on the I/O thread. Commands posted before start() run when
    // the node starts. Returns false once the node has stopped.
    bool post(std::function<void()> command) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == State::stopped) {
            return false;
        }
        commands_.push_back(std::move(command));
        if (state_ == State::running) {
            wake();
        }
        return true;
    }

    // Requires mutex_. If the send would block, wake-ups are already waiting.
    void wake() {
        static_cast<void>(wake_sender_.send(zmq::message_t(), zmq::send_flags::dontwait));
    }

    // Everything from here to run_handler() runs on the I/O thread.

    void run() {
        while (true) {
            run_commands();
            if (stopping_) {
                break;
            }
            receive_requests();
            receive_replies();
            send_pending();
            expire_pending();
            wait();
        }
        fail_pending();
        services_.clear();
        router_.close();
        wake_receiver_.close();
    }

    void run_commands() {
        zmq::message_t signal;
        while (wake_receiver_.recv(signal, zmq::recv_flags::dontwait)) {
        }
        std::deque<std::function<void()>> commands;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            commands.swap(commands_);
        }
        for (const auto& command : commands) {
            command();
        }
    }

    void receive_requests() {
        for (int i = 0; i < kBatch; ++i) {
            std::vector<zmq::message_t> frames = receive(router_);
            if (frames.empty()) {
                return;
            }
            handle_request(frames);
        }
    }

    // The ROUTER socket puts the sender's identity in front of the two frames.
    void handle_request(const std::vector<zmq::message_t>& frames) {
        v1::Envelope request;
        const char* problem = frames.size() == 3
                                  ? parse_envelope(frames[1], v1::KIND_REQUEST, request)
                                  : "wrong number of frames";
        if (problem != nullptr) {
            log(LogLevel::kWarning, std::string("dropped an incoming message: ") + problem);
            return;
        }
        const std::string identity = frames[0].to_string();

        const auto found = handlers_.find(request.subject());
        if (found == handlers_.end()) {
            send_error(identity, request, v1::ERROR_CODE_NOT_FOUND,
                       "unknown operation: " + request.subject());
            return;
        }

        // handlers_ does not change once the node has started.
        const Handler& handler = found->second;
        Message message{request.content_type(), frames[2].to_string()};
        const bool queued = callbacks_->try_post(
            [this, identity, request, &handler, message = std::move(message)] {
                run_handler(identity, request, handler, message);
            });
        if (!queued) {
            send_error(identity, request, v1::ERROR_CODE_BUSY, "the receiver's queue is full");
        }
    }

    v1::Envelope reply_to(const v1::Envelope& request) const {
        v1::Envelope reply;
        reply.set_protocol_version(kProtocolVersion);
        reply.set_kind(v1::KIND_REPLY);
        reply.set_id(request.id());
        reply.set_source_service(service_);
        reply.set_source_instance(instance_);
        reply.set_subject(request.subject());
        return reply;
    }

    void send_error(const std::string& identity, const v1::Envelope& request, v1::ErrorCode code,
                    const std::string& text) {
        v1::Envelope reply = reply_to(request);
        reply.mutable_error()->set_code(code);
        reply.mutable_error()->set_message(text);
        send_reply(identity, reply.SerializeAsString(), "");
    }

    // A ROUTER socket drops messages it cannot deliver, so this never blocks.
    void send_reply(const std::string& identity, const std::string& envelope,
                    const std::string& payload) {
        router_.send(zmq::buffer(identity), zmq::send_flags::sndmore);
        router_.send(zmq::buffer(envelope), zmq::send_flags::sndmore);
        router_.send(zmq::buffer(payload), zmq::send_flags::none);
    }

    void receive_replies() {
        for (auto& entry : services_) {
            for (Peer& peer : entry.second.peers) {
                if (!peer.socket) {
                    continue;
                }
                for (int i = 0; i < kBatch; ++i) {
                    const std::vector<zmq::message_t> frames = receive(*peer.socket);
                    if (frames.empty()) {
                        break;
                    }
                    handle_reply(frames, peer.address);
                }
            }
        }
    }

    // Replies that arrive after their request has failed are dropped.
    void handle_reply(const std::vector<zmq::message_t>& frames, const std::string& address) {
        v1::Envelope reply;
        const char* problem = frames.size() == 2
                                  ? parse_envelope(frames[0], v1::KIND_REPLY, reply)
                                  : "wrong number of frames";
        if (problem != nullptr) {
            log(LogLevel::kWarning, "dropped a message from " + address + ": " + problem);
            return;
        }
        const auto found = pending_.find(reply.id());
        if (found == pending_.end() || !found->second->sent) {
            return;
        }

        std::promise<Reply>& promise = found->second->promise;
        if (reply.has_error()) {
            promise.set_exception(std::make_exception_ptr(RemoteError(
                static_cast<ErrorCode>(reply.error().code()), reply.error().message())));
        } else {
            promise.set_value(Reply{reply.content_type(), frames[1].to_string(),
                                    reply.source_service(), reply.source_instance()});
        }
        pending_.erase(found);
    }

    // Sends waiting requests in the order they were made.
    void send_pending() {
        const Clock::time_point now = Clock::now();
        for (auto& entry : pending_) {
            Pending& pending = *entry.second;
            if (pending.sent || pending.deadline <= now) {
                continue;
            }
            const auto found = services_.find(pending.service);
            if (found != services_.end()) {
                pending.sent = try_send(found->second, entry.first, pending, now);
            }
        }
    }

    // Sends to the next peer that can take the message.
    bool try_send(Service& service, std::uint64_t id, const Pending& pending,
                  Clock::time_point now) {
        for (Peer& peer : service.peers) {
            if (!peer.socket) {
                peer.socket = connect(peer.address);
            }
        }

        v1::Envelope request;
        request.set_protocol_version(kProtocolVersion);
        request.set_kind(v1::KIND_REQUEST);
        request.set_id(id);
        request.set_source_service(service_);
        request.set_source_instance(instance_);
        request.set_subject(pending.operation);
        request.set_content_type(pending.message.content_type);
        const auto remaining = std::chrono::ceil<milliseconds>(pending.deadline - now);
        request.set_timeout_ms(static_cast<std::uint32_t>(remaining.count()));
        const std::string envelope = request.SerializeAsString();

        const std::size_t count = service.peers.size();
        for (std::size_t offset = 0; offset < count; ++offset) {
            const std::size_t index = (service.next + offset) % count;
            zmq::socket_t& socket = *service.peers[index].socket;
            // Only the first frame can be refused.
            if (!socket.send(zmq::buffer(envelope),
                             zmq::send_flags::sndmore | zmq::send_flags::dontwait)) {
                continue;
            }
            socket.send(zmq::buffer(pending.message.payload), zmq::send_flags::none);
            service.next = (index + 1) % count;
            return true;
        }
        return false;
    }

    std::unique_ptr<zmq::socket_t> connect(const std::string& address) {
        auto socket = std::make_unique<zmq::socket_t>(context_, zmq::socket_type::dealer);
        socket->set(zmq::sockopt::linger, 0);
        // Queue nothing until connected, so that a request that fails with
        // UnavailableError is never delivered later.
        socket->set(zmq::sockopt::immediate, 1);
        socket->connect(address);
        return socket;
    }

    void expire_pending() {
        const Clock::time_point now = Clock::now();
        for (auto it = pending_.begin(); it != pending_.end();) {
            Pending& pending = *it->second;
            if (pending.deadline > now) {
                ++it;
                continue;
            }
            if (pending.sent) {
                fail(pending, RequestTimeoutError("no reply in time"));
            } else {
                fail(pending, UnavailableError("no instance of '" + pending.service +
                                               "' could take the request in time"));
            }
            it = pending_.erase(it);
        }
    }

    void fail_pending() {
        for (auto& entry : pending_) {
            Pending& pending = *entry.second;
            if (pending.sent) {
                fail(pending, RequestTimeoutError("the node stopped before a reply arrived"));
            } else {
                fail(pending, UnavailableError("the node stopped before the request was sent"));
            }
        }
        pending_.clear();
    }

    template <typename Error>
    static void fail(Pending& pending, const Error& error) {
        pending.promise.set_exception(std::make_exception_ptr(error));
    }

    // Sleeps until a socket needs attention or a request expires.
    void wait() {
        std::set<std::string> waiting_to_send;
        Clock::time_point deadline = (Clock::time_point::max)();
        for (const auto& entry : pending_) {
            deadline = (std::min)(deadline, entry.second->deadline);
            if (!entry.second->sent) {
                waiting_to_send.insert(entry.second->service);
            }
        }

        std::vector<zmq::pollitem_t> items;
        items.push_back({wake_receiver_.handle(), 0, ZMQ_POLLIN, 0});
        items.push_back({router_.handle(), 0, ZMQ_POLLIN, 0});
        for (auto& entry : services_) {
            const bool send = waiting_to_send.count(entry.first) > 0;
            const auto events = static_cast<short>(send ? ZMQ_POLLIN | ZMQ_POLLOUT : ZMQ_POLLIN);
            for (Peer& peer : entry.second.peers) {
                if (peer.socket) {
                    items.push_back({peer.socket->handle(), 0, events, 0});
                }
            }
        }

        milliseconds timeout{-1};  // No limit.
        if (deadline != (Clock::time_point::max)()) {
            const auto remaining = std::chrono::ceil<milliseconds>(deadline - Clock::now());
            timeout = std::clamp(remaining, milliseconds{0}, kMaxWait);
        }
        try {
            zmq::poll(items.data(), items.size(), timeout);
        } catch (const zmq::error_t& error) {
            // A signal interrupted the wait. The loop simply runs again.
            if (error.num() != EINTR) {
                throw;
            }
        }
    }

    // Runs on the callback thread.
    void run_handler(const std::string& identity, const v1::Envelope& request,
                     const Handler& handler, const Message& message) {
        v1::Envelope reply = reply_to(request);
        std::string payload;
        const auto failed = [this, &request, &reply](const std::string& text) {
            log(LogLevel::kError, "the handler for '" + request.subject() + "' failed: " + text);
            reply.mutable_error()->set_code(v1::ERROR_CODE_HANDLER_FAILED);
            // An envelope with other bytes could not be parsed.
            reply.mutable_error()->set_message(detail::to_valid_utf8(text));
        };
        try {
            Message result = handler(message);
            check_sendable(result);
            reply.set_content_type(result.content_type);
            payload = std::move(result.payload);
        } catch (const std::exception& error) {
            failed(error.what());
        } catch (...) {
            failed("unknown error");
        }
        post([this, identity, envelope = reply.SerializeAsString(),
              payload = std::move(payload)] { send_reply(identity, envelope, payload); });
    }

    // Declared first, so that it is destroyed after every socket.
    zmq::context_t context_;
    const std::string service_;
    const std::string instance_;
    const NodeOptions options_;
    // Not changed after start().
    std::map<std::string, Handler> handlers_;
    std::atomic<std::uint64_t> next_id_{1};

    // Guards state_, commands_, endpoint_ and wake_sender_.
    mutable std::mutex mutex_;
    State state_ = State::created;
    std::deque<std::function<void()>> commands_;
    std::string endpoint_;
    zmq::socket_t wake_sender_;

    // Used only by the I/O thread once it runs.
    zmq::socket_t router_;
    zmq::socket_t wake_receiver_;
    std::map<std::string, Service> services_;
    std::map<std::uint64_t, std::shared_ptr<Pending>> pending_;
    bool stopping_ = false;

    std::unique_ptr<detail::CallbackQueue> callbacks_;
    std::thread io_thread_;
};

Node::Node(std::string service, NodeOptions options)
    : impl_(std::make_unique<Impl>(std::move(service), std::move(options))) {}

Node::~Node() = default;

void Node::serve(const std::string& operation, Handler handler) {
    impl_->serve(operation, std::move(handler));
}

void Node::add_peer(const std::string& service, const std::string& address) {
    impl_->add_peer(service, address);
}

void Node::start() {
    impl_->start();
}

void Node::stop() {
    impl_->stop();
}

std::string Node::endpoint() const {
    return impl_->endpoint();
}

const std::string& Node::instance() const {
    return impl_->instance();
}

std::future<Reply> Node::request_async(const std::string& service, const std::string& operation,
                                       Message message, std::chrono::milliseconds timeout) {
    return impl_->request_async(service, operation, std::move(message), timeout);
}

Reply Node::request(const std::string& service, const std::string& operation, Message message,
                    std::chrono::milliseconds timeout) {
    return request_async(service, operation, std::move(message), timeout).get();
}

}  // namespace peerbus
