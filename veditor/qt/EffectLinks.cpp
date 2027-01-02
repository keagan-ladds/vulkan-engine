// What the editor itself has to do with effect files: it opens them in the effect
// editor, a program of its own (veditor/vfx), and turns older objects into them.

#include "GameRun.hpp"
#include "Session.hpp"
#include "Shell.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Process.hpp>
#include <ve/scene/GameObject.hpp>
#include <vfx/Effect.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>

#include <QPushButton>

#include <cctype>

namespace veditor {

namespace {

using ve::DataAssets;

/// In the project's effect editor: it is started, or the one that is open shows it (OneWindow.hpp).
void openEffect(Shell& shell, const std::string& path)
{
    if (shell.testAttribute(Qt::WA_DontShowOnScreen)) { // (nobody would see it, or close it)
        shell.editor().showStatus("The effect editor is a window of its own, which an editor without a window doesn't open", 5.0f);
        return;
    }
    const bool ok = ve::Process::startDetached(programFolder() / effectEditorProgram(), {shell.session().project().folder.string(), path});
    shell.editor().showStatus(ok ? "Opening " + path + " in the effect editor" : std::string("Can't start ") + effectEditorProgram(), 5.0f);
}

/// Below a ParticleEmitter or Fire: goes on with it as an effect file, with all an effect can have.
template <class T>
QWidget* toEffectButton(Shell& shell, const std::vector<ve::GameObject*>& objects)
{
    if (objects.size() != 1) return nullptr;
    auto* button = new QPushButton("Convert to effect file");
    button->setObjectName("toEffect");
    button->setToolTip("Creates an effect file that looks nearly the same and uses it here.");
    QObject::connect(button, &QPushButton::clicked, &shell, [&shell] {
        ve::Editor& ed = shell.editor();
        ve::GameObject* o = ed.selected();
        T* from = o ? o->getComponent<T>() : nullptr;
        if (!from) return;
        std::string name;
        for (const char c : o->name()) name += std::isalnum(uint8_t(c)) ? char(std::tolower(uint8_t(c))) : '_';
        std::string path = "effects/" + name + ".effect";
        for (int i = 2; DataAssets::exists(path); ++i) path = "effects/" + name + "_" + std::to_string(i) + ".effect";
        if (!ed.createAsset(path, vfx::effectOf(*from))) return;
        ed.beginChange();
        from->enabled = false;
        auto& player = o->addComponent<vfx::EffectPlayer>();
        player.persistent = true;
        player.effect = path;
        ed.endChange("Convert to effect file");
        ed.openAsset(path);
    }, Qt::QueuedConnection); // (the inspector makes its rows, and this button, again)
    return button;
}

} // namespace

const char* effectEditorProgram()
{
#ifdef _WIN32
    return "vfxeditor.exe";
#else
    return "vfxeditor";
#endif
}

void addEffects(Shell& shell)
{
    shell.addInspectorPart("ParticleEmitter", toEffectButton<vfx::ParticleEmitter>);
    shell.addInspectorPart("Fire", toEffectButton<vfx::Fire>);
    shell.setOpener(".effect", [&shell](const std::string& path) { openEffect(shell, path); });
}

} // namespace veditor
