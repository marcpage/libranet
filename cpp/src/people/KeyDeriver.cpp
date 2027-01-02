#include "KeyDeriver.hpp"

#include <optional>
#include <string_view>

#include "Username.hpp"
#include "bundle/Protection.hpp"

using bundle::Protection;
using std::nullopt;
using std::optional;
using std::string_view;

namespace people {

optional<Protection::Key> KeyDeriver::derive(const Username& username, string_view password) {
    const auto turn = m_turns.wait_for_turn();

    if (!turn) {
        return nullopt;
    }

    return Protection::Key(Protection::Derivation::Argon2id, {username.to_string(), password});
}

void KeyDeriver::stop() {
    m_turns.stop();
}

} // namespace people
