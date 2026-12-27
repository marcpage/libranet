#pragma once

#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>

namespace types {

// Checks a constructor makes on its arguments. Each gives back the value it
// is given, or throws std::invalid_argument, naming it, so that a condition
// is worded alike wherever it is checked. A setting's name is as the settings
// file gives it, such as "peers.pipeline_depth".
class Check {
public:
    template<typename Value>
    [[nodiscard]] static Value positive(Value value, std::string_view name);
    template<typename Value>
    [[nodiscard]] static Value at_least(Value value, Value least, std::string_view name);
    // From least to most, either of them included.
    template<typename Value>
    [[nodiscard]] static Value within(Value value, Value least, Value most, std::string_view name);
    // For a pointer that is not null, or a function there is one of.
    template<typename Needed>
    [[nodiscard]] static Needed present(Needed needed, std::string_view name);

    Check() = delete;
    ~Check() = delete;
    Check(const Check&) = delete;
    Check& operator=(const Check&) = delete;
    Check(Check&&) = delete;
    Check& operator=(Check&&) = delete;

private:
    template<typename Value>
    [[nodiscard]] static std::string _text(Value value);
    [[nodiscard]] static std::string _text(std::chrono::milliseconds value);
};

template<typename Value>
Value Check::positive(Value value, std::string_view name) {
    if (value <= Value{}) {
        throw std::invalid_argument(std::string(name) + " must be more than zero: "
                                    + _text(value));
    }

    return value;
}

template<typename Value>
Value Check::at_least(Value value, Value least, std::string_view name) {
    if (value < least) {
        throw std::invalid_argument(std::string(name) + " must be at least " + _text(least) + ": "
                                    + _text(value));
    }

    return value;
}

template<typename Value>
Value Check::within(Value value, Value least, Value most, std::string_view name) {
    if (value < least || most < value) {
        throw std::invalid_argument(std::string(name) + " must be from " + _text(least) + " to "
                                    + _text(most) + ": " + _text(value));
    }

    return value;
}

template<typename Needed>
Needed Check::present(Needed needed, std::string_view name) {
    if (!needed) {
        throw std::invalid_argument(std::string(name) + " must be given");
    }

    return needed;
}

template<typename Value>
std::string Check::_text(Value value) {
    return std::to_string(value);
}

inline std::string Check::_text(std::chrono::milliseconds value) {
    return std::to_string(value.count()) + " ms";
}

} // namespace types
