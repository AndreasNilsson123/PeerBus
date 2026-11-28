#include "peerbus/request_server.hpp"

#include <exception>
#include <iterator>
#include <random>
#include <utility>
#include <vector>

#include <zmq_addon.hpp>

#include "peerbus/protocol.hpp"
#include "peerbus/v1/envelope.pb.h"

namespace peerbus {
namespace {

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

}  // namespace

RequestServer::RequestServer(zmq::context_t& context, const std::string& address,
                             std::string service, std::string operation, Handler handler)
    : socket_(context, zmq::socket_type::router),
      service_(std::move(service)),
      instance_(make_instance_id()),
      operation_(std::move(operation)),
      handler_(std::move(handler)) {
    // Do not delay shutdown for replies that cannot be delivered.
    socket_.set(zmq::sockopt::linger, 0);
    socket_.bind(address);
}

std::string RequestServer::endpoint() const {
    return socket_.get(zmq::sockopt::last_endpoint);
}

bool RequestServer::poll_once(std::chrono::milliseconds timeout) {
    zmq::pollitem_t item{socket_.handle(), 0, ZMQ_POLLIN, 0};
    if (zmq::poll(&item, 1, timeout) == 0) {
        return false;
    }

    // The ROUTER socket puts the sender's identity in front of the two frames.
    std::vector<zmq::message_t> frames;
    if (!zmq::recv_multipart(socket_, std::back_inserter(frames), zmq::recv_flags::dontwait)) {
        return false;
    }
    if (frames.size() != 3) {
        return true;
    }

    v1::Envelope request;
    if (!request.ParseFromString(frames[1].to_string()) ||
        request.protocol_version() != kProtocolVersion || request.kind() != v1::KIND_REQUEST) {
        return true;
    }

    v1::Envelope reply;
    reply.set_protocol_version(kProtocolVersion);
    reply.set_kind(v1::KIND_REPLY);
    reply.set_id(request.id());
    reply.set_source_service(service_);
    reply.set_source_instance(instance_);
    reply.set_subject(request.subject());

    std::string payload;
    const auto fail = [&reply](v1::ErrorCode code, const std::string& text) {
        reply.mutable_error()->set_code(code);
        reply.mutable_error()->set_message(text);
    };

    if (request.subject() != operation_) {
        fail(v1::ERROR_CODE_NOT_FOUND, "unknown operation: " + request.subject());
    } else {
        try {
            Message result = handler_({request.content_type(), frames[2].to_string()});
            reply.set_content_type(result.content_type);
            payload = std::move(result.payload);
        } catch (const std::exception& error) {
            fail(v1::ERROR_CODE_HANDLER_FAILED, error.what());
        } catch (...) {
            fail(v1::ERROR_CODE_HANDLER_FAILED, "unknown error");
        }
    }

    const std::string envelope = reply.SerializeAsString();
    socket_.send(frames[0], zmq::send_flags::sndmore);
    socket_.send(zmq::buffer(envelope), zmq::send_flags::sndmore);
    socket_.send(zmq::buffer(payload), zmq::send_flags::none);
    return true;
}

}  // namespace peerbus
