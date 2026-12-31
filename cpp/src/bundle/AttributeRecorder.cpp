#include "AttributeRecorder.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

#include <fnmatch.h>

#include "Bundle.hpp"
#include "PartPath.hpp"
#include "PartWriter.hpp"
#include "Reader.hpp"
#include "crypto/Base64.hpp"
#include "io/ExtendedAttributes.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::AttributeRecorder;
using bundle::Bundle;
using bundle::PartPath;
using bundle::PartWriter;
using bundle::Reader;
using crypto::Base64;
using io::ExtendedAttributes;
using std::all_of;
using std::any_of;
using std::count;
using std::get;
using std::get_if;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::system_error;
using std::to_string;
using std::variant;
using std::filesystem::path;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::max_decompressed_content_size;

namespace {

using Data = IDataSource::Data;
using Value = Bundle::ExtendedAttributes::Value;

// fnmatch() reads a pattern only up to a NUL, so one holding a NUL would be
// matched as if it ended there.
AttributeRecorder::Patterns checked_patterns(AttributeRecorder::Patterns patterns) {
    const auto has_nul = [](const string& pattern) { return string::npos != pattern.find('\0'); };

    if (any_of(patterns.begin(), patterns.end(), has_nul)) {
        throw invalid_argument("A pattern of extended attributes cannot hold a NUL");
    }

    return patterns;
}

Value recorded(const Data& value, const PartWriter& writer) {
    if (value.size() <= AttributeRecorder::max_inline_bytes) {
        return Base64::encode(value);
    }

    return writer.store_file(value).parts();
}

// What part, one of a value's, names. Throws invalid_argument for one that
// the node cannot read.
Reader::Name name_of(const string& part) {
    if (count(part.begin(), part.end(), '/') > 1) {
        return PartPath::parse(part);
    }

    return Identifier::parse(part);
}

// What the part body is stored as holds. Throws invalid_argument when that is
// not what name names.
Data content_of(const Reader::Name& name, const Data& body) {
    const auto& identifier = Reader::identifier_of(name);
    auto content = identifier.content_of(body, max_decompressed_content_size);

    if (!content) {
        throw invalid_argument("A part's stored bytes do not match its address, or hold over "
                               + to_string(max_decompressed_content_size)
                               + " bytes: " + identifier.to_string());
    }

    const auto* const encrypted = get_if<PartPath>(&name);

    return nullptr == encrypted ? *std::move(content)
                                : encrypted->open(*content, max_decompressed_content_size);
}

// The bytes value records, or the part of them store lacks. Those of a value
// over max_value_bytes are read only until they are more than that. Throws
// invalid_argument for a part that is not what its address names.
variant<Data, Identifier> bytes_of(const Value& value, const IDataSource& store) {
    if (const auto* const text = get_if<string>(&value)) {
        return Base64::decode(*text);
    }

    Data bytes;

    for (const auto& part : get<Bundle::CasPaths>(value)) {
        const auto name = name_of(part);
        const auto body = store.get(Reader::identifier_of(name));

        if (!body) {
            return Reader::identifier_of(name);
        }

        const auto content = content_of(name, *body);

        bytes.insert(bytes.end(), content.begin(), content.end());

        if (bytes.size() > AttributeRecorder::max_value_bytes) {
            break;
        }
    }

    return bytes;
}

// Why the attribute called name was not set to value on what descriptor has
// open, or nothing when it was.
optional<string> why_not_set(int descriptor, const string& name, const Data& value) {
    if (value.size() > AttributeRecorder::max_value_bytes) {
        return "Over " + to_string(AttributeRecorder::max_value_bytes) + " bytes";
    }

    try {
        ExtendedAttributes::set(descriptor, name, value);
    } catch (const system_error& error) {
        return error.code().message();
    }

    return nullopt;
}

} // namespace

namespace bundle {

AttributeRecorder::AttributeRecorder(Patterns excluded)
    : m_excluded(checked_patterns(std::move(excluded))) {}

Bundle::ExtendedAttributes AttributeRecorder::record(const path& item,
                                                     const PartWriter& writer) const {
    const auto names = ExtendedAttributes::names(item);

    if (!all_of(names.begin(), names.end(), Converter::is_utf8)) {
        lWarn << "Leaving out the extended attributes of" << item.string()
              << "as the name of one is not UTF-8";
        return {};
    }

    Bundle::ExtendedAttributes xattrs;

    for (const auto& name : names) {
        if (_is_excluded(name)) {
            continue;
        }

        const auto value = ExtendedAttributes::value(item, name);

        // Otherwise it was removed since it was listed.
        if (value) {
            xattrs.set(name, recorded(*value, writer));
        }
    }

    return xattrs;
}

AttributeRecorder::Result AttributeRecorder::set(int descriptor,
                                                 const Bundle::ExtendedAttributes& xattrs,
                                                 const IDataSource& store) const {
    auto missing = _missing_parts(xattrs, store);

    if (!missing.empty()) {
        return missing;
    }

    ReasonsByName reasons;

    for (const auto& [name, value] : xattrs.by_name()) {
        if (_is_excluded(name)) {
            continue;
        }

        const auto bytes = bytes_of(value, store);

        // Let go of by the store since it was looked for.
        if (const auto* const lacked = get_if<Identifier>(&bytes)) {
            return Missing{*lacked};
        }

        const auto reason = why_not_set(descriptor, name, get<Data>(bytes));

        if (reason) {
            reasons.emplace(name, *reason);
        }
    }

    return reasons;
}

// As Python's fnmatchcase() does, a backslash in a pattern matches itself
// rather than escaping what follows it.
bool AttributeRecorder::_is_excluded(const string& name) const {
    return any_of(m_excluded.begin(), m_excluded.end(), [&name](const string& pattern) {
        return 0 == ::fnmatch(pattern.c_str(), name.c_str(), FNM_NOESCAPE);
    });
}

// Each part of those to be set that store lacks, once.
AttributeRecorder::Missing
AttributeRecorder::_missing_parts(const Bundle::ExtendedAttributes& xattrs,
                                  const IDataSource& store) const {
    std::set<Identifier> seen;
    Missing missing;

    for (const auto& [name, value] : xattrs.by_name()) {
        const auto* const parts = get_if<Bundle::CasPaths>(&value);

        if (nullptr == parts || _is_excluded(name)) {
            continue;
        }

        for (const auto& part : *parts) {
            const auto part_name = name_of(part);
            const auto& identifier = Reader::identifier_of(part_name);

            if (seen.insert(identifier).second && !store.has(identifier)) {
                missing.push_back(identifier);
            }
        }
    }

    return missing;
}

} // namespace bundle
