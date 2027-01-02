#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#include "JobsFile.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "bundle/DirectoryBuilder.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "storage/IDataSource.hpp"
#include "types/Constants.hpp"
#include "types/SharedSettings.hpp"

namespace backup {

// One look at a job's folder, to bring its backup up to date
// (BackupSpecification §§3-4).
class Backup {
public:
    // What makes a new bundle (BackupSpecification §3.3).
    enum class Publish : std::uint8_t {
        // A change to metadata alone is held back until content next changes.
        ContentChanges,
        // As for a backup that was asked for.
        AnyChange,
    };

    struct Settings {
        static constexpr std::size_t default_max_layers = types::default_max_update_layers;

        std::size_t max_object_bytes = types::max_block_size;
        // The most update layers above the last bundle stored whole.
        std::size_t max_layers = default_max_layers;
        // Of a bundle read back, once decompressed.
        std::size_t max_bundle_bytes = types::max_decompressed_content_size;
        bundle::AttributeTransfer attribute_transfer;
        // Treated as though they were not there.
        std::vector<std::filesystem::path> ignored;
    };

    struct Result {
        // A new bundle, or the job's own when there is nothing to publish.
        JobsFile::Latest latest;
        // The latest bundle, to be kept in place of the one given, or none
        // when that is still right. What it holds back is not in the bundle.
        std::optional<bundle::ExpandedBundle> expanded;
        bundle::DirectoryBuilder::ReasonsByPath skipped;
    };

    // expanded is the job's latest bundle, where that was kept. Throws
    // std::invalid_argument when it is any other.
    Backup(JobsFile::Job job, std::optional<bundle::ExpandedBundle> expanded);

    // Walks the folder once. Everything stored is encrypted, the bundle with
    // secret, which each earlier backup of the job must have had too. A latest
    // bundle that was not kept is read back from store; where it cannot be,
    // which is logged, every file is read, and any change is published. A new
    // bundle is made at looked_at. Throws as DirectoryBuilder::build(),
    // StoredVersion::store(), and the store do.
    [[nodiscard]] Result run(const storage::IDataSource::Ptr& store, std::string_view secret,
                             const Settings& settings, JobsFile::Time looked_at,
                             Publish publish = Publish::ContentChanges) const;

private:
    JobsFile::Job m_job;
    std::optional<bundle::ExpandedBundle> m_expanded;
};

} // namespace backup
