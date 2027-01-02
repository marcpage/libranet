#include "Reader.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "PartPath.hpp"
#include "Protection.hpp"
#include "crypto/IHasher.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/SharedSettings.hpp"

using bundle::Bundle;
using bundle::Layers;
using bundle::PartPath;
using bundle::Protection;
using bundle::Reader;
using crypto::IHasher;
using std::back_inserter;
using std::copy_if;
using std::count;
using std::find_if;
using std::get;
using std::get_if;
using std::holds_alternative;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::transform;
using std::visit;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using types::Check;
using types::Converter;
using types::max_bundle_bytes_setting;
using types::max_cached_bundles_setting;

namespace {

using Credentials = Protection::Credentials;
using Data = IDataSource::Data;

// What a bundle read by name, with credentials, is cached as, so that one a
// key or a password opened is found only with it. The password is hashed, so
// that none is kept.
string cache_key_of(const Reader::Name& name, const optional<Credentials>& credentials) {
    auto cache_key = visit([](const auto& named) { return named.to_string(); }, name);

    if (credentials) {
        const auto hasher = IHasher::Sha256();

        // Its size tells where the username ends.
        hasher->update(to_string(credentials->username.size()) + ":");
        hasher->update(credentials->username);
        hasher->update(credentials->password);
        cache_key += " " + hasher->hex_digest();
    }

    return cache_key;
}

// Says that what is stored under identifier is not what may be read from it.
invalid_argument mismatch(const Identifier& identifier, size_t limit) {
    return invalid_argument("What is stored does not match its address, or holds over "
                            + to_string(limit) + " bytes: " + identifier.to_string());
}

// What store holds that name names, decrypted if it is encrypted, or none when
// it holds nothing there. Throws invalid_argument, naming it without its key,
// when what is held is not what name names, or is over limit bytes once
// decompressed.
optional<Data> stored_content(const IDataSource& store, const Reader::Name& name, size_t limit) {
    const auto& identifier = Reader::identifier_of(name);
    const auto body = store.get(identifier);

    if (!body) {
        return nullopt;
    }

    auto content = Reader::content_of(name, *body, limit);

    // Content stored as it is comes back whatever its size.
    if (content.size() > limit) {
        throw mismatch(identifier, limit);
    }

    return content;
}

// The bundle text is, opened with credentials when it is password-protected
// and there are any. Throws invalid_argument when it is not a bundle, or is
// not opened.
Bundle opened_bundle(const string& text, const optional<Credentials>& credentials, size_t limit) {
    auto bundle = Bundle::parse(text);

    if (!credentials || !holds_alternative<Bundle::PasswordProtected>(bundle.contents())) {
        return bundle;
    }

    return Bundle::parse(Protection::parse(text).open(*credentials, limit));
}

// The bundle store holds that name names, opened as opened_bundle() does, or
// none when it holds nothing there. Throws invalid_argument, naming it without
// its key, when what is held is not a bundle, is not opened, or is over limit
// bytes once decompressed.
optional<Bundle> stored_bundle(const IDataSource& store, const Reader::Name& name,
                               const optional<Credentials>& credentials, size_t limit) {
    const auto content = stored_content(store, name, limit);

    if (!content) {
        return nullopt;
    }

    try {
        return opened_bundle(Converter::text_of(*content), credentials, limit);
    } catch (const invalid_argument& error) {
        throw invalid_argument("Cannot read the bundle "
                               + Reader::identifier_of(name).to_string() + ": " + error.what());
    }
}

// The entries of top with its extensions, read from store, overlaid, or the
// extensions store lacks. Each extension looked for is added to identifiers.
Reader::Result read_directory(const IDataSource& store, const Bundle::Directory& top,
                              const optional<Credentials>& credentials, size_t limit,
                              IDataSource::Identifiers& identifiers) {
    const auto layers = Layers::resolve(
        top, [&store, &credentials, limit, &identifiers](const string& path) {
        const auto name = Reader::parse_name(path);

        identifiers.push_back(Reader::identifier_of(name));
        return stored_bundle(store, name, credentials, limit);
    });
    const auto& lacked = layers.missing();

    if (lacked.empty()) {
        return make_shared<const Reader::Contents>(layers.entries());
    }

    Reader::Missing missing;
    transform(lacked.begin(), lacked.end(), back_inserter(missing),
              [](const string& path) { return Reader::identifier_of(Reader::parse_name(path)); });
    return missing;
}

// The bundle stored_bundle() gives, which is a file, a directory, or, given no
// credentials, password-protected. Throws invalid_argument for any other, as
// stored_bundle() does.
optional<Bundle> top_bundle(const IDataSource& store, const Reader::Name& name,
                            const optional<Credentials>& credentials, size_t limit) {
    auto bundle = stored_bundle(store, name, credentials, limit);

    if (!bundle) {
        return nullopt;
    }

    const auto& contents = bundle->contents();
    // One still protected once it is opened is not a bundle the format allows
    // (BundleSpecification §6).
    const auto is_locked =
        !credentials && holds_alternative<Bundle::PasswordProtected>(contents);

    if (!is_locked && !holds_alternative<Bundle::File>(contents)
        && !holds_alternative<Bundle::Directory>(contents)) {
        throw invalid_argument("Neither a file nor a directory bundle: "
                               + Reader::identifier_of(name).to_string());
    }

    return bundle;
}

// What Reader::read() gives of the bundle store holds that name names. Each
// bundle looked for is added to identifiers.
Reader::Result read_bundle(const IDataSource& store, const Reader::Name& name,
                           const optional<Credentials>& credentials, size_t limit,
                           IDataSource::Identifiers& identifiers) {
    identifiers.push_back(Reader::identifier_of(name));

    const auto bundle = top_bundle(store, name, credentials, limit);

    if (!bundle) {
        return Reader::Missing{Reader::identifier_of(name)};
    }

    const auto& contents = bundle->contents();

    if (const auto* directory = get_if<Bundle::Directory>(&contents)) {
        return read_directory(store, *directory, credentials, limit, identifiers);
    }

    if (const auto* file = get_if<Bundle::File>(&contents)) {
        return make_shared<const Reader::Contents>(*file);
    }

    return make_shared<const Reader::Contents>(get<Bundle::PasswordProtected>(contents));
}

} // namespace

