#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

namespace storage {

// A content archive, to read: a zip of objects, each named
// "{algorithm}/{hash}", in any case. Its file is kept open until this is
// destroyed. Any number of threads may use it.
class ArchiveSource : public IDataSource {
public:
    [[nodiscard]] static IDataSource::Ptr create(std::filesystem::path file);
    // Throws std::runtime_error, naming file, when it cannot be opened, or is
    // not a zip of such objects, each stored or deflated and not encrypted.
    // Members under a hash algorithm the node does not know are left out.
    explicit ArchiveSource(std::filesystem::path file);

    [[nodiscard]] bool has(const Identifier& identifier) const override;
    // Nothing, which is logged, for a member that is damaged.
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    // Throws std::logic_error.
    void put(const Identifier& identifier, const Data& body) const override;
    // Always false.
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    // Of the objects, without the zip's compression.
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] std::vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    ~ArchiveSource() override;

    ArchiveSource(const ArchiveSource&) = delete;
    ArchiveSource& operator=(const ArchiveSource&) = delete;
    ArchiveSource(ArchiveSource&&) = delete;
    ArchiveSource& operator=(ArchiveSource&&) = delete;

private:
    // Defined where miniz is included.
    class Zip;

    struct Member {
        std::uint32_t index = 0;
        std::uintmax_t size = 0;
    };

    std::filesystem::path m_file;
    std::unique_ptr<Zip> m_zip;
    std::map<Identifier, Member> m_members;

    void _index_members();
};

} // namespace storage
