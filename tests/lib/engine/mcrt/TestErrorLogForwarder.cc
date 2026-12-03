// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#include "TestErrorLogForwarder.h"

#include <mcrt_computation/engine/mcrt/ErrorLogForwarder.h>
#include <mcrt_dataio/engine/mcrt/McrtNodeInfoMapItem.h>

#include <log4cplus/logger.h>
#include <log4cplus/loggingmacros.h>

#include <sstream>
#include <string>
#include <vector>

namespace mcrt_computation {
namespace unittest {

namespace {

// A logger of its own, not the root, so that the test's messages reach only the forwarder under test.
class Forwarding
{
public:
    Forwarding()
        : mLogger(log4cplus::Logger::getInstance(LOG4CPLUS_TEXT("mcrt_computation.unittest.errorLogForwarder")))
        , mForwarder(new ErrorLogForwarder(mItem.getMcrtNodeInfo()))
        , mAppender(mForwarder)
    {
        mLogger.setAdditivity(false);
        mLogger.setLogLevel(log4cplus::TRACE_LOG_LEVEL);
        mLogger.addAppender(mAppender);
    }

    ~Forwarding()
    {
        mLogger.removeAppender(mAppender);
    }

    log4cplus::Logger& logger() { return mLogger; }
    ErrorLogForwarder& forwarder() { return *mForwarder; }

    std::vector<std::string> sent()
    {
        std::vector<std::string> lines;
        std::istringstream comment(mItem.getMcrtNodeInfo().deqGenericComment());
        std::string line;
        while (std::getline(comment, line)) {
            lines.push_back(line);
        }
        return lines;
    }

private:
    mcrt_dataio::McrtNodeInfoMapItem mItem;
    log4cplus::Logger mLogger;
    ErrorLogForwarder* mForwarder;
    log4cplus::SharedAppenderPtr mAppender;
};

} // namespace

void
TestErrorLogForwarder::testErrorsOnly()
{
    Forwarding forwarding;
    LOG4CPLUS_INFO(forwarding.logger(), "an info");
    LOG4CPLUS_WARN(forwarding.logger(), "a warning");
    LOG4CPLUS_ERROR(forwarding.logger(), "an error");
    LOG4CPLUS_FATAL(forwarding.logger(), "a fatal error");

    const std::vector<std::string> lines = forwarding.sent();
    CPPUNIT_ASSERT_EQUAL(size_t(2), lines.size());
    CPPUNIT_ASSERT_EQUAL(ErrorLogForwarder::prefix() + "Error: an error", lines[0]);
    CPPUNIT_ASSERT_EQUAL(ErrorLogForwarder::prefix() + "Fatal: a fatal error", lines[1]);
}

void
TestErrorLogForwarder::testOncePerMessage()
{
    Forwarding forwarding;
    LOG4CPLUS_ERROR(forwarding.logger(), "the same error");
    LOG4CPLUS_ERROR(forwarding.logger(), "the same error");
    CPPUNIT_ASSERT_EQUAL(size_t(1), forwarding.sent().size());

    forwarding.forwarder().reset();
    LOG4CPLUS_ERROR(forwarding.logger(), "the same error");
    CPPUNIT_ASSERT_EQUAL(size_t(1), forwarding.sent().size());
}

void
TestErrorLogForwarder::testOneLinePerMessage()
{
    Forwarding forwarding;
    LOG4CPLUS_ERROR(forwarding.logger(), "first\nsecond\r\n");

    const std::vector<std::string> lines = forwarding.sent();
    CPPUNIT_ASSERT_EQUAL(size_t(1), lines.size());
    CPPUNIT_ASSERT_EQUAL(ErrorLogForwarder::prefix() + "Error: first second", lines[0]);
}

void
TestErrorLogForwarder::testLongMessageIsCut()
{
    Forwarding forwarding;
    // A two-byte UTF-8 character straddling the cut is dropped whole.
    const std::string longText = std::string(ErrorLogForwarder::maxMessageLength() - 1, 'x') + "\xc3\xa9" + std::string(4096, 'y');
    LOG4CPLUS_ERROR(forwarding.logger(), longText);

    const std::vector<std::string> lines = forwarding.sent();
    CPPUNIT_ASSERT_EQUAL(size_t(1), lines.size());
    const std::string expected = ErrorLogForwarder::prefix() + "Error: " + std::string(ErrorLogForwarder::maxMessageLength() - 1, 'x') + " [...]";
    CPPUNIT_ASSERT_EQUAL(expected, lines[0]);
}

void
TestErrorLogForwarder::testCapSaysTheRestWereSuppressed()
{
    Forwarding forwarding;
    const size_t logged = ErrorLogForwarder::maxMessages() + 10;
    for (size_t i = 0; i < logged; ++i) {
        LOG4CPLUS_ERROR(forwarding.logger(), "error " << i);
    }
    LOG4CPLUS_ERROR(forwarding.logger(), "error 0");

    std::vector<std::string> lines = forwarding.sent();
    CPPUNIT_ASSERT_EQUAL(ErrorLogForwarder::maxMessages() + 1, lines.size());
    CPPUNIT_ASSERT_EQUAL(ErrorLogForwarder::prefix() + "Error: error " + std::to_string(ErrorLogForwarder::maxMessages() - 1),
                         lines[ErrorLogForwarder::maxMessages() - 1]);
    CPPUNIT_ASSERT(lines.back().find("suppressed") != std::string::npos);

    forwarding.forwarder().reset();
    LOG4CPLUS_ERROR(forwarding.logger(), "error after reset");
    lines = forwarding.sent();
    CPPUNIT_ASSERT_EQUAL(size_t(1), lines.size());
}

} // namespace unittest
} // namespace mcrt_computation
