#pragma once
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <unistd.h>

namespace terminal {
enum class Tone { heading, label, success, warning, error };
inline bool enabled(int fd = STDOUT_FILENO) {
    const char* term = std::getenv("TERM");
    return isatty(fd) && term && *term && std::string_view(term) != "dumb" &&
           std::getenv("NO_COLOR") == nullptr;
}
inline std::string paint(std::string_view value, Tone tone, int fd = STDOUT_FILENO) {
    if (!enabled(fd)) return std::string(value);
    const char* color = "";
    switch (tone) {
        case Tone::heading: color = "\033[1;36m"; break;
        case Tone::label: color = "\033[1m"; break;
        case Tone::success: color = "\033[1;32m"; break;
        case Tone::warning: color = "\033[1;33m"; break;
        case Tone::error: color = "\033[1;31m"; break;
    }
    return std::string(color) + std::string(value) + "\033[0m";
}
}
