#include "ve/render/Impostor.hpp"

#include "ve/gfx/Device.hpp"
#include "ve/gfx/Pipeline.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <atomic>
#include <bit>

namespace ve {

namespace {

// Same as veHemiOctDecode / veImpostorBasis in ve_impostor.glsl.
glm::vec3 hemiOctDecode(glm::vec2 uv)
{
    const glm::vec2 f = uv * 2.0f - 1.0f;
    glm::vec3 d((f.x + f.y) * 0.5f, 0.0f, (f.x - f.y) * 0.5f);
    d.y = 1.0f - std::abs(d.x) - std::abs(d.z);
    return glm::normalize(d);
}

void impostorBasis(const glm::vec3& d, glm::vec3& right, glm::vec3& up)
{
    right = std::abs(d.y) < 0.999f ? glm::normalize(glm::cross(glm::vec3(0, 1, 0), d)) : glm::vec3(1, 0, 0);
    up = glm::cross(d, right);
}

struct BakePush {
    glm::mat4 viewProj;
    glm::vec4 centreRadius;
    glm::vec4 right; ///< the frame camera's axes (impostor_bake.frag stores normals in them)
    glm::vec4 up;
    uint32_t materialIndex;
};

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, uint32_t baseMip, uint32_t mipCount,
                  VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                  VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    vk::imageBarrier(cmd, image, {aspect, baseMip, mipCount, 0, 1}, from, to, srcStage, srcAccess, dstStage, dstAccess);
}

} // namespace

namespace {
std::atomic<uint32_t> g_bakes{0};
Impostor::Pixels readAtlases(Renderer& renderer, const Image& albedo, const Image* normal);
}

uint32_t Impostor::bakeCount()
{
    return g_bakes.load();
}

