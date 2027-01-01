// The component tools/test_editor.py writes into a project, changes and reloads.
#include <ve/ve.hpp>

class Spin : public ve::Component {
public:
    float speed = 1.0f;
    //EXTRA_MEMBER
    int updates = 0;

    int answer() const { return 1; } // ANSWER
    void update(float dt) override
    {
        ++updates;
        transform().rotate(glm::vec3(0.0f, 1.0f, 0.0f), speed * dt);
    }
};

VE_REGISTER_TYPE(Spin, "Spin")
{
    t.category("Game");
    t.field("speed", &Spin::speed).range(-10.0f, 10.0f);
    t.property("answer", ve::FieldKind::Int, [](const Spin& s) { return ve::Json(s.answer()); }, [](Spin&, const ve::Json&) {}).readOnly();
    //EXTRA_FIELD
}

/// A kind of asset of the game's own: files of it are made and edited in the editor.
struct Potion {
    std::string name;
    float heals = 25.0f;
};

VE_REGISTER_TYPE(Potion, "Potion")
{
    t.category("Game").asset({.extension = ".potion", .title = "Potion"});
    t.field("heals", &Potion::heals).range(0.0f, 100.0f);
}
