#include "OnConflict.hpp"

#include <stdexcept>
#include <string>

#include "BackupMembers.hpp"
#include "types/Json.hpp"

using std::invalid_argument;
using std::string;
using types::Json;

namespace protocol {

OnConflict::Behavior OnConflict::behavior_in(const Json& request) {
    const auto* const on_conflict = request.find(on_conflict_member);

    if (nullptr == on_conflict || Json("refuse") == *on_conflict) {
        return Behavior::Refuse;
    }

    if (Json("overwrite") == *on_conflict) {
        return Behavior::Overwrite;
    }

    throw invalid_argument(R"("on_conflict" must be "refuse" or "overwrite")");
}

string OnConflict::to_string(Behavior behavior) {
    return Behavior::Overwrite == behavior ? "overwrite" : "refuse";
}

} // namespace protocol
