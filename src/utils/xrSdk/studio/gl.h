#pragma once
// Функции OpenGL 3.3, которых нет в заголовке системы: берутся у SDL, отдельная библиотека-загрузчик не нужна.
#include <SDL.h>
#include <SDL_opengl.h>

#define XRSDK_GL(F) \
    F(PFNGLCREATESHADERPROC, CreateShader) F(PFNGLSHADERSOURCEPROC, ShaderSource) F(PFNGLCOMPILESHADERPROC, CompileShader) \
    F(PFNGLGETSHADERIVPROC, GetShaderiv) F(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) F(PFNGLCREATEPROGRAMPROC, CreateProgram) \
    F(PFNGLATTACHSHADERPROC, AttachShader) F(PFNGLLINKPROGRAMPROC, LinkProgram) F(PFNGLUSEPROGRAMPROC, UseProgram) \
    F(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) F(PFNGLUNIFORMMATRIX4FVPROC, UniformMatrix4fv) F(PFNGLUNIFORM1IPROC, Uniform1i) \
    F(PFNGLUNIFORM4FPROC, Uniform4f) F(PFNGLUNIFORM4FVPROC, Uniform4fv) F(PFNGLUNIFORM3FVPROC, Uniform3fv) F(PFNGLGENBUFFERSPROC, GenBuffers) F(PFNGLDELETEBUFFERSPROC, DeleteBuffers) \
    F(PFNGLBINDBUFFERPROC, BindBuffer) F(PFNGLBUFFERDATAPROC, BufferData) F(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) \
    F(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) F(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
    F(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) F(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
    F(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) F(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) F(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
    F(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) F(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
    F(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers) F(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) \
    F(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage) F(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
    F(PFNGLCOMPRESSEDTEXIMAGE2DPROC, CompressedTexImage2D) F(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) \
    F(PFNGLDRAWELEMENTSBASEVERTEXPROC, DrawElementsBaseVertex) F(PFNGLACTIVETEXTUREPROC, ActiveTexture)

namespace gl
{
#define F(type, name) extern type name;
XRSDK_GL(F)
#undef F
bool load(); // после создания контекста; false -- видеокарта слишком старая
} // namespace gl
