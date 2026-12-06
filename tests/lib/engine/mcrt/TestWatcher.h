// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cppunit/extensions/HelperMacros.h>
#include <cppunit/TestFixture.h>

namespace mcrt_computation {
namespace unittest {

class TestWatcher : public CppUnit::TestFixture
{
public:
    void setUp() {}
    void tearDown() {}

    void testBootShutDown();
    void testBootResumeShutDown();

    CPPUNIT_TEST_SUITE(TestWatcher);
    CPPUNIT_TEST(testBootShutDown);
    CPPUNIT_TEST(testBootResumeShutDown);
    CPPUNIT_TEST_SUITE_END();

private:
    void bootLoop(bool resume) const;
};

} // namespace unittest
} // namespace mcrt_computation