namespace bundle {

Reader::Name Reader::parse_name(string_view path) {
    const auto is_encrypted = count(path.begin(), path.end(), '/') > 1;

    try {
        return is_encrypted ? Name(PartPath::parse(path)) : Identifier::parse(path);
    } catch (const invalid_argument& error) {
        throw invalid_argument(string("Cannot tell what a path names: ") + error.what());
    }
}

const Identifier& Reader::identifier_of(const Name& name) {
    if (const auto* encrypted = get_if<PartPath>(&name)) {
        return encrypted->identifier();
    }

    return get<Identifier>(name);
}

IDataSource::Data Reader::content_of(const Name& name, const IDataSource::Data& body,
                                     size_t limit) {
    const auto& identifier = identifier_of(name);
    auto content = identifier.content_of(body, limit);

    if (!content) {
        throw mismatch(identifier, limit);
    }

    const auto* const encrypted = get_if<PartPath>(&name);

    return nullptr == encrypted ? *std::move(content) : encrypted->open(*content, limit);
}

Reader::Reader(IDataSource::Ptr store, Limits limits, ShunnedContent::Ptr shunned)
    : m_store(Check::present(std::move(store), "A bundle reader's store"))
    , m_limits(limits)
    , m_shunned(std::move(shunned)) {
    (void)Check::positive(m_limits.max_bundle_bytes, max_bundle_bytes_setting);
    (void)Check::positive(m_limits.max_cached_bundles, max_cached_bundles_setting);
}

Reader::Result Reader::read(const Name& name, const optional<Credentials>& credentials) {
    const auto cache_key = cache_key_of(name, credentials);
    auto cached = _find_cached(cache_key);

    if (cached) {
        auto shunned = _shunned_among(cached->identifiers);

        return shunned.empty() ? Result(std::move(cached->contents)) : std::move(shunned);
    }

    // Read without the lock held, so that a slow read does not hold up others.
    IDataSource::Identifiers identifiers;
    auto result =
        read_bundle(*m_store, name, credentials, m_limits.max_bundle_bytes, identifiers);
    auto shunned = _shunned_among(identifiers);

    if (!shunned.empty()) {
        return shunned;
    }

    if (const auto* contents = get_if<ContentsPtr>(&result)) {
        _cache({cache_key, *contents, std::move(identifiers)});
    }

    return result;
}

optional<Bundle> Reader::read_stored(const Name& name,
                                     const optional<Credentials>& credentials) const {
    return top_bundle(*m_store, name, credentials, m_limits.max_bundle_bytes);
}

optional<Reader::Cached> Reader::_find_cached(const string& cache_key) {
    const scoped_lock lock(m_mutex);
    const auto found =
        find_if(m_cached.begin(), m_cached.end(),
                [&cache_key](const auto& cached) { return cached.cache_key == cache_key; });

    if (found == m_cached.end()) {
        return nullopt;
    }

    m_cached.splice(m_cached.begin(), m_cached, found);
    return *found;
}

void Reader::_cache(Cached newest) {
    const scoped_lock lock(m_mutex);

    // Another thread may have read it at the same time.
    m_cached.remove_if(
        [&newest](const auto& cached) { return cached.cache_key == newest.cache_key; });
    m_cached.push_front(std::move(newest));

    if (m_cached.size() > m_limits.max_cached_bundles) {
        m_cached.pop_back();
    }
}

Reader::Missing Reader::_shunned_among(const IDataSource::Identifiers& identifiers) const {
    Missing shunned;

    if (m_shunned) {
        copy_if(identifiers.begin(), identifiers.end(), back_inserter(shunned),
                [this](const Identifier& identifier) { return m_shunned->includes(identifier); });
    }

    return shunned;
}

} // namespace bundle
