#include "ai/Faction.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Log.hpp>
#include <ve/scene/Transform.hpp>

#include <algorithm>

namespace savanna {

std::vector<ve::FieldChoice> factionChoices()
{
    std::vector<ve::FieldChoice> out;
    for (const FactionInfo& f : FactionTable::get().factions()) out.push_back({f.id, f.name});
    return out;
}

VE_REGISTER_TYPE(Faction, "Faction")
{
    t.category("AI");
    t.field("faction", &Faction::id).choices(factionChoices).tooltip("the faction's id in ai/factions.json, e.g. ridge_volunteers");
}

const char* stanceName(Stance s)
{
    switch (s) {
    case Stance::Hostile: return "hostile";
    case Stance::Wary: return "wary";
    case Stance::Neutral: return "neutral";
    case Stance::Friendly: return "friendly";
    }
    return "?";
}

FactionTable& FactionTable::get()
{
    static FactionTable table;
    table.refresh();
    return table;
}

void FactionTable::refresh()
{
    const uint64_t generation = ve::DataAssets::generation();
    if (generation == m_assetGeneration) return;
    m_assetGeneration = generation;
    const auto json = ve::DataAssets::get(kPath);
    if (json && !json->is_null() && !load(*json)) ve::log::warn("FactionTable: {} has no \"factions\" array", kPath);
}

bool FactionTable::load(const ve::Json& json)
{
    if (!json.is_object() || !json.contains("factions") || !json["factions"].is_array()) return false;
    std::vector<FactionInfo> factions;
    for (const ve::Json& f : json["factions"]) {
        FactionInfo info;
        info.id = f.value("id", std::string());
        if (info.id.empty()) continue;
        info.name = f.value("name", info.id);
        info.combatant = f.value("combatant", true);
        if (f.contains("color") && f["color"].is_array() && f["color"].size() >= 3)
            info.color = {f["color"][0].get<float>(), f["color"][1].get<float>(), f["color"][2].get<float>()};
        factions.push_back(std::move(info));
    }
    m_factions = std::move(factions);
    const size_t n = m_factions.size();
    m_base.assign(n * n, 0.0f);
    for (size_t i = 0; i < n; ++i) m_base[i * n + i] = 100.0f;
    if (json.contains("relations") && json["relations"].is_array()) {
        for (const ve::Json& r : json["relations"]) {
            const int from = index(r.value("from", std::string())), to = index(r.value("to", std::string()));
            if (from < 0 || to < 0 || from == to) {
                ve::log::warn("FactionTable: a relation names an unknown faction ({} -> {})", r.value("from", std::string()),
                              r.value("to", std::string()));
                continue;
            }
            m_base[size_t(from) * n + size_t(to)] = std::clamp(r.value("reputation", 0.0f), -100.0f, 100.0f);
        }
    }
    ++m_version;
    return true;
}

int FactionTable::index(std::string_view id) const
{
    for (size_t i = 0; i < m_factions.size(); ++i)
        if (m_factions[i].id == id) return int(i);
    return -1;
}

const FactionInfo* FactionTable::info(int index) const
{
    return index >= 0 && index < count() ? &m_factions[size_t(index)] : nullptr;
}

float FactionTable::reputation(int from, int to) const
{
    if (from < 0 || to < 0 || from >= count() || to >= count()) return 0.0f;
    if (from == to) return 100.0f;
    float r = m_base[size_t(from) * m_factions.size() + size_t(to)];
    if (const auto it = m_adjust.find({m_factions[size_t(from)].id, m_factions[size_t(to)].id}); it != m_adjust.end()) r += it->second;
    return std::clamp(r, -100.0f, 100.0f);
}

Stance FactionTable::stance(int from, int to) const
{
    if (from >= 0 && from == to) return Stance::Friendly;
    const float r = reputation(from, to);
    if (r <= -50.0f) return Stance::Hostile;
    if (r < 0.0f) return Stance::Wary;
    if (r < 50.0f) return Stance::Neutral;
    return Stance::Friendly;
}

bool FactionTable::hostile(int from, int to) const
{
    return stance(from, to) == Stance::Hostile && combatant(to);
}

bool FactionTable::combatant(int index) const
{
    const FactionInfo* f = info(index);
    return !f || f->combatant;
}

void FactionTable::adjust(int from, int to, float delta)
{
    if (from < 0 || to < 0 || from >= count() || to >= count() || from == to) return;
    // Keep the adjustment such that the result stays within -100..100.
    const float now = reputation(from, to), target = std::clamp(now + delta, -100.0f, 100.0f);
    m_adjust[{m_factions[size_t(from)].id, m_factions[size_t(to)].id}] += target - now;
    ++m_version;
}

void FactionTable::resetAdjustments()
{
    m_adjust.clear();
    ++m_version;
}

ve::Json FactionTable::saveAdjustments() const
{
    ve::Json out = ve::Json::array();
    for (const auto& [key, delta] : m_adjust) out.push_back({key.first, key.second, delta});
    return out;
}

void FactionTable::loadAdjustments(const ve::Json& saved)
{
    m_adjust.clear();
    if (saved.is_array())
        for (const ve::Json& e : saved)
            if (e.is_array() && e.size() == 3 && e[0].is_string() && e[1].is_string() && e[2].is_number())
                m_adjust[{e[0].get<std::string>(), e[1].get<std::string>()}] = e[2].get<float>();
    ++m_version;
}

int Faction::index() const
{
    const FactionTable& table = FactionTable::get();
    if (m_cachedVersion != table.version() || m_cachedId != id) {
        m_cachedId = id;
        m_cachedIndex = table.index(id);
        m_cachedVersion = table.version();
    }
    return m_cachedIndex;
}

const Faction* Faction::of(const ve::GameObject& object)
{
    for (const ve::Transform* t = &object.transform(); t; t = t->parent())
        if (const Faction* f = t->gameObject().getComponent<Faction>(); f && !f->isRemoved()) return f;
    return nullptr;
}

int Faction::indexOf(const ve::GameObject& object)
{
    const Faction* f = of(object);
    return f ? f->index() : -1;
}

} // namespace savanna
