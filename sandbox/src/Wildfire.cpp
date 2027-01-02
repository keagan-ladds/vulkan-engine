#include "Wildfire.hpp"

#include "Harvest.hpp"
#include "Player.hpp"
#include "SceneLookup.hpp"

#include <ve/core/Env.hpp>
#include <ve/core/Log.hpp>
#include <ve/net/Network.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Foliage.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <vfx/Vfx.hpp>
#include <vfx/Weather.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_set>

namespace savanna {

namespace {

// Foliage that burns with the grass, and comes back with it. (Trees stand it.)
constexpr const char* kSmallPlants[] = {"Shrubs", "Weeds", "Tufts", "Twigs", "Dwarf shrubs", "Green weeds", "Young thorns"};

int index(glm::ivec2 cell) { return (cell.y & 15) * 16 + (cell.x & 15); }
glm::ivec2 cornerOf(uint64_t key) { return glm::ivec2(int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key))) * 16; }

} // namespace

Wildfire::Wildfire() : GameObject("Wildfire")
{
    net().on("fire.light", [this](ve::net::PeerId, ve::net::Reader& r) {
        const auto at = r.read<glm::vec3>();
        if (r.failed() || !std::isfinite(at.x + at.y + at.z)) return;
        const glm::ivec2 c = vfx::Area::cellAt(at);
        int n = 0;
        for (int z = -1; z <= 1; ++z)
            for (int x = -1; x <= 1; ++x) n += ignite(c + glm::ivec2(x, z)) ? 1 : 0;
        if (n == 0) ve::log::info("Wildfire: nothing burns at {:.0f}, {:.0f}", at.x, at.z);
    });
}

void Wildfire::onDestroy() { net().off("fire.light"); }

void Wildfire::start()
{
    auto& share = addComponent<ve::net::NetworkObject>();
    share.replicateSaveState = true;
    auto& front = addComponent<vfx::AreaEffect>();
    front.effect = "effects/grass_fire.effect";
    front.glow = {2.2f, 0.6f, 0.08f};
    m_front = &front;
    // (Its own object: one AreaEffect each.)
    ve::GameObject& after = scene().spawn("Burnt ground");
    after.setParent(this, false);
    auto& burnt = after.addComponent<vfx::AreaEffect>();
    burnt.tint = {0.014f, 0.012f, 0.010f, 0.94f};
    burnt.grass = 0.0f;
    m_burnt = &burnt;
}

uint64_t Wildfire::key(glm::ivec2 c) { return uint64_t(uint32_t(c.x >> 4)) << 32 | uint32_t(c.y >> 4); }

uint16_t Wildfire::lit(glm::ivec2 cell) const
{
    const auto at = m_chunks.find(key(cell));
    return at == m_chunks.end() ? uint16_t(0) : at->second.lit[size_t(index(cell))];
}

uint16_t& Wildfire::litAt(glm::ivec2 cell)
{
    auto [at, fresh] = m_chunks.try_emplace(key(cell));
    if (fresh) m_ageing.push_back(at->first);
    return at->second.lit[size_t(index(cell))];
}

float Wildfire::age(uint16_t when) const { return float(m_clock - double(when - 1) * kStep); }

/// How much grass there is to burn on a square metre (0..1).
float Wildfire::fuel(glm::ivec2 cell)
{
    auto [at, fresh] = m_fuel.try_emplace(key(cell));
    if (fresh) at->second.fill(255);
    uint8_t& known = at->second[size_t(index(cell))];
    if (known != 255) return float(known) / 254.0f;
    const glm::vec2 p = glm::vec2(cell) + 0.5f;
    float sum = 0.0f;
    if (!ve::waterAt(scene(), p.x, p.y).wet)
        for (size_t i = 0; i < m_grass.size(); ++i) {
            const glm::vec4 m = m_grass[i](p); // density, colour, height, how much of it is cleared
            sum += m.x * m.z * (1.0f - m.w) * std::min(m_grassHeight[i], 1.5f);
        }
    const float f = std::clamp(sum * 1.6f, 0.0f, 1.0f);
    known = uint8_t(f * 254.0f);
    return f;
}

bool Wildfire::ignite(glm::ivec2 cell)
{
    if (m_burning.size() >= kMost) return false;
    if (m_grass.empty())
        scene().forEachActive<ve::GrassLayer>([&](ve::GrassLayer& g) {
            if (g.inWater) return;
            if (auto mask = g.maskFunction()) {
                m_grass.push_back(std::move(mask));
                m_grassHeight.push_back(g.maxHeight);
            }
        });
    if (fuel(cell) < 0.06f) return false;
    uint16_t& when = litAt(cell);
    if (when != 0 && age(when) < kGrownBy * 0.8f) return false;
    if (when == 0) ++m_chunks[key(cell)].count;
    when = uint16_t(std::min(m_clock / kStep, 65533.0) + 1.0);
    m_burning.push_back(cell);
    m_changed = true;
    return true;
}

