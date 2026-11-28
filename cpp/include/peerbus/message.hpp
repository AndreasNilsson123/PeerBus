#pragma once

#include <string>

namespace peerbus {

// A payload and the type that describes it.
struct Message {
    std::string content_type;
    std::string payload;
};

// The answer to a request.
struct Reply {
    std::string content_type;
    std::string payload;
    std::string source_service;
    std::string source_instance;
};

}  // namespace peerbus
