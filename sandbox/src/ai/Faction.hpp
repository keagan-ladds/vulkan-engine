#pragma once

// =============================================================================
// Factions - who is on which side (docs/19-npc-architecture.md).
//
// The factions and how each feels about the others are data, ai/factions.json:
// a reputation from -100 to 100 per (from, to) pair, one-way, 0 when unlisted.
// The stance follows from it. The player is a faction like any other, so the
// same code handles "the patrol meets the player" and "the patrol meets a
// rival outpost".
//
//   const FactionTable& t = FactionTable::get();
//   if (t.hostile(Faction::indexOf(me), Faction::indexOf(other))) ...
//   FactionTable::get().adjust(villagers, player, -30.0f);   // they saw that
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/Reflection.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace savanna {

/// How one faction regards another, from its reputation.
enum class Stance : uint8_t {
    Hostile,  ///< reputation -50 or below: attacks on sight
    Wary,     ///< -49 to -1: watches, investigates, doesn't open fire
    Neutral,  ///< 0 to 49 (and unknown factions)
    Friendly, ///< 50 or above, and always towards its own faction
};

/// A stance's name for logs and the debug overlay ("hostile", "wary", ...).
const char* stanceName(Stance s);

/// One faction, as ai/factions.json describes it.
struct FactionInfo {
    std::string id;              ///< what Faction components name it by, e.g. "ridge_volunteers"
    std::string name;            ///< shown to the player, e.g. "Ridge Volunteers"
    bool combatant = true;       ///< false: never a threat, others don't attack it (civilians)
    glm::vec3 color{1.0f};       ///< the debug overlay's colour for it (linear RGB 0-1)
};

/// The factions and their reputations with each other. One table for the game
/// (get()); main thread.
class FactionTable {
public:
    /// Where get() loads the table from (a data asset path).
    static constexpr const char* kPath = "ai/factions.json";

    /// The game's table, loaded from kPath on first use and again whenever the
    /// file changes (adjust()ments are kept across a reload).
    static FactionTable& get();

    /// Replaces the factions and base reputations with `json` (kPath's format) and
    /// keeps adjust()ments. Returns false (and keeps nothing it couldn't read) if
    /// `json` isn't an object with a "factions" array.
    bool load(const ve::Json& json);

    /// The faction's index for the other calls, or -1 if there is no such faction.
    int index(std::string_view id) const;
    /// The faction at `index`, or null if it is out of range.
    const FactionInfo* info(int index) const;
    /// How many factions there are.
    int count() const { return int(m_factions.size()); }
    /// All of them, in the file's order.
    const std::vector<FactionInfo>& factions() const { return m_factions; }
    /// Bumps whenever the table is reloaded or adjusted (to refresh caches).
    uint64_t version() const { return m_version; }

    /// How `from` feels about `to`: -100 to 100. 100 for a faction towards itself,
    /// 0 for unknown factions (-1) and unlisted pairs.
    float reputation(int from, int to) const;
    /// `from`'s stance towards `to` (from reputation()).
    Stance stance(int from, int to) const;
    /// Whether `from` attacks `to` on sight: hostile, and `to` is a combatant.
    bool hostile(int from, int to) const;
    /// Whether the faction is a combatant (unknown factions: yes).
    bool combatant(int index) const;

    /// Changes how `from` feels about `to` by `delta` (the result is kept within
    /// -100..100). Does nothing for unknown factions or a faction towards itself.
    void adjust(int from, int to, float delta);
    /// Forgets every adjust(): back to the file's reputations.
    void resetAdjustments();
    /// Every adjust()ment as JSON for a save game: [[from id, to id, delta], ...].
    ve::Json saveAdjustments() const;
    /// Replaces the adjust()ments with ones saveAdjustments() wrote (an empty or
    /// malformed value leaves none; factions not in the file are kept anyway).
    void loadAdjustments(const ve::Json& saved);

private:
    void refresh(); ///< reloads kPath when the data assets changed
    std::vector<FactionInfo> m_factions;
    std::vector<float> m_base;                     ///< count x count, [from * count + to]
    std::map<std::pair<std::string, std::string>, float> m_adjust; ///< by id, so they survive a reload
    uint64_t m_version = 1;
    uint64_t m_assetGeneration = ~0ull;
};

/// The factions to choose from in the editor (ve::FieldRef::choices).
std::vector<ve::FieldChoice> factionChoices();

/// The side an object is on: put it on the player, NPCs, occupied vehicles and
/// outposts. Faction::of() also finds it on a parent.
class Faction : public ve::Component {
public:
    /// The faction's id in ai/factions.json, e.g. "ridge_volunteers" ("" or an
    /// unknown id: neutral towards everyone, a combatant).
    std::string id;

    Faction() = default;
    /// A component of faction `factionId`.
    explicit Faction(std::string factionId) : id(std::move(factionId)) {}

    /// Its index in FactionTable::get() (-1 for an unknown id); cached.
    int index() const;

    /// The Faction on `object` or its nearest parent that has one, or null.
    static const Faction* of(const ve::GameObject& object);
    /// Faction::of(object)'s index, or -1 if it has none.
    static int indexOf(const ve::GameObject& object);

private:
    mutable std::string m_cachedId;
    mutable int m_cachedIndex = -1;
    mutable uint64_t m_cachedVersion = 0;
};

} // namespace savanna
