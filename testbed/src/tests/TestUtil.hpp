#pragma once

// Small helpers shared by the tests.

#include "Testbed.hpp"

#include <ve/physics/Physics.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Transform.hpp>

#include <string>

namespace tb {

/// A coloured box with a mesh (and a dynamic body unless `type` says otherwise).
/// @param halfExtents half the size along each axis (m)
inline ve::GameObject& box(Context& ctx, const std::string& name, const glm::vec3& position, const glm::vec3& halfExtents,
                           const glm::vec4& color, ve::BodyType type = ve::BodyType::Dynamic, bool body = true)
{
    ve::Renderer& r = ve::GameObject::renderer();
    auto mat = r.createStandardMaterial();
    mat->setBaseColor(color).setRoughness(0.7f);
    ve::GameObject& o = ctx.spawn(name);
    o.transform().setPosition(position);
    o.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(halfExtents * 2.0f)), mat);
    if (body) o.addComponent<ve::Rigidbody>(ve::Collider::box(halfExtents), type);
    return o;
}

/// The first object named `name` at or below `o` (depth first), or null.
inline ve::GameObject* findBelow(ve::GameObject& o, const std::string& name)
{
    if (o.name() == name) return &o;
    for (ve::Transform* c : o.transform().children())
        if (ve::GameObject* f = findBelow(c->gameObject(), name)) return f;
    return nullptr;
}

} // namespace tb
