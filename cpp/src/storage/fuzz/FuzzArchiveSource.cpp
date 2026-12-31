// libFuzzer calls this with inputs it makes up. ArchiveSource turns down a
// file that is not an archive of objects with std::runtime_error, and gives
// nothing for a member that is damaged; anything else it does with an input,
// such as crash, hang, or throw something else, is a fault. Each body it does
// give must be as long as it says the object is.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

#include "storage/ArchiveSource.hpp"
#include "storage/IDataSource.hpp"

using std::abort;
using std::cerr;
using std::copy_n;
using std::ofstream;
using std::random_device;
using std::runtime_error;
using std::size_t;
using std::string;
using std::to_string;
using std::uint8_t;
using std::filesystem::path;
using std::filesystem::temp_directory_path;
using storage::ArchiveSource;
using storage::IDataSource;

namespace {

// The file each input is written to, in its turn. Its name holds a random
// number, so that two runs at once do not share one.
const path& input_file() {
    static const auto file =
        temp_directory_path()
        / ("libranet-archive-source-fuzzer-" + to_string(random_device()()) + ".zip");

    return file;
}

void check(const IDataSource& source) {
    for (const auto& object : source.held()) {
        const auto body = source.get(object.identifier);

        if (!source.has(object.identifier) || (body && body->size() != object.size)) {
            cerr << "ArchiveSource misread " << object.identifier.to_string() << '\n';
            abort();
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    ofstream(input_file(), std::ios::binary) << input;

    IDataSource::Ptr source;

    try {
        source = ArchiveSource::create(input_file());
    } catch (const runtime_error&) {
        return 0;
    }

    check(*source);
    return 0;
}
