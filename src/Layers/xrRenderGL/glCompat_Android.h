#pragma once

// OpenGL ES 3.2 compatibility shims for the Android build.
//
// The GL renderer targets desktop OpenGL 4.1 core and reaches for a handful of
// entry points and enums that OpenGL ES does not have. Rather than scattering
// #ifdefs through a dozen files, the mechanical substitutions live here.
//
// Ground rules for anything added below:
//   * If ES has an exact equivalent, alias it and say so.
//   * If ES has something *similar but weaker*, use it and spell out how the
//     behaviour differs -- silent degradation is worse than a missing feature.
//   * If ES has nothing, do not invent a plausible-looking constant. Guard the
//     call site instead, so the gap stays visible.
//
// Included from Layers/xrRenderPC_GL/stdafx.h, after the GLES headers.

#if !defined(XR_PLATFORM_ANDROID)
#   error This header is for the Android build only
#endif

#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

#include <cstring>

// --- Extension availability ----------------------------------------------
// The renderer asks glad whether an ARB/EXT extension is present. On an ES 3.2
// context most of what it asks about is core functionality, so the answer is a
// compile-time constant.

// Separate shader objects (program pipelines, glProgramUniform*): core in ES 3.1,
// and deliberately *not* used. The renderer pairs one vertex shader with many
// fragment shaders, so a vertex stage routinely writes outputs that the fragment
// stage it is paired with does not read. Desktop drivers accept that -- the GL
// spec only requires every input to have a matching output, not the reverse --
// but the Adreno ES driver fails pipeline validation over it, and an invalid
// pipeline makes every draw call fail with GL_INVALID_OPERATION and no picture
// at all. Turning the flag off makes the renderer link one monolithic program
// per vertex/fragment pair instead, which it already supports for drivers
// without the extension. This also disables the program binary cache, which is
// gated on the same flag.
#define GLAD_GL_ARB_separate_shader_objects 0
// Vertex attribute binding (glBindVertexBuffer, glVertexAttribFormat): core in ES 3.1.
#define GLAD_GL_ARB_vertex_attrib_binding   1
// Program binaries (glProgramBinary, GL_PROGRAM_BINARY_RETRIEVABLE_HINT): core in ES 3.0.
#define GLAD_GL_ARB_get_program_binary      1
// Floating-point textures and vertex texture fetch: core in ES 3.0.
#define GLAD_GL_ARB_texture_float           1
#define GLAD_GL_VERSION_3_0                 1

namespace xray::render::android
{
// Anisotropic filtering is *not* core in ES, but GL_EXT_texture_filter_anisotropic
// is near-universal on Android GPUs. Query it once, after a context exists.
inline bool HasAnisotropicFilter()
{
    static const bool available = []
    {
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &count);
        for (GLint i = 0; i < count; ++i)
        {
            const GLubyte* name = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
            if (name && std::strcmp(reinterpret_cast<const char*>(name),
                                    "GL_EXT_texture_filter_anisotropic") == 0)
                return true;
        }
        return false;
    }();
    return available;
}
} // namespace xray::render::android

#define GLAD_GL_ARB_texture_filter_anisotropic (::xray::render::android::HasAnisotropicFilter())
#define GLAD_GL_EXT_texture_filter_anisotropic (::xray::render::android::HasAnisotropicFilter())

#ifndef GL_TEXTURE_MAX_ANISOTROPY
#   define GL_TEXTURE_MAX_ANISOTROPY GL_TEXTURE_MAX_ANISOTROPY_EXT
#endif

// --- Occlusion queries ----------------------------------------------------
//
// WEAKER THAN DESKTOP. Desktop GL's GL_SAMPLES_PASSED returns how many
// fragments passed the depth test. ES 3.0 only offers GL_ANY_SAMPLES_PASSED,
// a boolean: the result is 1 if anything at all was drawn, 0 otherwise. There
// is no exact-count query anywhere in ES 3.2.
//
// The consumer is r__occlusion.cpp, which feeds the fragment count into light
// and flare visibility. With a boolean, a light is either fully occluded or
// fully visible -- flares will pop rather than fade. Correctness is preserved,
// smoothness is not. Revisit if flare popping proves objectionable.
#ifndef GL_SAMPLES_PASSED
#   define GL_SAMPLES_PASSED GL_ANY_SAMPLES_PASSED
#endif

// ES only provides the unsigned getter, so the signed ones are wrapped rather
// than dropped -- the values involved are counts and always fit.
inline void glGetQueryObjectiv(GLuint id, GLenum pname, GLint* params)
{
    GLuint value = 0;
    glGetQueryObjectuiv(id, pname, &value);
    if (params)
        *params = static_cast<GLint>(value);
}

inline void glGetQueryObjecti64v(GLuint id, GLenum pname, GLint64* params)
{
    GLuint value = 0;
    glGetQueryObjectuiv(id, pname, &value);
    if (params)
        *params = static_cast<GLint64>(value);
}

// --- Fragment output locations -------------------------------------------
//
// glBindFragDataLocation does not exist in ES: a fragment shader's outputs
// must carry "layout(location = N) out ..." in the shader source instead.
//
// The call is therefore a no-op here, and that is only correct as long as the
// generated GLSL ES declares its SV_Target0..N outputs with explicit
// locations. That is part of the shader work for this stage; until it is done
// and verified on device, multiple render targets cannot be assumed correct.
inline void glBindFragDataLocation(GLuint /*program*/, GLuint /*colorNumber*/, const GLchar* /*name*/)
{
}

// --- Texture formats ------------------------------------------------------
//
// 16-bit normalised formats are not in ES 3.2 core; GL_EXT_texture_norm16
// supplies them and is supported by every Adreno and Mali part we care about.
// They appear in the D3D-to-GL format table for D3DFMT_G16R16 / A16B16G16R16,
// used by the G-buffer. If a device turns out to lack the extension, texture
// creation for those two formats will fail loudly rather than silently
// mis-render, which is the behaviour we want.
#if !defined(GL_RG16) && defined(GL_RG16_EXT)
#   define GL_RG16 GL_RG16_EXT
#endif
#if !defined(GL_RGBA16) && defined(GL_RGBA16_EXT)
#   define GL_RGBA16 GL_RGBA16_EXT
#endif

// --- Direct equivalents ---------------------------------------------------

// ES 3.1 spells multisample texture allocation as immutable storage. Same
// parameters, same semantics for our usage (allocate once, never respecify).
inline void glTexImage2DMultisample(GLenum target, GLsizei samples, GLenum internalformat,
    GLsizei width, GLsizei height, GLboolean fixedsamplelocations)
{
    glTexStorage2DMultisample(target, samples, internalformat, width, height, fixedsamplelocations);
}

// ES has only the plural form.
inline void glDrawBuffer(GLenum buf)
{
    const GLenum buffers[1] = { buf };
    glDrawBuffers(1, buffers);
}
