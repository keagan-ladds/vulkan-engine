#include "ve/render/Material.hpp"

#include "ve/gfx/Device.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"

#include <algorithm>
#include <bit>

namespace ve {

// -----------------------------------------------------------------------------
// Shader
// -----------------------------------------------------------------------------

Shader::Shader(Renderer& renderer, ShaderDesc desc)
    : m_renderer(&renderer), m_desc(std::move(desc))
{
}

Shader::~Shader()
{
    invalidate();
}

VkPipeline Shader::pipeline(PassKind kind)
{
    const size_t k = static_cast<size_t>(kind);
    if (!m_pipelines[k] && !m_failed[k] && !m_jobs[k]) m_renderer->requestPipeline(*this, kind);
    return m_pipelines[k];
}

void Shader::prewarm()
{
    pipeline(PassKind::Forward);
    if (prepassable(m_desc) && m_renderer->settings().depthPrepass) {
        pipeline(PassKind::DepthPrepass);
        pipeline(PassKind::ForwardAfterPrepass);
    }
    if (surfaceShaded(m_desc) && m_renderer->settings().surfacePass) {
        pipeline(PassKind::Surface);
        pipeline(PassKind::SurfaceShade);
    }
    if (!m_desc.castShadows) return;
    pipeline(PassKind::ShadowDirectional);
    if (m_renderer->settings().maxShadowedPointLights > 0) pipeline(PassKind::ShadowPoint);
}

bool Shader::compiling() const
{
    return std::any_of(m_jobs.begin(), m_jobs.end(), [](const auto& j) { return j != nullptr; });
}

void Shader::invalidate()
{
    m_renderer->detachPipelineJobs(*this); // (still compiling: thrown away when done)
    m_failed = {};
    Device* device = &m_renderer->device();
    for (VkPipeline& p : m_pipelines) {
        if (p) {
            VkPipeline old = p;
            device->deferDestroy([device, old] { vkDestroyPipeline(device->handle(), old, nullptr); });
            p = VK_NULL_HANDLE;
        }
    }
}

// -----------------------------------------------------------------------------
// Material
// -----------------------------------------------------------------------------

Material::Material(Renderer& renderer, std::shared_ptr<Shader> shader)
    : m_renderer(&renderer), m_shader(std::move(shader))
{
    m_index = m_renderer->allocateMaterialSlot();
    GpuMaterial& d = data();
    d = GpuMaterial{};
    for (uint32_t& t : d.textures) t = kInvalidIndex;
}

Material::~Material()
{
    m_renderer->freeMaterialSlot(m_index);
}

GpuMaterial& Material::data()
{
    // Every write goes through here: remember the slot for the per-frame upload.
    m_renderer->markMaterialDirty(m_index);
    return m_renderer->materialData(m_index);
}

const GpuMaterial& Material::data() const
{
    return m_renderer->materialData(m_index);
}

void Material::setShader(std::shared_ptr<Shader> shader)
{
    m_shader = std::move(shader);
    for (const Follower& f : m_followers)
        if (const auto m = f.material.lock()) m->setShader(m_shader);
}

void Material::addFollower(const std::shared_ptr<Material>& copy, uint32_t ownParams)
{
    copy->setShader(m_shader);
    for (uint32_t s = 0; s < kMaterialParamCount; ++s)
        if (!(ownParams & (1u << s))) copy->setVector(s, vector(s));
    for (uint32_t s = 0; s < kMaterialTextureCount; ++s) {
        if (m_textures[s]) copy->setTexture(s, m_textures[s]);
        else copy->setTextureIndex(s, textureIndex(s));
    }
    std::erase_if(m_followers, [](const Follower& f) { return f.material.expired(); });
    m_followers.push_back({copy, ownParams});
}

std::vector<std::shared_ptr<Material>> Material::followers() const
{
    std::vector<std::shared_ptr<Material>> out;
    for (const Follower& f : m_followers)
        if (auto m = f.material.lock()) out.push_back(std::move(m));
    return out;
}

void Material::setVector(uint32_t slot, const glm::vec4& value)
{
    if (slot >= kMaterialParamCount) return;
    data().params[slot] = value;
    for (const Follower& f : m_followers)
        if (!(f.ownParams & (1u << slot)))
            if (const auto m = f.material.lock()) m->setVector(slot, value);
}

glm::vec4 Material::vector(uint32_t slot) const
{
    return slot < kMaterialParamCount ? data().params[slot] : glm::vec4(0.0f);
}

void Material::setTexture(uint32_t slot, std::shared_ptr<Texture> texture)
{
    if (slot >= kMaterialTextureCount) return;
    data().textures[slot] = texture ? texture->index() : kInvalidIndex;
    m_textures[slot] = std::move(texture);
    for (const Follower& f : m_followers)
        if (const auto m = f.material.lock()) m->setTexture(slot, m_textures[slot]);
}

void Material::setTextureIndex(uint32_t slot, uint32_t bindlessIndex)
{
    if (slot >= kMaterialTextureCount) return;
    data().textures[slot] = bindlessIndex;
    m_textures[slot].reset();
    for (const Follower& f : m_followers)
        if (const auto m = f.material.lock()) m->setTextureIndex(slot, bindlessIndex);
}

uint32_t Material::textureIndex(uint32_t slot) const
{
    return slot < kMaterialTextureCount ? data().textures[slot] : kInvalidIndex;
}

// -----------------------------------------------------------------------------
// MaterialDirtySet
// -----------------------------------------------------------------------------

void MaterialDirtySet::mark(uint32_t index)
{
    if (index >= m_pending.size()) m_pending.resize(index + 1, 0);
    if (m_pending[index] == 0) m_dirty.push_back(index);
    m_pending[index] = kAllFrameSlots;
}

void MaterialDirtySet::take(uint32_t frameSlot, std::vector<std::pair<uint32_t, uint32_t>>& runs)
{
    runs.clear();
    if (m_dirty.empty()) return;
    std::sort(m_dirty.begin(), m_dirty.end());
    const auto bit = static_cast<uint8_t>(1u << frameSlot);
    for (const uint32_t i : m_dirty) {
        if (!(m_pending[i] & bit)) continue;
        m_pending[i] &= static_cast<uint8_t>(~bit);
        if (!runs.empty() && runs.back().first + runs.back().second == i) ++runs.back().second;
        else runs.push_back({i, 1});
    }
    // Keep a slot until every frame slot has received it.
    std::erase_if(m_dirty, [&](uint32_t i) { return m_pending[i] == 0; });
}

// -----------------------------------------------------------------------------
// StandardMaterial
// -----------------------------------------------------------------------------

static std::shared_ptr<Shader> standardShaderFor(Renderer& r, StandardMaterial::Mode mode)
{
    switch (mode) {
    case StandardMaterial::Mode::Cutout: return r.builtinShader(BuiltinShader::StandardCutout);
    case StandardMaterial::Mode::Transparent: return r.builtinShader(BuiltinShader::StandardTransparent);
    case StandardMaterial::Mode::Ground: return r.builtinShader(BuiltinShader::StandardGround);
    default: return r.builtinShader(BuiltinShader::Standard);
    }
}

StandardMaterial::StandardMaterial(Renderer& renderer, Mode mode)
    : Material(renderer, standardShaderFor(renderer, mode))
{
    setVector(0, glm::vec4(1.0f));
    setVector(1, glm::vec4(0.8f, 0.0f, 1.0f, mode == Mode::Cutout ? 0.5f : 0.0f));
    setVector(2, glm::vec4(0.0f));
    setVector(3, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f));
    setVector(kTranslucencyParam, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f));
    for (uint32_t slot = kGlassParam; slot < kMaterialParamCount; ++slot) setVector(slot, glm::vec4(0.0f));
}

