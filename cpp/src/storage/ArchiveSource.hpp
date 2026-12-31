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

// A content archive: a zip of objects, each named "{algorithm}/{hash}", in any
// case. It is only read, by as many threads as like, and what it holds is
// indexed as it opens. Its file is kept open until this is destroyed.
class ArchiveSource : public IDataSource {
public:
    [[nodiscard]] static IDataSource::Ptr create(std::filesystem::path file);
    // Throws std::runtime_error, naming file, when it cannot be opened, is not
    // a zip, or has a member that is not named as an object is, is encrypted,
    // or is neither stored nor deflated. A member under a hash algorithm the
    // node does not know is left out, as a directory is.
    explicit ArchiveSource(std::filesystem::path file);

    [[nodiscard]] bool has(const Identifier& identifier) const override;
    // Nothing, once that is logged, for a member that is damaged.
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    // Throws std::logic_error.
    void put(const Identifier& identifier, const Data& body) const override;
    // Always false.
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    // Of the objects, with no zip compression.
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] std::vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    ~ArchiveSource() override;

    ArchiveSource(const ArchiveSource&) = delete;
    ArchiveSource& operator=(const ArchiveSource&) = delete;
    ArchiveSource(ArchiveSource&&) = delete;
    ArchiveSource& operator=(ArchiveSource&&) = delete;

private:
    // The file, as miniz reads it. Defined in ArchiveSource.cpp, where miniz is
    // included.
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