void Wildfire::light(const glm::vec3& at)
{
    ve::net::Writer w;
    w.write(at);
    net().toServer("fire.light", w); // (offline the handler runs right away)
}

float Wildfire::burning(const glm::vec3& at) const
{
    const vfx::AreaEffect* f = m_front.get();
    return f ? f->area.get(vfx::Area::cellAt(at)) : 0.0f;
}

/// Small plants on a metre that has burnt out.
void Wildfire::burnPlants(glm::ivec2 cell)
{
    auto* plants = scene().findFirst<ve::Foliage>();
    ve::FoliageSystem* system = plants ? plants->system() : nullptr;
    Regrowth* regrowth = Regrowth::find(scene());
    if (!system || !regrowth) return;
    const glm::vec2 p = glm::vec2(cell) + 0.5f;
    const auto burn = [&](const char* name, uint32_t state) {
        const int layer = plants->layerIndex(name);
        if (layer < 0) return;
        for (const ve::FoliageInstanceInfo& i : system->instancesNear(uint32_t(layer), p, 0.7f)) {
            if (i.state != 0) continue;
            system->setState(i.id, state);
            regrowth->schedule(i.id.packed(), kGrownBy * 0.7f);
        }
    };
    for (const char* name : kSmallPlants) burn(name, ve::kFoliageRemoved);
    if (const int berries = plants->layerIndex("Berry bushes"); berries >= 0)
        if (const int picked = system->stateIndex(uint32_t(berries), "Picked"); picked > 0) burn("Berry bushes", uint32_t(picked));
}

/// One step of the host's fire.
void Wildfire::spread()
{
    const auto* weather = scene().findFirst<vfx::Weather>();
    const glm::vec4 wind = renderer().globalParam(vfx::SlotWind), sky = renderer().globalParam(vfx::SlotWeather);
    const float wet = weather ? weather->wetness() : 0.0f, rain = sky.y;
    const float dry = std::clamp(1.0f - 1.3f * std::max(wet, rain), 0.0f, 1.0f);
    const ve::Terrain* terrain = ve::Terrain::find(scene());
    std::uniform_real_distribution<float> roll(0.0f, 1.0f);
    const glm::vec2 blows = glm::vec2(wind.x, wind.y) * std::min(wind.z * 0.22f, 1.6f);
    std::vector<glm::ivec2> still;
    still.reserve(m_burning.size());
    const std::vector<glm::ivec2> now = std::move(m_burning);
    m_burning.clear();
    std::vector<glm::ivec2> caught;
    for (const glm::ivec2 c : now) {
        const float t = age(lit(c)), lasts = kBurns * (1.0f + fuel(c)) * (0.35f + 0.65f * dry);
        if (t >= lasts) {
            if (net().isServer()) burnPlants(c);
            continue;
        }
        still.push_back(c);
        if (t < 0.8f || dry <= 0.0f || !net().isServer()) continue;
        const float here = terrain ? terrain->height(float(c.x) + 0.5f, float(c.y) + 0.5f) : 0.0f;
        for (int z = -1; z <= 1; ++z)
            for (int x = -1; x <= 1; ++x) {
                if (x == 0 && z == 0) continue;
                const glm::ivec2 n = c + glm::ivec2(x, z);
                const uint16_t was = lit(n);
                if (was != 0 && age(was) < kGrownBy * 0.8f) continue;
                const float f = fuel(n);
                if (f < 0.06f) continue;
                const glm::vec2 way = glm::normalize(glm::vec2(float(x), float(z)));
                const float climb = terrain ? terrain->height(float(n.x) + 0.5f, float(n.y) + 0.5f) - here : 0.0f;
                const float chance = 0.16f * (0.35f + f) * dry * std::exp(1.5f * glm::dot(way, blows) + std::clamp(climb, -0.6f, 1.0f) * 1.2f) / (x && z ? 1.41f : 1.0f);
                if (roll(m_random) < 1.0f - std::exp(-chance * kStep * 4.0f)) caught.push_back(n);
            }
    }
    m_burning = std::move(still);
    for (const glm::ivec2 c : caught) ignite(c);
}

