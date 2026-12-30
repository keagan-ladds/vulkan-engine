#pragma once

namespace ve {
class Engine;
}

namespace veditor {

class Session;

/// Runs the scripted check named by VEDITOR_AUTOTEST in the open project (see
/// AutoTest.cpp; tools/test_editor.py runs them all), then quits. Nothing when it isn't set.
void startAutoTest(ve::Engine& engine, Session& session);
/// How the scripted check went: 0 = passed or none was asked for, 1 = failed.
int autoTestResult();

} // namespace veditor
