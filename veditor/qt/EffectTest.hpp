#pragma once

namespace veditor {

class Shell;

/// Runs the scripted check of effects in the editor, VEDITOR_AUTOTEST=effects (tools/test_editor.py), then
/// quits: opening one asks for the effect editor (whose own check is vfx/EffectEditorTest.cpp), one is placed and
/// plays, a Fire is turned into a file.
void startEffectTest(Shell& shell);
/// How it went: 0 = passed, 1 = failed or not finished.
int effectTestResult();

} // namespace veditor
