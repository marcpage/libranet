#include "BuildRecord.hpp"

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

#include "bundle/Reader.hpp"
#include "bundle/Superseded.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::BuildRecord;
using bundle::Reader;
using bundle::Superseded;
using io::FileReader;
using io::SafeWriteFile;
using std::errc;
using std::error_code;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::string;
using std::string_view;
using std::visit;
using std::filesystem::exists;
using std::filesystem::is_regular_file;
using std::filesystem::path;
using std::filesystem::symlink_status;
using types::Converter;
using types::Json;

namespace {

// After the folder's own name.
constexpr string_view record_suffix = ".bundle";

constexpr auto bundle_member = "bundle";
constexpr auto contents_member = "contents";
constexpr auto layering_member = "layering";
constexpr auto protected_member = "protected";

// Whether layering, of a record without entries, counts layers and at least as
// many extensions.
bool is_layering(const Json& layering) {
    const auto* const layers = layering.find("layers");
    const auto* const extensions = layering.find("extensions");

    return nullptr != layers && layers->is_integer() && layers->integer() >= 0
           && nullptr != extensions && extensions->is_integer()
           && extensions->integer() >= layers->integer();
}

// The bundle a record without entries names. Where it sits is only checked,
// since Superseded::read() works it out again. Throws invalid_argument for
// what is not such a record.
Reader::Name name_in(const Json& record) {
    const auto* const bundle = record.find(bundle_member);
    const auto* const layering = record.find(layering_member);

    if (nullptr == bundle || !bundle->is_string()) {
        throw invalid_argument("A build record must be an object with a string \"bundle\"");
    }

    if (nullptr != layering && !layering->is_null() && !is_layering(*layering)) {
        throw invalid_argument(R"("layering" must count "layers" and as many "extensions")");
    }

    return Reader::parse_name(bundle->string());
}

// Whether a record with entries says that its bundle is protected. Throws
// invalid_argument when it does not say.
bool protected_in(const Json& record) {
    const auto* const is_protected = record.find(protected_member);

    if (nullptr == is_protected || !is_protected->is_boolean()) {
        throw invalid_argument("\"protected\" must be true or false");
    }

    return is_protected->boolean();
}

} // namespace

namespace backup {

optional<path> BuildRecord::beside(const path& directory) {
    // One that ends with a separator has an empty last name.
    auto file = directory.has_filename() ? directory : directory.parent_path();

    if (!file.has_filename()) {
        return nullopt;
    }

    file += record_suffix;
    return file;
}

BuildRecord BuildRecord::parse(string_view text) {
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("A build record must be UTF-8");
    }

    const auto record = Json::parse(text);

    if (nullptr == record.find(contents_member)) {
        return BuildRecord(name_in(record));
    }

    return {Superseded::from_json(record), protected_in(record)};
}

optional<BuildRecord> BuildRecord::load(const path& file) {
    error_code error;

    // A symlink to nothing is something, which saving would replace.
    if (!exists(symlink_status(file, error))) {
        if (error && errc::no_such_file_or_directory != error) {
            throw Unusable("Cannot look at the build record " + file.string() + ": "
                           + error.message());
        }

        return nullopt;
    }

    // Opening a FIFO would wait for something to write to it.
    if (!is_regular_file(file, error)) {
        throw Unusable("Not a build record, as it is not a file: " + file.string());
    }

    try {
        return parse(FileReader(file).read_all());
    } catch (const invalid_argument& refused) {
        throw Unusable("Not a build record: " + file.string() + ": " + refused.what());
    } catch (const runtime_error& failed) {
        throw Unusable(string("Cannot read a build record: ") + failed.what());
    }
}

BuildRecord::BuildRecord(Superseded expanded, bool is_protected)
    : m_name(expanded.name())
    , m_expanded(std::move(expanded))
    , m_is_protected(is_protected) {}

BuildRecord::BuildRecord(Reader::Name name)
    : m_name(std::move(name)) {}

const Reader::Name& BuildRecord::name() const noexcept {
    return m_name;
}

const optional<Superseded>& BuildRecord::expanded() const noexcept {
    return m_expanded;
}

bool BuildRecord::is_protected() const noexcept {
    return m_is_protected;
}

Json BuildRecord::to_json() const {
    if (!m_expanded) {
        return Json::Object{
            {bundle_member, visit([](const auto& named) { return named.to_string(); }, m_name)},
        };
    }

    auto json = m_expanded->to_json();

    json[protected_member] = m_is_protected;
    return json;
}

void BuildRecord::save(const path& file) const {
    SafeWriteFile(file, SafeWriteFile::Access::Owner).write(to_json().to_file_text());
}

} // namespace backup
