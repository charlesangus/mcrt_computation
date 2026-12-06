// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#include "TestErrorLogForwarder.h"
#include "TestWatcher.h"

#include <cppunit/extensions/HelperMacros.h>
#include <cppunit/TestFixture.h>
#include <scene_rdl2/pdevunit/pdevunit.h>

int
main(int argc, char** argv)
{
    using namespace mcrt_computation::unittest;

    CPPUNIT_TEST_SUITE_REGISTRATION(TestErrorLogForwarder);
    CPPUNIT_TEST_SUITE_REGISTRATION(TestWatcher);

    return pdevunit::run(argc, argv);
}