/// What the players see of it.
void Wildfire::show()
{
    vfx::AreaEffect *front = m_front.get(), *burnt = m_burnt.get();
    if (!front || !burnt) return;
    const auto idOf = [](glm::ivec2 c) { return uint64_t(uint32_t(c.x)) << 32 | uint32_t(c.y); };
    std::unordered_set<uint64_t> burns;
    for (const glm::ivec2 c : m_burning) {
        const float t = age(lit(c)), lasts = kBurns * (1.0f + fuel(c));
        burns.insert(idOf(c));
        front->area.set(c, std::clamp(t / 1.5f + 0.2f, 0.0f, 1.0f) * std::clamp((lasts - t) / (lasts * 0.5f), 0.02f, 1.0f) * (0.45f + 0.55f * fuel(c)));
        burnt->area.set(c, std::clamp((t - 1.0f) / 4.0f, 0.0f, 1.0f));
    }
    std::vector<glm::ivec2> out;
    front->area.forEach([&](glm::ivec2 c, float) {
        if (!burns.contains(idOf(c))) out.push_back(c);
    });
    for (const glm::ivec2 c : out) front->area.set(c, 0.0f);
    // What has burnt grows back: a few chunks at a time.
    for (size_t i = 0, n = std::min(m_ageing.size(), m_ageing.size() / 40 + 1); i < n && !m_ageing.empty(); ++i) {
        m_next = m_next % m_ageing.size();
        const uint64_t k = m_ageing[m_next];
        Chunk& chunk = m_chunks[k];
        for (int j = 0; j < kChunk * kChunk; ++j) {
            uint16_t& when = chunk.lit[size_t(j)];
            if (when == 0) continue;
            const float t = age(when);
            if (t < kBurns * 2.0f) continue;
            burnt->area.set(cornerOf(k) + glm::ivec2(j % kChunk, j / kChunk), std::clamp((kGrownBy - t) / (kGrownBy - kGrowsFrom), 0.0f, 1.0f));
            if (t >= kGrownBy) {
                when = 0;
                --chunk.count;
            }
        }
        if (chunk.count <= 0) {
            m_chunks.erase(k);
            m_ageing.erase(m_ageing.begin() + std::ptrdiff_t(m_next));
        } else ++m_next;
    }
}

void Wildfire::update(float dt)
{
    if (!m_tried && time().time > 1.0f) {
        m_tried = true;
        glm::vec2 at;
        if (const auto where = ve::env::get("SAVANNA_FIRE"); where && std::sscanf(std::string(*where).c_str(), "%f,%f", &at.x, &at.y) == 2) light({at.x, 0.0f, at.y});
    }
    // Nothing burns, nothing has burnt: nothing to do. (The clock starts anew, so it never runs out.)
    if (m_chunks.empty()) {
        m_clock = 0.0;
        return;
    }
    m_clock += dt;
    m_wait -= dt;
    m_sinceSent += dt;
    if (m_wait <= 0.0f) {
        m_wait = kStep;
        spread();
        show();
    }
    if (m_changed && m_sinceSent > 1.0f) { // (the other players hear of it once a second)
        m_changed = false;
        m_sinceSent = 0.0f;
        ++m_revision;
    }
    if (Player* p = localPlayer(scene())) {
        const glm::vec3 feet = p->transform().position();
        const ve::Terrain* t = ve::Terrain::find(scene());
        if (const float hot = burning(feet); hot > 0.25f && (!t || feet.y - t->height(feet.x, feet.z) < 1.2f)) p->damage(16.0f * hot * dt, "burnt");
    }
}

// --- Saving, and what the other players are sent ----------------------------------------

void Wildfire::saveState(ve::Json& out) const
{
    // Each chunk as text: four hex digits a metre.
    out["clock"] = m_clock;
    ve::Json chunks = ve::Json::object();
    static constexpr char kHex[] = "0123456789abcdef";
    for (const auto& [k, chunk] : m_chunks) {
        std::string text(size_t(kChunk) * kChunk * 4, '0');
        for (size_t i = 0; i < chunk.lit.size(); ++i)
            for (size_t d = 0; d < 4; ++d) text[i * 4 + d] = kHex[(chunk.lit[i] >> (12 - 4 * d)) & 15];
        chunks[std::to_string(k)] = std::move(text);
    }
    out["burnt"] = std::move(chunks);
}

void Wildfire::loadState(const ve::Json& in)
{
    m_clock = in.value("clock", 0.0);
    m_chunks.clear();
    m_burning.clear();
    m_ageing.clear();
    if (auto* f = m_front.get()) f->area.clear();
    if (auto* b = m_burnt.get()) b->area.clear();
    const ve::Json none = ve::Json::object();
    const auto burnt = in.find("burnt");
    for (const auto& [k, v] : (burnt != in.end() && burnt->is_object() ? *burnt : none).items()) {
        if (!v.is_string()) continue;
        const std::string& text = v.get_ref<const std::string&>();
        if (text.size() != size_t(kChunk) * kChunk * 4) continue;
        const uint64_t where = std::strtoull(k.c_str(), nullptr, 10);
        Chunk chunk;
        for (size_t i = 0; i < chunk.lit.size(); ++i) {
            chunk.lit[i] = uint16_t(std::strtoul(text.substr(i * 4, 4).c_str(), nullptr, 16));
            if (chunk.lit[i] == 0) continue;
            ++chunk.count;
            const glm::ivec2 cell = cornerOf(where) + glm::ivec2(int(i) % kChunk, int(i) / kChunk);
            const float t = age(chunk.lit[i]);
            if (t < kBurns * 2.0f) m_burning.push_back(cell);
            else if (auto* b = m_burnt.get()) b->area.set(cell, std::clamp((kGrownBy - t) / (kGrownBy - kGrowsFrom), 0.0f, 1.0f));
        }
        if (chunk.count == 0) continue;
        m_chunks.emplace(where, std::move(chunk));
        m_ageing.push_back(where);
    }
    m_wait = 0.0f;
}

} // namespace savanna
