// =============================================================================
// ve_storage.glsl - writing to storage images by bindless index (compute
// shaders). The index is GraphTexture::storageIndex of a texture made with
// GraphTextureDesc::storage; reading one is ordinary sampling (ve.glsl) by its
// sampledIndex, after a transition to Access::Sampled.
//
//   imageStore(veStorage3D[pc.dst], ivec3(gl_GlobalInvocationID), value);
//
// Write-only and without a format, so one declaration serves every texture
// format. The index must be the same for the whole dispatch (push constants).
// =============================================================================
#ifndef VE_STORAGE_GLSL
#define VE_STORAGE_GLSL

#include "ve.glsl"

layout(set = 1, binding = 0) uniform writeonly image2D veStorage2D[];
layout(set = 1, binding = 0) uniform writeonly image3D veStorage3D[];

#endif
