#include "ve/gameplay/Interaction.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Input.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/scene/Scene.hpp"

#include <cmath>

namespace ve {

glm::vec3 Interactable::focusPoint() const
{
    return glm::vec3(transform().worldMatrix() * glm::vec4(focusOffset, 1.0f));
}

void Interactor::setView(const glm::vec3& eye, const glm::vec3& direction)
{
    m_eye = eye;
    m_dir = glm::length(direction) > 1e-6f ? glm::normalize(direction) : glm::vec3(0, 0, -1);
}

Interactable* Interactor::findFocus() const
{
    Scene& s = gameObject().scene();
    QueryFilter filter;
    filter.layers = layers;
    // 1. Whatever the ray hits: an Interactable on that object or a parent.
    if (auto hit = physics().raycast(m_eye, m_dir, maxReach, filter)) {
        for (GameObject* o = hit->gameObject; o; o = o->transform().parent() ? &o->transform().parent()->gameObject() : nullptr) {
            if (auto* i = o->getComponent<Interactable>(); i && i->isActive() && hit->distance <= i->reach) return i;
        }
    }
    // 2. Things without colliders: the best one in the view cone that nothing blocks.
    const float minCos = std::cos(glm::radians(coneDegrees));
    Interactable* best = nullptr;
    float bestCos = minCos;
    s.forEach<Interactable>([&](Interactable& i) {
        if (!i.isActive()) return;
        const glm::vec3 to = i.focusPoint() - m_eye;
        const float d = glm::length(to);
        if (d < 1e-4f || d > std::min(i.reach, maxReach)) return;
        const float c = glm::dot(to / d, m_dir);
        if (c <= bestCos) return;
        if (auto block = physics().raycast(m_eye, to / d, d - 0.05f, filter); block && block->gameObject != &i.gameObject()) return;
        best = &i;
        bestCos = c;
    });
    return best;
}

void Interactor::update(float)
{
    if (useMainCamera) {
        if (const Camera* cam = gameObject().scene().mainCamera()) setView(cam->transform().position(), cam->transform().forward());
    }
    Interactable* now = findFocus();
    Interactable* before = focus();
    if (now != before) {
        if (before) before->focusChanged(false);
        if (now) now->focusChanged(true);
    }
    m_focus = now;
    if (!action.empty() && input().actionPressed(action)) interact();
}

Interactable* Interactor::focus() const
{
    // The focus may have been destroyed since update(), or just its component
    // removed: ComponentRef checks both without touching freed memory.
    return m_focus.get(gameObject().scene());
}

std::string Interactor::prompt() const
{
    Interactable* i = focus();
    return i ? i->currentPrompt() : std::string();
}

bool Interactor::interact()
{
    Interactable* i = focus();
    if (!i || i->currentPrompt().empty()) return false;
    i->use(gameObject());
    return true;
}

} // namespace ve

// -----------------------------------------------------------------------------
// Reflection
// -----------------------------------------------------------------------------

#include "ve/scene/Reflection.hpp"

namespace ve {

namespace {

std::vector<FieldChoice> actionChoices()
{
    std::vector<FieldChoice> out;
    for (const std::string& a : Engine::get().input().actions()) out.push_back({a, {}});
    return out;
}

} // namespace

void registerInteractionTypes(TypeRegistry& r)
{
    r.add<Interactable>("Interactable", [](TypeBuilder<Interactable>& t) {
        t.category("Gameplay").about("Lets the player use the object by looking at it. What happens then is up to game code.");
        t.field("prompt", &Interactable::prompt).tooltip("The text the player sees while looking at it, such as Open door.");
        t.field("reach", &Interactable::reach).unit("m").range(0.0f, 50.0f).speed(0.05f)
            .tooltip("How close the player must be to use it. The interactor has a limit of its own.");
        t.field("focusOffset", &Interactable::focusOffset).label("Aim point").unit("m")
            .tooltip("The spot to look at if the object has no collision, in meters from the object along its axes.");
    });
    r.add<Interactor>("Interactor", [](TypeBuilder<Interactor>& t) {
        t.category("Gameplay").about("Finds the interactable object the player looks at and uses it. Goes on the player.");
        t.field("action", &Interactor::action).label("Input action").choices(actionChoices, true).tooltip("The input that uses the object. Empty leaves it to game code.");
        t.field("maxReach", &Interactor::maxReach).label("Reach").unit("m").range(0.0f, 50.0f).tooltip("Nothing farther away than this can be used.");
        t.field("coneDegrees", &Interactor::coneDegrees).label("Aim tolerance").unit("°").range(0.0f, 90.0f)
            .tooltip("How far from the center of the view an object without collision can be and still be used.");
        t.field("useMainCamera", &Interactor::useMainCamera).tooltip("Looks from the main camera. Off lets game code set the view.");
    });
}

} // namespace ve
