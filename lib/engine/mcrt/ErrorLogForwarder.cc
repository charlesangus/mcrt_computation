// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0
#include "ErrorLogForwarder.h"

#include <mcrt_dataio/engine/mcrt/McrtNodeInfo.h>

#include <log4cplus/loglevel.h>
#include <log4cplus/spi/loggingevent.h>
#include <log4cplus/tstring.h>

namespace mcrt_computation {

ErrorLogForwarder::ErrorLogForwarder(mcrt_dataio::McrtNodeInfo& nodeInfo)
    : mNodeInfo(nodeInfo)
{
    setName(LOG4CPLUS_TEXT("mcrtErrorLogForwarder"));
}

ErrorLogForwarder::~ErrorLogForwarder()
{
    destructorImpl();
}

void
ErrorLogForwarder::close()
{
    closed = true;
}

void
ErrorLogForwarder::reset()
{
    std::lock_guard<std::mutex> lock(mMutex);
    mSent.clear();
}

// static function
const std::string&
ErrorLogForwarder::prefix()
{
    static const std::string text = "mcrt log: ";
    return text;
}

void
ErrorLogForwarder::append(const log4cplus::spi::InternalLoggingEvent& event)
{
    const log4cplus::LogLevel level = event.getLogLevel();
    if (level < log4cplus::ERROR_LOG_LEVEL) {
        return;
    }
    std::string text = LOG4CPLUS_TSTRING_TO_STRING(event.getMessage());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    if (text.empty()) {
        return;
    }
    // A generic comment is a list of lines: a message spanning several would be cut apart.
    for (char& c : text) {
        if (c == '\n' || c == '\r') {
            c = ' ';
        }
    }
    const std::string line = prefix() + (level >= log4cplus::FATAL_LOG_LEVEL ? "Fatal: " : "Error: ") + text;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mSent.size() >= maxMessages() || !mSent.insert(line).second) {
            return;
        }
    }
    mNodeInfo.enqGenericComment(line);
}

} // namespace mcrt_computation
