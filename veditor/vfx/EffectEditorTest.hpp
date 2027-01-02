#pragma once

namespace veditor {

class EffectWindow;

/// Runs the scripted check of the effect editor when VEDITOR_AUTOTEST is set (tools/test_editor.py,
/// "effects"), then quits: makes an effect, edits it in both panels, undoes, saves, opens another.
void startEffectEditorTest(EffectWindow& window);
/// How it went: 0 = passed, 1 = failed or not finished.
int effectEditorTestResult();

} // namespace veditor
