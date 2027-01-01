#include "Backup.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "JobsFile.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/DirectoryBuilder.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredVersion.hpp"
#include "bundle/Superseded.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using backup::Backup;
using backup::JobsFile;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::Layers;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredVersion;
using bundle::Superseded;
using io::IgnoredPaths;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;

namespace {

// As the jobs file keeps it: the SHA-256 of a directory bundle of entries.
string digest_of(const Bundle::Entries& entries) {
    Bundle::Directory directory;

    directory.entries = entries;

    const auto text = Bundle(std::move(directory)).to_json().to_ascii_string();

    return Identifier::of(Converter::bytes_of(text)).hash();
}

// Those of a build, which hides no path.
Layers::Entries visible_entries(const Bundle::Entries& entries) {
    Layers::Entries visible;

    for (const auto& [path, entry] : entries) {
        if (entry) {
            visible.emplace_hint(visible.end(), path, *entry);
        }
    }

    return visible;
}

// The job's latest bundle, or none, once logged, when it cannot be read.
optional<Superseded> read_back(const Reader& reader, const Identifier& latest,
                               string_view secret) {
    string reason = "it, or a bundle it extends, is not held";

    try {
        auto found = Superseded::read(reader, latest, Protection::Credentials{"", secret});

        if (found) {
            return found;
        }
    } catch (const invalid_argument& error) {
        reason = error.what();
    }

    lInfo << "Every file is read, since" << latest.to_string()
          << "cannot be built from:" << reason;
    return nullopt;
}

// The job's latest bundle, holding back what version, which is entries,
// changes of it, or none when that is to be published. earlier is that bundle,
// where it could be read.
optional<Superseded> kept_bundle(const JobsFile::Latest& latest,
                                 const optional<Superseded>& earlier,
                                 const Bundle::Entries& entries, const Layers::Entries& version,
                                 Backup::Publish publish) {
    if (!earlier) {
        // Only the digest says whether anything changed, and where the bundle
        // sits is not known.
        return digest_of(entries) == latest.entries_digest
                   ? optional(Superseded(latest.bundle, version, nullopt))
                   : nullopt;
    }

    auto changes = earlier->changes(version);

    if (!changes.empty()
        && (Backup::Publish::AnyChange == publish || earlier->changes_content(version))) {
        return nullopt;
    }

    auto kept = earlier;

    kept->hold_back(std::move(changes));
    return kept;
}

} // namespace

namespace backup {

Backup::Backup(JobsFile::Job job, optional<Superseded> expanded)
    : m_job(std::move(job))
    , m_expanded(std::move(expanded)) {
    if (m_expanded
        && (!m_job.latest || Reader::identifier_of(m_expanded->name()) != m_job.latest->bundle)) {
        throw invalid_argument("A backup must be given its job's latest bundle, not another");
    }
}

Backup::Result Backup::run(const IDataSource::Ptr& store, string_view secret,
                           const Settings& settings, JobsFile::Time looked_at,
                           Publish publish) const {
    const PartWriter writer(store, settings.max_object_bytes, PartWriter::Parts::Encrypted);
    const DirectoryBuilder builder(writer, settings.recorder,
                                   DirectoryBuilder::PartSizes::Optional);
    const Reader reader(store, {settings.max_bundle_bytes});
    const auto& latest = m_job.latest;
    const auto earlier =
        latest && !m_expanded ? read_back(reader, latest->bundle, secret) : m_expanded;
    auto build = builder.build(m_job.request.directory().to_string(),
                               IgnoredPaths(settings.ignored),
                               earlier ? earlier->seen() : Bundle::Entries());
    auto version = visible_entries(build.entries);
    const auto skipped_count = build.skipped.size();

    if (latest) {
        auto kept = kept_bundle(*latest, earlier, build.entries, version, publish);

        if (kept) {
            Result result{*latest, nullopt, std::move(build.skipped)};

            result.latest.skipped_count = skipped_count;

            if (!m_expanded || m_expanded->held_back() != kept->held_back()) {
                result.expanded = std::move(kept);
            }

            return result;
        }
    }

    auto digest = digest_of(build.entries);
    Bundle::Directory directory;

    directory.entries = std::move(build.entries);

    if (latest) {
        directory.versions = {latest->bundle.to_string()};
    }

    const auto stored =
        StoredVersion::store(directory, earlier, writer, settings.max_layers, secret);
    const auto& layering = stored.layering();

    return {
        JobsFile::Latest{
            stored.identifier(),
            looked_at,
            std::move(digest),
            skipped_count,
            JobsFile::Layering{layering.beneath.size(), layering.extension_count},
        },
        stored.expanded(std::move(version)),
        std::move(build.skipped),
    };
}

} // namespace backup
