#pragma once

#include <stdexcept>
#include <string>

// Conditions include state transitions. Always evaluate them, including with NDEBUG.
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition))                                                                                    \
            throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) +                \
                                     ": " #condition);                                                       \
    } while (false)
