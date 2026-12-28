#include "ai/Brain.hpp"

#include <cstdio>

namespace savanna {

void Brain::think(Npc& npc)
{
    m_scores.resize(m_goals.size());
    Goal* best = nullptr;
    float bestScore = 0.0f, currentScore = 0.0f;
    for (size_t i = 0; i < m_goals.size(); ++i) {
        m_scores[i] = m_goals[i]->score(npc);
        if (m_goals[i].get() == m_current) currentScore = m_scores[i];
        if (m_scores[i] > bestScore) best = m_goals[i].get(), bestScore = m_scores[i];
    }
    if (best == m_current) return;
    if (m_current && best && bestScore < currentScore + hysteresis) return;
    if (m_current) m_current->exit(npc);
    m_current = best;
    ++m_switches;
    if (m_current) m_current->enter(npc);
}

void Brain::update(Npc& npc, float dt)
{
    if ((m_untilThink -= dt) <= 0.0f || !m_current) {
        m_untilThink = thinkInterval;
        think(npc);
    }
    if (m_current && !m_current->update(npc, dt)) {
        m_current->exit(npc);
        m_current = nullptr;
        m_untilThink = 0.0f; // pick again next frame
    }
}

void Brain::reset(Npc& npc)
{
    if (m_current) m_current->exit(npc);
    m_current = nullptr;
    m_untilThink = 0.0f;
}

std::string Brain::scores() const
{
    std::string s;
    for (size_t i = 0; i < m_goals.size() && i < m_scores.size(); ++i) {
        char b[48];
        std::snprintf(b, sizeof b, "%s%s %.2f", s.empty() ? "" : "  ", m_goals[i]->name(), double(m_scores[i]));
        s += b;
    }
    return s;
}

Goal* Brain::find(const std::string& name) const
{
    for (const auto& g : m_goals)
        if (name == g->name()) return g.get();
    return nullptr;
}

} // namespace savanna
