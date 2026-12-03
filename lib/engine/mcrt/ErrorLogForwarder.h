// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <log4cplus/appender.h>

#include <mutex>
#include <set>
#include <string>

namespace mcrt_dataio {
class McrtNodeInfo;
}

namespace mcrt_computation {

//
// Sends the errors and fatal errors logged in this process (a shader that cannot open its texture,
// say) to the client as generic comments, each line starting with prefix(). Without it they reach
// only this process's console, and a client in another process never learns why a render is wrong.
// A message is sent once until reset(), cut to maxMessageLength() bytes; at most maxMessages() are
// sent between resets, followed by one line saying the rest were suppressed.
//
class ErrorLogForwarder : public log4cplus::Appender
{
public:
    explicit ErrorLogForwarder(mcrt_dataio::McrtNodeInfo& nodeInfo);
    ~ErrorLogForwarder() override;

    void close() override;

    void reset();

    static const std::string& prefix();
    static size_t maxMessages() { return 64; }
    static size_t maxMessageLength() { return 1024; }

protected:
    void append(const log4cplus::spi::InternalLoggingEvent& event) override;

private:
    mcrt_dataio::McrtNodeInfo& mNodeInfo;
    std::mutex mMutex;
    std::set<std::string> mSent;
    bool mCapReported {false};
};

} // namespace mcrt_computation
