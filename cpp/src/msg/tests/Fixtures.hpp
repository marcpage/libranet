#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"

namespace fixtures {

// Keeps the lines logged while it exists, from whichever thread logs them.
class KeptLog {
public:
    KeptLog();
    ~KeptLog();

    [[nodiscard]] std::vector<std::string> lines() const;

    KeptLog(const KeptLog&) = delete;
    KeptLog& operator=(const KeptLog&) = delete;
    KeptLog(KeptLog&&) = delete;
    KeptLog& operator=(KeptLog&&) = delete;

private:
    struct Kept {
        std::mutex mutex;
        std::vector<std::string> lines; // Guarded by mutex
    };

    class Output : public logger::ILogOutput {
    public:
        explicit Output(std::shared_ptr<Kept> kept)
            : m_kept(std::move(kept)) {}

        void log(std::string_view line) override {
            const std::scoped_lock lock(m_kept->mutex);

            m_kept->lines.emplace_back(line);
        }

    private:
        std::shared_ptr<Kept> m_kept;
    };

    std::shared_ptr<Kept> m_kept = std::make_shared<Kept>();
};

inline KeptLog::KeptLog() {
    logger::Logger::remove_all_outputs();
    logger::Logger::add_output(std::make_unique<Output>(m_kept));
    logger::Logger::reset_levels(logger::Logger::Level::Error);
}

inline KeptLog::~KeptLog() {
    logger::Logger::remove_all_outputs();
}

inline std::vector<std::string> KeptLog::lines() const {
    const std::scoped_lock lock(m_kept->mutex);

    return m_kept->lines;
}

} // namespace fixtures
