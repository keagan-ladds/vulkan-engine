#pragma once

namespace veditor {

class Shell;

/// Runs the scripted check of the effect editor, VEDITOR_AUTOTEST=effects (tools/test_editor.py), then
/// quits: makes an effect, edits it in both panels, undoes, saves, opens it again and places it.
void startEffectTest(Shell& shell);
/// How it went: 0 = passed, 1 = failed or not finished.
int effectTestResult();

} // namespace veditor
