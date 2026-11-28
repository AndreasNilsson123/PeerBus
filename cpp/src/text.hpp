// Internal: rules for the text that goes on the wire.
#pragma once

#include <string>

namespace peerbus::detail {

// Names are one or more segments separated by '.', each made of one or more of
// a-z, 0-9 and '-'.
bool is_valid_name(const std::string& name);

bool is_valid_utf8(const std::string& text);

// Replaces every byte that is not part of a UTF-8 character with '?'.
std::string to_valid_utf8(const std::string& text);

}  // namespace peerbus::detail
