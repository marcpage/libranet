#include "StdOutOutput.hpp"

#include <cstdio> // IWYU pragma: keep (stdout)

#include "StreamOutput.hpp"

namespace logger {

StdOutOutput::StdOutOutput()
    : StreamOutput(stdout, "stdout", Closing::LeaveOpen) {
}

} // namespace logger
