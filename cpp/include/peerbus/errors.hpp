// Errors reported to callers, see docs/architecture.md.
#pragma once

#include <stdexcept>
#include <string>

namespace peerbus {

class PeerBusError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// No suitable peer could take the request in time, so it was not sent.
class UnavailableError : public PeerBusError {
public:
    using PeerBusError::PeerBusError;
};

// The request was sent but no reply arrived. It may have been processed.
class RequestTimeoutError : public PeerBusError {
public:
    using PeerBusError::PeerBusError;
};

// The values of peerbus.v1.ErrorCode.
enum class ErrorCode {
    kNotFound = 1,
    kHandlerFailed = 2,
    kBusy = 3,
};

// The receiver reported an error.
class RemoteError : public PeerBusError {
public:
    RemoteError(ErrorCode code, const std::string& message)
        : PeerBusError(message), code_(code) {}

    ErrorCode code() const noexcept { return code_; }

private:
    ErrorCode code_;
};

}  // namespace peerbus
