#include "Backup.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "JobsFile.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/DirectoryBuilder.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredVersion.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using backup::Backup;
using backup::JobsFile;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredVersion;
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

// The job's latest bundle, or none, once logged, when it cannot be read.
optional<ExpandedBundle> read_back(const Reader& reader, const Identifier& latest,
                                   string_view secret) {
    string reason = "it, or a bundle it extends, is not held";

    try {
        auto found = ExpandedBundle::read(reader, latest, Protection::Credentials{"", secret});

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
optional<ExpandedBundle> reused_bundle(const JobsFile::Latest& latest,
                                       const optional<ExpandedBundle>& earlier,
                                       const Bundle::Entries& entries,
                                       const Layers::Entries& version, Backup::Publish publish) {
    if (!earlier) {
        // Only the digest says whether anything changed, and where the bundle
        // sits is not known.
        return digest_of(entries) == latest.entries_digest
                   ? optional(ExpandedBundle(latest.bundle, version, nullopt))
                   : nullopt;
    }

    auto changes = earlier->changes(version);

    if (!changes.empty()
        && (Backup::Publish::AnyChange == publish || earlier->changes_content(version))) {
        return nullopt;
    }

    auto reused = earlier;

    reused->hold_back(std::move(changes));
    return reused;
}

// What a look that publishes nothing gives. reused is the latest bundle, to be
// kept in place of kept unless both hold back the same.
Backup::Result unpublished_result(const JobsFile::Latest& latest, ExpandedBundle reused,
                                  const optional<ExpandedBundle>& kept,
                                  DirectoryBuilder::ReasonsByPath skipped) {
    Backup::Result result{latest, nullopt, std::move(skipped)};

    result.latest.skipped_count = result.skipped.size();

    if (!kept || kept->held_back() != reused.held_back()) {
        result.expanded = std::move(reused);
    }

    return result;
}

} // namespace

namespace backup {

Backup::Backup(JobsFile::Job job, optional<ExpandedBundle> expanded)
    : m_job(std::move(job))
    , m_expanded(std::move(expanded)) {
    if (m_expanded
        && (!m_job.latest || Reader::identifier_of(m_expanded->name()) != m_job.latest->bundle)) {
        throw invalid_argument("A backup must be given its job's latest bundle, not another");
    }
}

// A latest bundle that was not kept is read back from store. Where it cannot
// be, every file is read, and any change is published.
Backup::Result Backup::run(const IDataSource::Ptr& store, string_view secret,
                           const Settings& settings, JobsFile::Time looked_at,
                           Publish publish) const {
    const PartWriter writer(store, settings.max_object_bytes,
                            PartWriter::PartEncryption::Encrypted);
    const DirectoryBuilder builder(writer, settings.attribute_transfer,
                                   DirectoryBuilder::PartSizes::Optional);
    const Reader reader(store, {settings.max_bundle_bytes});
    const auto& latest = m_job.latest;
    const auto earlier =
        latest && !m_expanded ? read_back(reader, latest->bundle, secret) : m_expanded;
    auto build = builder.build(m_job.request.directory().to_string(),
                               IgnoredPaths(settings.ignored),
                               earlier ? earlier->last_seen_entries() : Bundle::Entries());
    auto version = Layers::visible(build.entries);
    const auto skipped_count = build.skipped.size();

    if (latest) {
        auto reused = reused_bundle(*latest, earlier, build.entries, version, publish);

        if (reused) {
            return unpublished_result(*latest, *std::move(reused), m_expanded,
                                      std::move(build.skipped));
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
