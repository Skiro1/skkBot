#include "logger.hpp"
#include "core/paths.hpp"
#include "utils.hpp"

#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <vector>

using namespace geode::prelude;
using namespace skkbot2;

Logger& Logger::get() {
    static Logger instance;
    return instance;
}

Logger::Logger()
    : m_level(None)
    , m_fileLogging(false)
    , m_splitFiles(false)
    , m_sessionMode(SessionMode::None) {
}

Logger::~Logger() {
    {
        std::lock_guard<std::mutex> lock(m_queueMu);
        m_stop = true;
    }
    m_cv.notify_all();
    if (m_writer.joinable()) {
        m_writer.join();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_file.is_open()) {
        m_file.flush();
        m_file.close();
    }
    if (m_fileRecord.is_open()) {
        m_fileRecord.flush();
        m_fileRecord.close();
    }
    if (m_filePlay.is_open()) {
        m_filePlay.flush();
        m_filePlay.close();
    }
}

void Logger::ensureWriterStarted() {
    if (m_writerStarted) return;
    std::lock_guard<std::mutex> lock(m_queueMu);
    if (m_writerStarted || m_stop) return;
    m_writerStarted = true;
    m_writer = std::thread([this]() { writerLoop(); });
}

void Logger::writerLoop() {
    std::vector<LogEntry> batch;
    batch.reserve(256);

    while (true) {
        uint64_t batchEndSeq = 0;
        bool doFlush = false;
        {
            std::unique_lock<std::mutex> lock(m_queueMu);
            m_cv.wait(lock, [this]() {
                return m_stop || !m_queue.empty() || m_flushRequested;
            });
            if (!m_queue.empty()) {
                batch.reserve(std::max(batch.capacity(), m_queue.size()));
                while (!m_queue.empty()) {
                    batch.push_back(std::move(m_queue.front()));
                    m_queue.pop_front();
                }
            }
            batchEndSeq = m_enqueuedSeq;
            doFlush = m_flushRequested || m_stop;
            m_flushRequested = false;
            if (m_stop && batch.empty()) {
                m_flushedSeq = batchEndSeq;
                m_flushCv.notify_all();
                break;
            }
        }

        bool sawWarnOrError = false;
        for (const auto& entry : batch) {
            if (entry.level >= Info) {
                geode::log::info("{}", entry.text);
            }
            if (!entry.writeFile) continue;
            if (entry.level >= Warn) sawWarnOrError = true;
            std::lock_guard<std::mutex> lock(m_mutex);
            if (std::ofstream* f = selectLogFile(entry.session); f && f->is_open()) {
                *f << entry.text << '\n';
            }
        }
        batch.clear();

        if (doFlush || sawWarnOrError) {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_file.is_open()) m_file.flush();
            if (m_fileRecord.is_open()) m_fileRecord.flush();
            if (m_filePlay.is_open()) m_filePlay.flush();
        }

        {
            std::lock_guard<std::mutex> lock(m_queueMu);
            m_flushedSeq = batchEndSeq;
        }
        m_flushCv.notify_all();
    }
}

void Logger::setLevel(Level level) {
    m_level = level;
}

Logger::Level Logger::getLevel() const {
    return m_level;
}

void Logger::setFileLogging(bool enabled) {
    m_fileLogging = enabled;
    if (enabled) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_file.is_open()) {
            openLogFile();
        }
    }
}

bool Logger::isFileLogging() const {
    return m_fileLogging;
}

void Logger::setSplitFiles(bool enabled) {
    if (m_splitFiles == enabled) return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_splitFiles = enabled;
        if (m_fileRecord.is_open()) m_fileRecord.close();
        if (m_filePlay.is_open()) m_filePlay.close();
    }
    if (enabled) {
        log(Info, "SPLIT_LOG: Record/Play now routed to skkbot2_record.log / skkbot2_play.log");
    } else {
        log(Info, "SPLIT_LOG: Record/Play routed back to skkbot2.log");
    }
}

bool Logger::isSplitFiles() const {
    return m_splitFiles;
}

void Logger::setSessionMode(SessionMode mode) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionMode = mode;
}

void Logger::flush() {
    if (m_writerStarted) {
        std::unique_lock<std::mutex> lock(m_queueMu);
        const uint64_t target = m_enqueuedSeq;
        m_flushRequested = true;
        m_cv.notify_all();
        m_flushCv.wait_for(lock, std::chrono::milliseconds(500), [this, target]() {
            return m_flushedSeq >= target || m_stop;
        });
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_file.is_open()) m_file.flush();
    if (m_fileRecord.is_open()) m_fileRecord.flush();
    if (m_filePlay.is_open()) m_filePlay.flush();
}

std::ofstream* Logger::selectLogFile(SessionMode session) {
    if (!m_splitFiles || session == SessionMode::None || !m_fileLogging) {
        return &m_file;
    }
    namespace fs = std::filesystem;
    const char* name = (session == SessionMode::Record)
        ? "skkbot2_record.log" : "skkbot2_play.log";
    std::ofstream& target = (session == SessionMode::Record)
        ? m_fileRecord : m_filePlay;
    if (!target.is_open()) {
        fs::path logPath = skkbot2::paths::logFile(name);
        target.open(logPath, std::ios::app);
    }
    return &target;
}

void Logger::openLogFile() {
    namespace fs = std::filesystem;
    fs::path logPath = skkbot2::paths::logFile(skkbot2::paths::kMainLogName);

    m_file.open(logPath, std::ios::app);
    if (!m_file.is_open()) {
        geode::log::info("Failed to open log file: {}", skk::pathToUtf8(logPath));
    }
}

void Logger::log(Level level, const std::string& msg) {
    if (level < m_level) return;

    const char* levelStrs[] = { "DEBUG", "INFO", "WARN", "ERROR" };
    const char* levelStr = (level >= 0 && level <= 3) ? levelStrs[level] : "???";

    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;

    std::time_t timeT = std::chrono::system_clock::to_time_t(now);
    thread_local std::time_t s_lastTimeT = -1;
    thread_local std::tm s_lastTm{};
    if (timeT != s_lastTimeT) {
        s_lastTimeT = timeT;
        localtime_s(&s_lastTm, &timeT);
    }
    const std::tm& tm = s_lastTm;

    std::string output = fmt::format(
        "[{:02d}:{:02d}:{:02d}.{:03d}] [{}] {}",
        tm.tm_hour, tm.tm_min, tm.tm_sec,
        static_cast<long long>(ms.count()), levelStr, msg);

    ensureWriterStarted();
    {
        std::lock_guard<std::mutex> lock(m_queueMu);
        if (m_queue.size() < 65536) {
            m_queue.push_back(LogEntry{
                level,
                std::move(output),
                m_fileLogging,
                m_sessionMode
            });
            ++m_enqueuedSeq;
        }
    }
    m_cv.notify_one();
}
