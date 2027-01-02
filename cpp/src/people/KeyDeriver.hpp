#pragma once

#include <optional>
#include <string_view>

#include "Username.hpp"
#include "bundle/Protection.hpp"
#include "types/Turns.hpp"

namespace people {

// Derives the keys that open people's identities, one at a time, in the order
// they were asked for, since each costs so much (HttpApi §11.4). Any thread may
// use it.
class KeyDeriver {
public:
    // None once stopped, even for a caller that was waiting. Throws
    // std::invalid_argument for a password that is not UTF-8.
    [[nodiscard]] std::optional<bundle::Protection::Key> derive(const Username& username,
                                                                std::string_view password);

    // Lets each caller waiting go without a key, and each that comes after. A
    // key being derived is still given.
    void stop();

private:
    types::Turns m_turns;
};

} // namespace people
