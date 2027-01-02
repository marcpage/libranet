#include "ArchiveWriter.hpp"

#include <ctime>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

// What miniz's other headers need before them.
#include <miniz.h> // IWYU pragma: keep
#include <miniz_common.h>
#include <miniz_zip.h>

#include "IDataSource.hpp"
#include "Identifier.hpp"

using std::logic_error;
using std::make_unique;
using std::mktime;
using std::runtime_error;
using std::string;
using std::time_t;
using std::tm;
using std::filesystem::path;
using storage::ArchiveWriter;
using storage::IDataSource;
using storage::Identifier;

namespace {

// 1980-01-01 at midnight, the earliest a zip can say. It is that in local
// time, as miniz writes it, so that it is written the same in every time zone.
time_t member_time() {
    constexpr int year_since_1900 = 80;
    tm earliest{};

    earliest.tm_year = year_since_1900;
    earliest.tm_mday = 1;
    earliest.tm_isdst = -1; // Not known
    return mktime(&earliest);
}

runtime_error failure(const path& file, const string& why) {
    return runtime_error("Cannot write the content archive " + file.string() + ": " + why);
}

} // namespace

namespace storage {

// Each method that can fail gives whether it did not, and failure() then says
// why it did.
class ArchiveWriter::Zip {
public:
    Zip() = default;
    ~Zip();

    [[nodiscard]] bool open(const path& file);
    [[nodiscard]] bool add(const string& name, const IDataSource::Data& body);
    // Writes what ends a zip, and closes the file.
    [[nodiscard]] bool finish();
    [[nodiscard]] string failure();

    Zip(const Zip&) = delete;
    Zip& operator=(const Zip&) = delete;
    Zip(Zip&&) = delete;
    Zip& operator=(Zip&&) = delete;

private:
    mz_zip_archive m_archive{};
    time_t m_member_time{member_time()};
};

// This does nothing when the file is closed, or was not opened.
ArchiveWriter::Zip::~Zip() {
    (void)mz_zip_writer_end(&m_archive);
}

// Always as a zip64. Left to choose, miniz does not see that an archive needs
// to be one when its last member is what takes it past 4 GiB, and cannot then
// finish it.
bool ArchiveWriter::Zip::open(const path& file) {
    return MZ_FALSE
           != mz_zip_writer_init_file_v2(&m_archive, file.c_str(), 0, MZ_ZIP_FLAG_WRITE_ZIP64);
}

bool ArchiveWriter::Zip::add(const string& name, const IDataSource::Data& body) {
    return MZ_FALSE
           != mz_zip_writer_add_mem_ex_v2(&m_archive, name.c_str(), body.data(), body.size(),
                                          nullptr, 0, MZ_NO_COMPRESSION, 0, 0, &m_member_time,
                                          nullptr, 0, nullptr, 0);
}

bool ArchiveWriter::Zip::finish() {
    return MZ_FALSE != mz_zip_writer_finalize_archive(&m_archive)
           && MZ_FALSE != mz_zip_writer_end(&m_archive);
}

string ArchiveWriter::Zip::failure() {
    return mz_zip_get_error_string(mz_zip_get_last_error(&m_archive));
}

ArchiveWriter::ArchiveWriter(path file)
    : m_path(std::move(file))
    , m_file(m_path)
    , m_zip(make_unique<Zip>()) {
    if (!m_zip->open(m_file.writable_path())) {
        throw failure(m_path, m_zip->failure());
    }
}

ArchiveWriter::~ArchiveWriter() = default;

bool ArchiveWriter::put(const Identifier& identifier, const IDataSource::Data& body) {
    if (!m_zip) {
        throw logic_error("Cannot add to a content archive already finished: " + m_path.string());
    }

    if (m_written.find(identifier) != m_written.end()) {
        return false;
    }

    if (!m_zip->add(identifier.to_string(), body)) {
        const auto why = m_zip->failure();

        // Part of the member may be written, which is not to be committed.
        m_zip.reset();
        throw failure(m_path, why);
    }

    m_written.insert(identifier);
    return true;
}

void ArchiveWriter::commit() {
    if (!m_zip) {
        throw logic_error("Cannot commit a content archive already finished: " + m_path.string());
    }

    const auto zip = std::move(m_zip);

    if (!zip->finish()) {
        throw failure(m_path, zip->failure());
    }

    m_file.commit();
}

} // namespace storage