// Stored inverted (the layers *not* received), so the all-zero parameters of a
// fresh material receive every decal.
StandardMaterial& StandardMaterial::setDecalLayers(uint32_t receive)
{
    glm::vec4 v = vector(3);
    v.w = std::bit_cast<float>(~receive);
    setVector(3, v);
    return *this;
}

uint32_t StandardMaterial::decalLayers() const
{
    return ~std::bit_cast<uint32_t>(vector(3).w);
}

StandardMaterial& StandardMaterial::setRoughness(float r)
{
    glm::vec4 v = vector(1);
    v.x = r;
    setVector(1, v);
    return *this;
}

StandardMaterial& StandardMaterial::setMetallic(float m)
{
    glm::vec4 v = vector(1);
    v.y = m;
    setVector(1, v);
    return *this;
}

StandardMaterial& StandardMaterial::setNormalStrength(float s)
{
    glm::vec4 v = vector(1);
    v.z = s;
    setVector(1, v);
    return *this;
}

StandardMaterial& StandardMaterial::setAlphaCutoff(float c)
{
    glm::vec4 v = vector(1);
    v.w = c;
    setVector(1, v);
    return *this;
}

StandardMaterial& StandardMaterial::setEmissive(const glm::vec3& color, float intensity)
{
    setVector(2, glm::vec4(color, intensity));
    return *this;
}

