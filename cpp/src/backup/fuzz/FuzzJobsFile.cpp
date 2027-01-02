// libFuzzer calls this with inputs it makes up. JobsFile::load() turns down a
// file that does not hold jobs with JobsFile::Unreadable; anything else it
// does with an input, such as crash, hang, or throw something else, is a
// fault. What it reads, it must save as a file it reads back as the same jobs.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

#include "backup/JobsFile.hpp"
#include "io/fuzz/Fixtures.hpp"
#include "io/tests/Fixtures.hpp"

using backup::JobsFile;
using fixtures::FuzzDirectory;
using fixtures::read_file;
using fixtures::write_file;
using std::abort;
using std::cerr;
using std::copy_n;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;

namespace {

constexpr size_t hash_digits = 64;

optional<JobsFile::Jobs> jobs_in(const JobsFile& file) {
    try {
        return file.load();
    } catch (const JobsFile::Unreadable&) {
        return nullopt;
    }
}

void check(const JobsFile& file, const string& input) {
    write_file(file.file(), input);

    const auto read = jobs_in(file);

    if (!read) {
        return;
    }

    file.save(*read);

    const auto text = read_file(file.file());
    const auto again = jobs_in(file);

    if (again) {
        file.save(*again);
    }

    if (!again || read_file(file.file()) != text) {
        cerr << "JobsFile did not read back what it saved: " << text << '\n';
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const FuzzDirectory directory("jobs-file-fuzzer");
    const JobsFile file(directory.path());
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as the whole file, as its jobs, and as a job's latest
    // backup, since it seldom makes up a bundle's name.
    check(file, input);
    check(file, R"({"jobs":[)" + input + "]}");
    check(file, R"({"jobs":[{"directory":"/a","latest":{"bundle":"sha256/)"
                    + string(hash_digits, 'a') + R"(",)" + input + "}}]}");
    return 0;
}
