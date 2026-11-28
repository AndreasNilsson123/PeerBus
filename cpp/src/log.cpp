#include "peerbus/log.hpp"

#include <iostream>

namespace peerbus {

void log_to_stderr(LogLevel level, const std::string& message) {
    const char* name = level == LogLevel::kError ? "error" : "warning";
    // Written in one piece, so that lines from different threads stay whole.
    std::cerr << std::string("peerbus ") + name + ": " + message + "\n";
}

}  // namespace peerbus
