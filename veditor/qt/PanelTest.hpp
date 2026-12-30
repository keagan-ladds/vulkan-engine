#pragma once

namespace veditor {

class Shell;

/// Runs the scripted check of the window itself, VEDITOR_AUTOTEST=panels (tools/test_editor.py), then
/// quits: clicks and types in the panels, and looks at the scene. The other checks are AutoTest.hpp's.
void startPanelTest(Shell& shell);
/// How it went: 0 = passed, 1 = failed or not finished.
int panelTestResult();

} // namespace veditor
