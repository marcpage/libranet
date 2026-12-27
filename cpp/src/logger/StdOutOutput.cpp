#include "StdOutOutput.hpp"

#include <cstdio>

#include "StreamOutput.hpp"

namespace logger {

StdOutOutput::StdOutOutput()
    : StreamOutput(stdout, "stdout", Closing::LeaveOpen) {
}

} // namespace logger
