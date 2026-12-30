// Mistakes on purpose (tools/test_editor.py): what the editor must survive.
#include <ve/ve.hpp>

#include <cstdlib>
#include <stdexcept>

// The optimiser and the compiler's warnings mustn't see through them.
static int* volatile g_null = nullptr;
static volatile int g_zero = 0;

static int endless(int n) { return n == -1 ? 0 : endless(n + 1) + n; }

class Mistake : public ve::Component {
public:
    std::string kind;
    void update(float) override
    {
        if (kind == "null") *g_null = 1; // LINE null
        if (kind == "divide") g_zero = 1 / g_zero;
        if (kind == "stack") g_zero = endless(1);
        if (kind == "throw") throw std::runtime_error("thrown on purpose");
    }
};
VE_REGISTER_TYPE(Mistake, "Mistake") { t.field("kind", &Mistake::kind); }

class TestGame : public ve::GameModule {
    void start(ve::Engine&) override { ve::log::info("TestGame starts"); }
    void sceneLoaded(ve::Engine& engine, const std::vector<ve::GameObject*>& roots) override
    {
        ve::log::info("TestGame: the scene is in place, {} roots", roots.size());
        engine.scene().spawn("Player");
        const char* how = std::getenv("VE_TEST_GAME");
        const std::string kind = how ? how : "";
        if (kind == "quit") engine.quit();
        if (kind == "null") *g_null = 1; // LINE player
        if (kind == "abort") std::abort();
        if (kind == "loop")
            while (g_zero == 0) {}
        if (kind == "heap") {
            char* volatile p = static_cast<char*>(std::malloc(16));
            for (int i = -32; i < 64; ++i) p[i] = 1;
            std::free(p);
            std::free(std::malloc(16));
        }
    }
    void stop(ve::Engine&) override { ve::log::info("TestGame stops"); }
};
VE_GAME_MODULE(TestGame)