std::shared_ptr<Impostor> Impostor::bake(Renderer& renderer, const Mesh& mesh,
                                         const std::vector<std::shared_ptr<Material>>& materials,
                                         const ImpostorSettings& settings)
{
    ++g_bakes;
    Device& device = renderer.device();
    const uint32_t N = std::max(2u, settings.frames);
    const uint32_t res = settings.frameResolution;
    const uint32_t size = N * res;
    // Stop the mip chain before frames shrink below ~8 px (they'd bleed together).
    const uint32_t mips = std::max(1, static_cast<int>(std::bit_width(res)) - 3);

    const AABB& bounds = mesh.bounds();
    const glm::vec3 centre = bounds.center();
    const float radius = glm::length(bounds.extents()) * 1.02f;

    // --- Render targets --------------------------------------------------------------
    ImageDesc color;
    color.extent = {size, size, 1};
    color.mipLevels = mips;
    color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    color.format = VK_FORMAT_R8G8B8A8_SRGB;
    color.debugName = "impostor albedo";
    Image albedo = device.createImage(color);
    color.format = VK_FORMAT_R8G8B8A8_UNORM;
    color.debugName = "impostor normal";
    Image normal = device.createImage(color);
    ImageDesc depthDesc;
    depthDesc.format = VK_FORMAT_D32_SFLOAT;
    depthDesc.extent = {size, size, 1};
    depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    Image depth = device.createImage(depthDesc);
    // Attachments must be single-mip views.
    VkImageView albedoView = device.createImageView(albedo.handle, albedo.format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    VkImageView normalView = device.createImageView(normal.handle, normal.format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);

    // --- Bake pipeline --------------------------------------------------------------------
    const auto binding = Vertex::binding();
    const auto attributes = Vertex::attributes();
    VkShaderModule vs = renderer.loadShader("impostor_bake.vert");
    VkShaderModule fs = renderer.loadShader("impostor_bake.frag");
    VkPipeline pipeline = PipelineBuilder()
                              .shaders(vs, fs)
                              .vertexInput({&binding, 1}, attributes)
                              .colorAttachment(VK_FORMAT_R8G8B8A8_SRGB)
                              .colorAttachment(VK_FORMAT_R8G8B8A8_UNORM)
                              .depthAttachment(VK_FORMAT_D32_SFLOAT)
                              .depthTest(true, true, VK_COMPARE_OP_LESS_OR_EQUAL)
                              // The bake projection has no Y flip (unlike the main camera), which
                              // mirrors triangle winding: CCW-front meshes appear clockwise here.
                              // Without this, gl_FrontFacing is inverted and normals bake upside down.
                              .cull(CullMode::None, VK_FRONT_FACE_CLOCKWISE)
                              .layout(renderer.pipelineLayout())
                              .build(device.handle());
    vkDestroyShaderModule(device.handle(), vs, nullptr);
    vkDestroyShaderModule(device.handle(), fs, nullptr);

    renderer.uploadMaterialsNow(); // the bake shader reads material parameters from the GPU buffer

    device.immediateSubmit([&](VkCommandBuffer cmd) {
        for (VkImage img : {albedo.handle, normal.handle}) {
            imageBarrier(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                         VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        imageBarrier(cmd, depth.handle, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

        VkRenderingAttachmentInfo colors[2]{};
        const VkImageView views[2] = {albedoView, normalView};
        // Transparent texels keep a plausible colour so mip blending doesn't darken edges.
        const glm::vec3 bg = settings.backgroundAlbedo;
        // Normal atlas: (0.5, 0.5, 0, 0) = "nothing" (impostor_bake.frag), so
        // blending it in scales the stored values by the coverage.
        const VkClearColorValue clears[2] = {{{bg.r, bg.g, bg.b, 0.0f}}, {{0.5f, 0.5f, 0.0f, 0.0f}}};
        for (int i = 0; i < 2; ++i) {
            colors[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            colors[i].imageView = views[i];
            colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colors[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            colors[i].clearValue.color = clears[i];
        }
        VkRenderingAttachmentInfo depthInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depthInfo.imageView = depth.view;
        depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthInfo.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthInfo.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthInfo.clearValue.depthStencil = {1.0f, 0};
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea = {{0, 0}, {size, size}};
        info.layerCount = 1;
        info.colorAttachmentCount = 2;
        info.pColorAttachments = colors;
        info.pDepthAttachment = &depthInfo;
        vkCmdBeginRendering(cmd, &info);

        renderer.bindGlobalSets(cmd);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        mesh.bind(cmd);

        for (uint32_t j = 0; j < N; ++j) {
            for (uint32_t i = 0; i < N; ++i) {
                // One orthographic view per frame, looking from direction d at the centre.
                const glm::vec3 d = hemiOctDecode(glm::vec2(float(i), float(j)) / float(N - 1));
                glm::vec3 right, up;
                impostorBasis(d, right, up);
                const glm::mat4 view = glm::lookAt(centre + d * radius * 2.0f, centre, up);
                const glm::mat4 proj = glm::ortho(-radius, radius, -radius, radius, 0.0f, radius * 4.0f);
                const VkViewport vp{float(i * res), float(j * res), float(res), float(res), 0.0f, 1.0f};
                const VkRect2D scissor{{int32_t(i * res), int32_t(j * res)}, {res, res}};
                vkCmdSetViewport(cmd, 0, 1, &vp);
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                for (const Submesh& sm : mesh.submeshes()) {
                    const Material* mat = materials.empty()
                                              ? renderer.fallbackMaterial()
                                              : materials[std::min<size_t>(sm.materialSlot, materials.size() - 1)].get();
                    const BakePush push{proj * view, glm::vec4(centre, radius), glm::vec4(right, 0.0f), glm::vec4(up, 0.0f), mat->gpuIndex()};
                    vkCmdPushConstants(cmd, renderer.pipelineLayout(), VK_SHADER_STAGE_ALL, 0, sizeof(push), &push);
                    vkCmdDrawIndexed(cmd, sm.indexCount, 1, sm.firstIndex, 0, 0);
                }
            }
        }
        vkCmdEndRendering(cmd);
        for (const Image* atlas : {&albedo, &normal}) {
            recordMipChain(cmd, *atlas, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
    });

    vkDestroyPipeline(device.handle(), pipeline, nullptr);
    vkDestroyImageView(device.handle(), albedoView, nullptr);
    vkDestroyImageView(device.handle(), normalView, nullptr);
    device.destroyImage(depth);

    auto imp = std::shared_ptr<Impostor>(new Impostor());
    imp->m_albedo = Texture::adopt(renderer, albedo, SamplerType::LinearClamp, "impostor albedo");
    imp->m_normal = Texture::adopt(renderer, normal, SamplerType::LinearClamp, "impostor normal");
    // The translucent materials' colour (their amount-weighted average): one
    // per impostor, the amount is per texel.
    glm::vec3 tint(0.0f);
    float amount = 0.0f;
    for (const auto& m : materials) {
        if (!m) continue;
        const glm::vec4 tr = m->vector(StandardMaterial::kTranslucencyParam);
        if (tr.w <= 0.0f) continue;
        tint += glm::vec3(tr) * tr.w;
        amount += tr.w;
    }
    imp->m_framing = {centre, radius, N, settings.alphaCutoff, amount > 0.0f ? tint / amount : glm::vec3(1.0f)};
    imp->m_outline = outlineFromPixels(readAtlases(renderer, imp->m_albedo->image(), nullptr), N, settings.alphaCutoff);
    imp->finish(renderer);
    return imp;
}

std::shared_ptr<Impostor> Impostor::fromAtlases(Renderer& renderer, std::shared_ptr<Texture> albedo, std::shared_ptr<Texture> normal,
                                                const Framing& framing, std::vector<uint8_t> outline)
{
    auto imp = std::shared_ptr<Impostor>(new Impostor());
    imp->m_albedo = std::move(albedo);
    imp->m_normal = std::move(normal);
    imp->m_framing = framing;
    imp->m_outline = std::move(outline);
    imp->finish(renderer);
    return imp;
}

namespace {
// Copies an atlas (and the normal atlas, if any) back from the GPU, every mip.
Impostor::Pixels readAtlases(Renderer& renderer, const Image& a, const Image* normal)
{
    Device& device = renderer.device();
    Impostor::Pixels px;
    px.size = a.extent.width;
    px.mips = a.mipLevels;
    size_t total = 0;
    for (uint32_t m = 0; m < px.mips; ++m) {
        px.levelOffsets.push_back(total);
        const size_t side = std::max(1u, px.size >> m);
        total += side * side * 4;
    }
    // One readback buffer: albedo levels, then normal levels.
    const int images = normal ? 2 : 1;
    Buffer staging = device.createBuffer(total * images, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUsage::GpuToCpu, "impostor readback");
    device.immediateSubmit([&](VkCommandBuffer cmd) {
        for (int img = 0; img < images; ++img) {
            const Image& image = img == 0 ? a : *normal;
            imageBarrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, 0, px.mips, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                         VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            for (uint32_t m = 0; m < px.mips; ++m) {
                const uint32_t side = std::max(1u, px.size >> m);
                VkBufferImageCopy region{};
                region.bufferOffset = VkDeviceSize(img) * total + px.levelOffsets[m];
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
                region.imageExtent = {side, side, 1};
                vkCmdCopyImageToBuffer(cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.handle, 1, &region);
            }
            imageBarrier(cmd, image.handle, VK_IMAGE_ASPECT_COLOR_BIT, 0, px.mips, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
    });
    vmaInvalidateAllocation(device.allocator(), staging.allocation, 0, VK_WHOLE_SIZE);
    const auto* bytes = static_cast<const uint8_t*>(staging.mapped);
    px.albedo.assign(bytes, bytes + total);
    if (normal) px.normal.assign(bytes + total, bytes + 2 * total);
    device.destroyBuffer(staging);
    return px;
}
} // namespace

void Impostor::replaceAtlases(std::shared_ptr<Texture> albedo, std::shared_ptr<Texture> normal)
{
    if (!albedo || !normal) return;
    m_albedo = std::move(albedo);
    m_normal = std::move(normal);
    m_material->setTexture(0, m_albedo);
    m_material->setTexture(1, m_normal);
}

Impostor::Pixels Impostor::readPixels(Renderer& renderer) const
{
    return readAtlases(renderer, m_albedo->image(), &m_normal->image());
}

std::vector<uint8_t> Impostor::outlineFromPixels(const Pixels& px, uint32_t N, float alphaCutoff)
{
    // A texel can only make a sample pass the alpha test if its own alpha
    // does: a bilinear / trilinear sample, and the blend of three frames,
    // are weighted averages (weights summing to 1). A little below the cutoff
    // allows for block compression of cooked atlases.
    const uint8_t threshold = uint8_t(std::clamp(alphaCutoff - 0.04f, 1.0f / 255.0f, 1.0f) * 255.0f);
    const uint32_t B = kImpostorOutlineBands, T = kImpostorOutlineTexels;
    const uint32_t width = N * N, height = px.mips * T;
    std::vector<uint8_t> out(size_t(width) * height * 4, 0);
    auto down = [](float v) { return uint8_t(std::clamp(std::floor(v * 255.0f), 0.0f, 255.0f)); };
    auto upq = [](float v) { return uint8_t(std::clamp(std::ceil(v * 255.0f), 0.0f, 255.0f)); };
    struct Row { float x0, x1, y0, y1; }; // frame uv rectangle where a sample may pass
    std::vector<Row> rows;
    for (uint32_t j = 0; j < N; ++j) {
        for (uint32_t i = 0; i < N; ++i) {
            rows.clear();
            uint8_t* column = &out[size_t(j * N + i) * 4];
            for (uint32_t m = 0; m < px.mips; ++m) {
                const uint32_t level = std::max(1u, px.size >> m), s = level / N;
                const uint8_t* base = px.albedo.data() + px.levelOffsets[m];
                // Each row's marked texels, grown by half a texel (a bilinear
                // sample reads texels whose centres are within a texel of it) -
                // mips 0..m add up.
                for (uint32_t y = 0; y < s; ++y) {
                    int x0 = INT32_MAX, x1 = -1;
                    const uint8_t* line = base + (size_t(j * s + y) * level + i * s) * 4;
                    for (uint32_t x = 0; x < s; ++x)
                        if (line[x * 4 + 3] >= threshold) {
                            x0 = std::min(x0, int(x));
                            x1 = int(x);
                        }
                    if (x1 < 0) continue;
                    const float k = 1.0f / float(s);
                    rows.push_back({std::max(0.0f, (float(x0) - 0.5f) * k), std::min(1.0f, (float(x1) + 1.5f) * k),
                                    std::max(0.0f, (float(y) - 0.5f) * k), std::min(1.0f, (float(y) + 1.5f) * k)});
                }
                uint8_t* box = column + size_t(m * T) * width * 4;
                if (rows.empty()) {
                    const uint8_t empty[4] = {255, 0, 255, 0};
                    std::copy(empty, empty + 4, box);
                    for (uint32_t t = 1; t < T; ++t) std::copy(empty, empty + 4, box + size_t(t) * width * 4);
                    continue;
                }
                Row all{1.0f, 0.0f, 1.0f, 0.0f};
                for (const Row& r : rows)
                    all = {std::min(all.x0, r.x0), std::max(all.x1, r.x1), std::min(all.y0, r.y0), std::max(all.y1, r.y1)};
                box[0] = down(all.y0);
                box[1] = upq(all.y1);
                box[2] = down(all.x0);
                box[3] = upq(all.x1);
                // The rows as the shader splits them (from the stored, rounded box).
                const float ymin = float(box[0]) / 255.0f, ymax = float(box[1]) / 255.0f;
                for (uint32_t b = 0; b < B; ++b) {
                    const float b0 = ymin + (ymax - ymin) * float(b) / float(B), b1 = ymin + (ymax - ymin) * float(b + 1) / float(B);
                    float x0 = 1.0f, x1 = 0.0f;
                    for (const Row& r : rows)
                        if (r.y0 <= b1 && r.y1 >= b0) {
                            x0 = std::min(x0, r.x0);
                            x1 = std::max(x1, r.x1);
                        }
                    uint8_t* t = box + size_t(1 + b / 2) * width * 4 + (b % 2) * 2;
                    t[0] = x0 > x1 ? 255 : down(x0);
                    t[1] = x0 > x1 ? 0 : upq(x1);
                }
            }
        }
    }
    return out;
}

void Impostor::finish(Renderer& renderer)
{
    const glm::vec3 centre = m_framing.centre;
    const float radius = m_framing.radius;
    const uint32_t N = m_framing.frames;
    // The outline must describe this atlas (frames² columns, whole mip blocks).
    const uint32_t outlineMips = uint32_t(m_outline.size() / (size_t(N) * N * 4 * kImpostorOutlineTexels));
    if (outlineMips == 0 || m_outline.size() != size_t(N) * N * 4 * kImpostorOutlineTexels * outlineMips) m_outline.clear();
    m_material = renderer.createMaterial(renderer.builtinShader(BuiltinShader::Impostor));
    m_material->setVector(0, glm::vec4(centre, radius));
    m_material->setVector(1, glm::vec4(float(N), m_framing.alphaCutoff, float(m_albedo->image().extent.width / N),
                                       m_outline.empty() ? 0.0f : float(outlineMips)));
    m_material->setVector(2, glm::vec4(m_framing.translucencyColor, 0.0f));
    m_material->setTexture(0, m_albedo);
    m_material->setTexture(1, m_normal);
    if (!m_outline.empty()) {
        m_outlineTexture = Texture::create2D(renderer, N * N, kImpostorOutlineTexels * outlineMips, VK_FORMAT_R8G8B8A8_UNORM,
                                             m_outline.data(), m_outline.size(), false, SamplerType::NearestClamp, "impostor outline");
        m_material->setTexture(2, m_outlineTexture);
    }

    // The strip's vertices only say which corner of which row they are (the
    // shaders place them); their positions lay out the full card around the
    // bounding sphere, so bounds (and passes drawing the mesh as it is) see it.
    MeshData card;
    const uint32_t B = kImpostorStripBands;
    for (uint32_t b = 0; b < B; ++b) {
        const uint32_t first = uint32_t(card.vertices.size());
        for (uint32_t corner : {0u, 1u, 3u, 2u}) { // bottom left, bottom right, top right, top left
            const uint32_t side = corner & 1u, top = corner >> 1;
            Vertex v;
            v.position = centre + glm::vec3((float(side) * 2.0f - 1.0f) * radius, (-1.0f + 2.0f * float(b + top) / float(B)) * radius, 0.0f);
            v.uv = glm::vec2(float(corner), float(b));
            card.vertices.push_back(v);
        }
        for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) card.indices.push_back(first + k);
    }
    m_card = Mesh::create(renderer, card, {}, "impostor card");
}

} // namespace ve
