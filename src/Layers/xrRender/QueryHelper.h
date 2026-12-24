#pragma once

namespace xray::render::RENDER_NAMESPACE
{
//	Interface
#if defined(USE_DX11)
IC HRESULT CreateQuery(ID3DQuery** ppQuery);
IC HRESULT GetData(ID3DQuery* pQuery, void* pData, u32 DataSize);
IC HRESULT BeginQuery(ID3DQuery* pQuery);
IC HRESULT EndQuery(ID3DQuery* pQuery);
IC HRESULT ReleaseQuery(ID3DQuery *pQuery);
#elif defined(USE_OGL)
IC HRESULT CreateQuery(GLuint* pQuery, D3D_QUERY type);
IC HRESULT GetData(GLuint query, void* pData, u32 DataSize);
IC HRESULT BeginQuery(GLuint query);
IC HRESULT EndQuery(GLuint query);
IC HRESULT ReleaseQuery(GLuint pQuery);
#else
#   error No graphics API selected or enabled!
#endif

//	Implementation

#if defined(USE_DX11)

IC HRESULT CreateQuery(ID3DQuery** ppQuery, D3D_QUERY type)
{
    D3D_QUERY_DESC desc;
    desc.MiscFlags = 0;
    desc.Query = type;
    return HW.pDevice->CreateQuery(&desc, ppQuery);
}

IC HRESULT GetData(ID3DQuery* pQuery, void* pData, u32 DataSize)
{
    //	Use D3Dxx_ASYNC_GETDATA_DONOTFLUSH for prevent flushing
    return HW.get_context(CHW::IMM_CTX_ID)->GetData(pQuery, pData, DataSize, 0); // we can fetch data on imm only
}

IC HRESULT BeginQuery(ID3DQuery* pQuery)
{
    HW.get_context(CHW::IMM_CTX_ID)->Begin(pQuery);
    return S_OK;
}

IC HRESULT EndQuery(ID3DQuery* pQuery)
{
    HW.get_context(CHW::IMM_CTX_ID)->End(pQuery);
    return S_OK;
}

IC HRESULT ReleaseQuery(ID3DQuery* pQuery)
{
    _RELEASE(pQuery);
    return S_OK;
}

#elif defined(USE_VK)

// Запрос перекрытия живёт внутри прохода, а проход Vulkan-рендер открывает под
// отрисовку (vkBackend.cpp): начало откладывается до неё. Ответа в том же кадре
// не бывает -- движок на Android спрашивает IsDataAvailable и считает объект
// видимым, пока ответа нет.
IC HRESULT CreateQuery(GLuint* pQuery, D3D_QUERY type)
{
    R_ASSERT(type == D3D_QUERY_OCCLUSION);
    *pQuery = vk_query_create();
    return S_OK;
}

IC HRESULT GetData(GLuint query, void* pData, u32 DataSize)
{
    const u64 value = vk_backend_query_value(query);
    if (DataSize >= sizeof(u64))
        *static_cast<u64*>(pData) = value;
    else if (DataSize >= sizeof(u32))
        *static_cast<u32*>(pData) = u32(std::min<u64>(value, 0xFFFFFFFFull));
    return S_OK;
}

IC bool IsDataAvailable(GLuint query)
{
    return vk_backend_query_ready(query);
}

IC HRESULT BeginQuery(GLuint query)
{
    vk_backend_query_begin(query);
    return S_OK;
}

IC HRESULT EndQuery(GLuint query)
{
    vk_backend_query_end(query);
    return S_OK;
}

IC HRESULT ReleaseQuery(GLuint query)
{
    vk_backend_query_forget(query);
    vk_query_destroy(query);
    return S_OK;
}

#elif defined(USE_OGL)

IC HRESULT CreateQuery(GLuint* pQuery, D3D_QUERY type)
{
    R_ASSERT(type == D3D_QUERY_OCCLUSION);
    glGenQueries(1, pQuery);
    return S_OK;
}

IC HRESULT GetData(GLuint query, void* pData, u32 DataSize)
{
    if (DataSize == sizeof(GLint64))
        CHK_GL(glGetQueryObjecti64v(query, GL_QUERY_RESULT, (GLint64*)pData));
    else
        CHK_GL(glGetQueryObjectiv(query, GL_QUERY_RESULT, (GLint*)pData));
    return S_OK;
}

// Готов ли результат. Читать его до готовности -- значит остановить поток до
// тех пор, пока видеочип не доберётся до конца прохода, а на плиточном
// ускорителе это конец всего кадра.
IC bool IsDataAvailable(GLuint query)
{
    GLint ready = GL_FALSE;
    CHK_GL(glGetQueryObjectiv(query, GL_QUERY_RESULT_AVAILABLE, &ready));
    return ready != GL_FALSE;
}

// GL_SAMPLES_PASSED -- счётчик прошедших выборок -- в OpenGL ES не существует:
// там есть только логический GL_ANY_SAMPLES_PASSED. Запрос со счётчиком
// отвергался с GL_INVALID_ENUM, результат оставался нулём, и каждый источник
// света, попавший на проверку, считался невидимым. Свет пропадал, а вместе с
// ним и часть освещения сцены.
#if defined(XR_PLATFORM_ANDROID)
#define XR_OCCLUSION_TARGET GL_ANY_SAMPLES_PASSED_CONSERVATIVE
#else
#define XR_OCCLUSION_TARGET GL_SAMPLES_PASSED
#endif

IC HRESULT BeginQuery(GLuint query)
{
    CHK_GL(glBeginQuery(XR_OCCLUSION_TARGET, query));
    return S_OK;
}

IC HRESULT EndQuery(GLuint query)
{
    CHK_GL(glEndQuery(XR_OCCLUSION_TARGET));
    return S_OK;
}

IC HRESULT ReleaseQuery(GLuint query)
{
    CHK_GL(glDeleteQueries(1, &query));
    return S_OK;
}

#else
#   error No graphics API selected or enabled!
#endif
} // namespace xray::render::RENDER_NAMESPACE
