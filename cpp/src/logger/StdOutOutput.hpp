#pragma once

#include "StreamOutput.hpp"

namespace logger {

class StdOutOutput : public StreamOutput {
public:
    StdOutOutput();
};

} // namespace logger
