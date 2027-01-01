#include "ExpandedBackups.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/Superseded.hpp"
#include "identity/BackupSecret.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "logger/Logger.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::ExpandedBackups;
using bundle::Protection;
using bundle::Reader;
using bundle::Superseded;
using identity::BackupSecret;
using io::FileReader;
using io::SafeWriteFile;
using std::error_code;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::filesystem::exists;
using std::filesystem::path;
using storage::Identifier;
using types::Check;
using types::Converter;
using types::Json;

namespace {

constexpr string_view directory_name = "backup_jobs";

// The files are the node's own, and that of a folder of a million files takes
// hundreds of megabytes, so this is one that no folder reaches.
constexpr size_t max_expanded_bytes = size_t{1} << 40U;

// What is in file, or none when there is none, or, once logged, when it cannot
// be read.
optional<string> contents_of(const path& file) {
    try {
        if (!exists(file)) {
            return nullopt;
        }

        return FileReader(file).read_all();
    } catch (const runtime_error& error) {
        lWarn << "The last backup is to be read back:" << error;
        return nullopt;
    }
}

// The bundle that data, as save() writes it, keeps. Throws invalid_argument
// when it keeps none, or secret does not open it.
Superseded opened(string_view data, string_view secret) {
    const auto text = Protection::parse(data).open({"", secret}, max_expanded_bytes);

    if (!Converter::is_utf8(text)) {
        throw invalid_argument("A bundle kept expanded must be UTF-8");
    }

    return Superseded::from_json(Json::parse(text));
}

} // namespace

namespace backup {

ExpandedBackups::ExpandedBackups(const path& data_dir, shared_ptr<BackupSecret> secret)
    : m_directory(data_dir / directory_name)
    , m_secret(Check::present(std::move(secret), "The secret of expanded backups")) {}

path ExpandedBackups::file(const string& job_id) const {
    return m_directory / job_id;
}

optional<Superseded> ExpandedBackups::load(const string& job_id, const Identifier& latest) const {
    const auto kept_in = file(job_id);
    const auto data = contents_of(kept_in);

    if (!data) {
        return nullopt;
    }

    // Outside the try, since a secret that cannot be used is not the file's
    // fault.
    const auto secret = m_secret->bytes();

    try {
        auto expanded = opened(*data, secret);
        const auto& kept = Reader::identifier_of(expanded.name());

        if (kept == latest) {
            return expanded;
        }

        lInfo << "Passing over" << kept.to_string() << "which is not the latest backup"
              << latest.to_string() << "in" << kept_in.string();
    } catch (const invalid_argument& error) {
        lWarn << "Passing over what is not a bundle kept with the backup secret in"
              << kept_in.string() << "since:" << error;
    }

    return nullopt;
}

void ExpandedBackups::save(const string& job_id, const Superseded& expanded) const {
    const auto text = expanded.to_json().to_string();

    SafeWriteFile(file(job_id)).write(Protection::protect(text, m_secret->bytes()));
}

void ExpandedBackups::remove(const string& job_id) const {
    const auto kept_in = file(job_id);
    error_code error;

    std::filesystem::remove(kept_in, error);

    if (error) {
        lWarn << "Cannot remove" << kept_in.string() << "since:" << error.message();
    }
}

} // namespace backup
