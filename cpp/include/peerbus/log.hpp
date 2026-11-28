// The library's log messages, see docs/architecture.md.
#pragma once

#include <functional>
#include <string>

namespace peerbus {

enum class LogLevel {
    kWarning,  // A message was dropped.
    kError,    // A handler failed.
};

// Receives log messages. Both of a node's threads call it, possibly at the same
// time. It must return quickly and must not call the node. Exceptions from it
// are ignored.
using Logger = std::function<void(LogLevel level, const std::string& message)>;

// Writes the message to standard error. This is the default logger.
void log_to_stderr(LogLevel level, const std::string& message);

}  // namespace peerbus