StandardMaterial& StandardMaterial::setUvScale(const glm::vec2& scale)
{
    glm::vec4 v = vector(3);
    v.x = scale.x;
    v.y = scale.y;
    setVector(3, v);
    return *this;
}

StandardMaterial& StandardMaterial::setVertexColorWeight(float w)
{
    glm::vec4 v = vector(3);
    v.z = w;
    setVector(3, v);
    return *this;
}

StandardMaterial& StandardMaterial::setGlass(bool on)
{
    glm::vec4 v = vector(kGlassParam);
    v.x = on ? 1.0f : 0.0f;
    setVector(kGlassParam, v);
    return *this;
}

StandardMaterial& StandardMaterial::setParallax(float depth, float selfShadow)
{
    glm::vec4 v = vector(kGlassParam);
    v.z = std::max(depth, 0.0f);
    v.w = glm::clamp(selfShadow, 0.0f, 1.0f);
    setVector(kGlassParam, v);
    return *this;
}

StandardMaterial& StandardMaterial::setRetroReflection(float gain, float spreadDegrees, float rainbow)
{
    glm::vec4 v = vector(kRetroParam);
    v.x = std::max(gain, 0.0f);
    v.y = std::clamp(spreadDegrees, 0.05f, 45.0f);
    v.z = glm::clamp(rainbow, 0.0f, 1.0f);
    setVector(kRetroParam, v);
    return *this;
}

StandardMaterial& StandardMaterial::setRetroReflectionMask(std::shared_ptr<Texture> t, float tiling)
{
    glm::vec4 v = vector(kRetroParam);
    v.w = std::max(tiling, 1e-3f);
    setVector(kRetroParam, v);
    setTexture(kRetroMaskTexture, std::move(t));
    return *this;
}

StandardMaterial& StandardMaterial::setVertexOcclusion(float amount)
{
    glm::vec4 v = vector(kGlassParam);
    v.y = glm::clamp(amount, 0.0f, 1.0f);
    setVector(kGlassParam, v);
    return *this;
}

StandardMaterial& StandardMaterial::setWind(float sway, float flutter, float height, uint32_t windSlot)
{
    setVector(kWindParam, glm::vec4(std::max(0.0f, sway), std::max(0.0f, flutter), height, float(std::min(windSlot, 7u))));
    return *this;
}

StandardMaterial& StandardMaterial::setWindBranch(float sway)
{
    glm::vec4 v = vector(kWindBranchParam);
    v.x = std::max(0.0f, sway);
    setVector(kWindBranchParam, v);
    return *this;
}

std::shared_ptr<StandardMaterial> StandardMaterial::windCopy(float sway, float flutter, float height, float branch)
{
    const glm::vec4 bend(std::max(0.0f, sway), std::max(0.0f, flutter), height, 0.0f); // (as setWind stores it)
    for (const std::shared_ptr<Material>& m : followers())
        if (m->vector(kWindParam) == bend && m->vector(kWindBranchParam).x == std::max(0.0f, branch))
            if (auto same = std::dynamic_pointer_cast<StandardMaterial>(m)) return same;
    auto copy = std::make_shared<StandardMaterial>(*m_renderer);
    copy->setWind(sway, flutter, height).setWindBranch(branch);
    copy->name = name;
    addFollower(copy, (1u << kWindParam) | (1u << kWindBranchParam));
    return copy;
}

StandardMaterial& StandardMaterial::setTranslucency(float amount, const glm::vec3& color)
{
    setVector(kTranslucencyParam, glm::vec4(color, std::clamp(amount, 0.0f, 1.0f)));
    return *this;
}

} // namespace ve
