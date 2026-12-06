// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cppunit/extensions/HelperMacros.h>
#include <cppunit/TestFixture.h>

namespace mcrt_computation {
namespace unittest {

class TestErrorLogForwarder : public CppUnit::TestFixture
{
public:
    void setUp() {}
    void tearDown() {}

    void testErrorsOnly();
    void testOncePerMessage();
    void testOneLinePerMessage();
    void testLongMessageIsCut();
    void testCapSaysTheRestWereSuppressed();

    CPPUNIT_TEST_SUITE(TestErrorLogForwarder);
    CPPUNIT_TEST(testErrorsOnly);
    CPPUNIT_TEST(testOncePerMessage);
    CPPUNIT_TEST(testOneLinePerMessage);
    CPPUNIT_TEST(testLongMessageIsCut);
    CPPUNIT_TEST(testCapSaysTheRestWereSuppressed);
    CPPUNIT_TEST_SUITE_END();
};

} // namespace unittest
} // namespace mcrt_computation
