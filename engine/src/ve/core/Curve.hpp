#pragma once

// =============================================================================
// Curve and Gradient - a number and a colour that change along 0..1 (a
// particle's life, an effect's length). Any registered type can have them as
// fields (Reflection.hpp), and the editor draws them:
//
//   struct Puff { ve::Curve size{{0.0f, 0.2f}, {1.0f, 1.0f}}; ve::Gradient color{glm::vec4(1.0f)}; };
//   t.field("size", &Puff::size).range(0.0f, 2.0f);
//   const float s = puff.size.at(age / life);
//
// In files: [[t, value], ...] and [[t, r, g, b, a], ...]; a plain number is a
// curve that stays there, and a plain [r, g, b, a] a single colour.
// =============================================================================

#include <glm/glm.hpp>

#include <initializer_list>
#include <vector>

namespace ve {

/// A number that changes along 0..1, smoothly between its keys and never beyond them.
class Curve {
public:
    /// A point the curve goes through.
    struct Key {
        float t = 0.0f;     ///< Where (0..1).
        float value = 0.0f; ///< What it is there.
        /// Same place and value.
        bool operator==(const Key&) const = default;
    };
    /// Stays at `value`.
    Curve(float value = 1.0f) : m_keys{{0.0f, value}} {}
    /// Goes through these keys, in any order.
    Curve(std::initializer_list<Key> keys) : Curve(std::vector<Key>(keys)) {}
    /// Goes through these keys, in any order; without any it stays at 1.
    explicit Curve(std::vector<Key> keys);

    /// Its value at `t`; before the first key and after the last it stays at theirs.
    float at(float t) const;
    /// Its keys, sorted by place; never empty.
    const std::vector<Key>& keys() const { return m_keys; }
    /// Whether it is the same everywhere.
    bool constant() const;
    /// Same keys.
    bool operator==(const Curve&) const = default;

private:
    std::vector<Key> m_keys;
};

/// A colour with an opacity that changes along 0..1, straight from key to key. Linear RGB, which may be brighter than 1.
class Gradient {
public:
    /// A colour at a place.
    struct Key {
        float t = 0.0f;        ///< Where (0..1).
        glm::vec4 color{1.0f}; ///< Linear RGB (may be over 1: it glows) and opacity (0..1).
        /// Same place and colour.
        bool operator==(const Key&) const = default;
    };
    /// One colour everywhere.
    Gradient(const glm::vec4& color = glm::vec4(1.0f)) : m_keys{{0.0f, color}} {}
    /// Goes through these keys, in any order.
    Gradient(std::initializer_list<Key> keys) : Gradient(std::vector<Key>(keys)) {}
    /// Goes through these keys, in any order; without any it is white.
    explicit Gradient(std::vector<Key> keys);

    /// Its colour at `t`; before the first key and after the last it stays at theirs.
    glm::vec4 at(float t) const;
    /// Its keys, sorted by place; never empty.
    const std::vector<Key>& keys() const { return m_keys; }
    /// Whether it is the same everywhere.
    bool constant() const;
    /// Same keys.
    bool operator==(const Gradient&) const = default;

private:
    std::vector<Key> m_keys;
};

} // namespace ve
