#pragma once

// Settings - reads the world builder's JSON files strictly: every mistake
// (wrong type, out of range, misspelt) is an error that says where it is.

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <set>
#include <stdexcept>
#include <string>

namespace ve::worldgen {

using Json = nlohmann::json;

/// Reads one JSON object's settings. A setting that isn't there leaves its
/// variable alone; a wrong one throws std::runtime_error naming the place.
class Settings {
public:
    /// @param where what the object is, for messages ("layer 3 (\"valleys\")")
    Settings(const Json& json, std::string where) : m_json(json), m_where(std::move(where))
    {
        if (!json.is_object()) fail("should be a JSON object { ... }");
    }
    /// Throws, with the place in front of `what`.
    [[noreturn]] void fail(const std::string& what) const { throw std::runtime_error(m_where + ": " + what); }

    /// The setting as it stands; null when it isn't there.
    const Json* find(const char* key)
    {
        m_known.insert(key);
        const auto it = m_json.find(key);
        return it == m_json.end() ? nullptr : &*it;
    }
    /// A number between lowest and highest.
    void number(const char* key, float& value, float lowest, float highest)
    {
        if (const Json* j = find(key)) value = toNumber(*j, key, lowest, highest);
    }
    /// A whole number between lowest and highest.
    void whole(const char* key, int& value, int lowest, int highest)
    {
        const Json* j = find(key);
        if (!j) return;
        if (!j->is_number_integer()) fail(std::string("\"") + key + "\" should be a whole number");
        value = int(toNumber(*j, key, float(lowest), float(highest)));
    }
    /// true or false.
    void flag(const char* key, bool& value)
    {
        const Json* j = find(key);
        if (!j) return;
        if (!j->is_boolean()) fail(std::string("\"") + key + "\" should be true or false");
        value = j->get<bool>();
    }
    /// A string.
    void text(const char* key, std::string& value)
    {
        const Json* j = find(key);
        if (!j) return;
        if (!j->is_string()) fail(std::string("\"") + key + "\" should be text");
        value = j->get<std::string>();
    }
    /// [from, to], both between lowest and highest; whether it was there.
    bool range(const char* key, glm::vec2& value, float lowest, float highest)
    {
        const Json* j = find(key);
        if (!j) return false;
        if (!j->is_array() || j->size() != 2) fail(std::string("\"") + key + "\" should be [from, to]");
        value = {toNumber((*j)[0], key, lowest, highest), toNumber((*j)[1], key, lowest, highest)};
        if (value.y <= value.x) fail(std::string("\"") + key + "\" should go from the lower to the higher value");
        return true;
    }
    /// A JSON value as a number between lowest and highest; `key` is its name in messages.
    float toNumber(const Json& j, const std::string& key, float lowest, float highest) const
    {
        if (!j.is_number()) fail("\"" + key + "\" should be a number");
        const float v = j.get<float>(); // (compared as one: 0.1 isn't less than 0.1f)
        if (!(v >= lowest && v <= highest))
            fail("\"" + key + "\" is " + j.dump() + ", should be " + Json(lowest).dump() + " to " + Json(highest).dump());
        return v;
    }
    /// A place [x, z] in metres from the middle of the map; `key` is its name in messages.
    glm::vec2 toPlace(const Json& j, const std::string& key) const
    {
        if (!j.is_array() || j.size() != 2) fail("\"" + key + "\" should be places [x, z] in metres");
        return {toNumber(j[0], key, -40000.0f, 40000.0f), toNumber(j[1], key, -40000.0f, 40000.0f)};
    }
    /// Call last: throws for a setting nobody read (a misspelt one).
    void finish() const
    {
        for (const auto& [key, value] : m_json.items())
            if (!m_known.contains(key)) fail("unknown setting \"" + key + "\"");
    }

private:
    const Json& m_json;
    std::string m_where;
    std::set<std::string> m_known;
};

} // namespace ve::worldgen
