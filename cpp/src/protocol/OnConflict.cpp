#include "OnConflict.hpp"

#include <stdexcept>

#include "types/Json.hpp"

using std::invalid_argument;
using types::Json;

namespace protocol {

OnConflict::Behavior OnConflict::behavior_in(const Json& request) {
    const auto* const on_conflict = request.find("on_conflict");

    if (nullptr == on_conflict || Json("refuse") == *on_conflict) {
        return Behavior::Refuse;
    }

    if (Json("overwrite") == *on_conflict) {
        return Behavior::Overwrite;
    }

    throw invalid_argument(R"("on_conflict" must be "refuse" or "overwrite")");
}

} // namespace protocol
