#include "ve/core/Curve.hpp"

#include <algorithm>
#include <cmath>

namespace ve {

namespace {

template <class Key>
void tidy(std::vector<Key>& keys)
{
    for (Key& k : keys) k.t = std::isfinite(k.t) ? std::clamp(k.t, 0.0f, 1.0f) : 0.0f;
    std::stable_sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
}

/// The key after `t` (the first one beyond it).
template <class Key>
size_t after(const std::vector<Key>& keys, float t)
{
    return size_t(std::upper_bound(keys.begin(), keys.end(), t, [](float v, const Key& k) { return v < k.t; }) - keys.begin());
}

} // namespace

Curve::Curve(std::vector<Key> keys) : m_keys(std::move(keys))
{
    if (m_keys.empty()) m_keys.push_back({0.0f, 1.0f});
    tidy(m_keys);
}

float Curve::at(float t) const
{
    const size_t i = after(m_keys, t);
    if (i == 0) return m_keys.front().value;
    if (i == m_keys.size()) return m_keys.back().value;
    const Key &a = m_keys[i - 1], &b = m_keys[i];
    const float w = b.t - a.t;
    if (w <= 1e-6f) return b.value;
    // A monotone cubic (Fritsch-Carlson, harmonic mean): no overshoot, so an opacity never leaves 0..1.
    const auto slope = [&](size_t k) { // from key k to k + 1
        return (m_keys[k + 1].value - m_keys[k].value) / std::max(m_keys[k + 1].t - m_keys[k].t, 1e-6f);
    };
    const auto tangent = [&](size_t k) {
        if (k == 0) return slope(0);
        if (k + 1 == m_keys.size()) return slope(k - 1);
        const float l = slope(k - 1), r = slope(k);
        return l * r <= 0.0f ? 0.0f : 2.0f * l * r / (l + r);
    };
    const float u = (t - a.t) / w, u2 = u * u, u3 = u2 * u;
    return (2.0f * u3 - 3.0f * u2 + 1.0f) * a.value + (u3 - 2.0f * u2 + u) * w * tangent(i - 1) + (3.0f * u2 - 2.0f * u3) * b.value +
           (u3 - u2) * w * tangent(i);
}

bool Curve::constant() const
{
    return std::all_of(m_keys.begin(), m_keys.end(), [&](const Key& k) { return k.value == m_keys.front().value; });
}

Gradient::Gradient(std::vector<Key> keys) : m_keys(std::move(keys))
{
    if (m_keys.empty()) m_keys.push_back({});
    tidy(m_keys);
}

glm::vec4 Gradient::at(float t) const
{
    const size_t i = after(m_keys, t);
    if (i == 0) return m_keys.front().color;
    if (i == m_keys.size()) return m_keys.back().color;
    const Key &a = m_keys[i - 1], &b = m_keys[i];
    return glm::mix(a.color, b.color, (t - a.t) / std::max(b.t - a.t, 1e-6f));
}

bool Gradient::constant() const
{
    return std::all_of(m_keys.begin(), m_keys.end(), [&](const Key& k) { return k.color == m_keys.front().color; });
}

} // namespace ve
