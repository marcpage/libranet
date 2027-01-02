#include "Target.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "crypto/IHasher.hpp"
#include "storage/HashPrefix.hpp"
#include "types/Converter.hpp"

using crypto::IHasher;
using std::distance;
using std::invalid_argument;
using std::mismatch;
using std::size_t;
using std::string_view;
using std::to_string;
using storage::HashPrefix;
using types::Converter;

namespace {

IHasher::Data sha256_of(string_view text) {
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("A drop's target is not UTF-8");
    }

    const auto hasher = IHasher::Sha256();

    hasher->update(text);
    return hasher->digest();
}

void check_size(const IHasher::Data& hash, size_t size) {
    if (hash.size() != size) {
        throw invalid_argument("A hash to compare with a drop's target is " + to_string(size)
                               + " bytes, not " + to_string(hash.size()));
    }
}

} // namespace

namespace drop {

Target Target::of(string_view text) {
    return Target(sha256_of(text));
}

const HashPrefix& Target::prefix() const noexcept {
    return m_prefix;
}

size_t Target::matching_bits(const Hash& hash) const {
    check_size(hash, m_hash.size());

    return m_prefix.matching_bits(HashPrefix::parse(Converter::hex_of(hash)));
}

// Where left and right first differ decides, as up to there they are as far
// from the target as each other.
bool Target::is_nearer(const Hash& left, const Hash& right) const {
    check_size(left, m_hash.size());
    check_size(right, m_hash.size());

    const auto differing = mismatch(left.begin(), left.end(), right.begin());

    if (differing.first == left.end()) {
        return false;
    }

    const auto index = static_cast<size_t>(distance(left.begin(), differing.first));
    const auto target_byte = m_hash.at(index);

    return (*differing.first ^ target_byte) < (*differing.second ^ target_byte);
}

Target::Target(Hash hash)
    : m_hash(std::move(hash))
    , m_prefix(HashPrefix::parse(Converter::hex_of(m_hash))) {}

} // namespace drop
