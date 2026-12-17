#pragma once
// Windows clipboard, ASCII only (lobby codes).
#include <string>

namespace clipboard {

std::string Text();               // up to 64 chars, non-ASCII as '?'
void Set(const std::string& text);

}  // namespace clipboard
