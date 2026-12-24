////////////////////////////////////////////////////////////////////////////
//	Module 		: script_reader_script.cpp
//	Created 	: 05.10.2004
//  Modified 	: 05.10.2004
//	Author		: Dmitriy Iassenev
//	Description : Script reader
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"
#include <stdexcept>

#include "base_client_classes_wrappers.h"

// Чтение за концом данных из скрипта (сохранение не совпало по формату со скриптами: счётчик из чужих байт даёт цикл на
// миллионы шагов, 16.11) -- ошибка скрипта вместо порчи памяти/зависания. luabind превращает исключение в ошибку Lua.
static inline void reader_need(IReader* self, size_t n)
{
    if (self->elapsed() < intptr_t(n))
        throw std::runtime_error("reader: чтение за концом данных (сохранение повреждено или не совпадает со скриптами)");
}

void CScriptReader::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        class_<IReader>("reader")
            .def("r_seek", &IReader::seek)
            .def("r_tell", &IReader::tell)
            .def("r_vec3", +[](IReader* self, Fvector* arg0) { self->r_fvector3(*arg0); })
            .def("r_bool", +[](IReader* self) { reader_need(self, 1); return !!self->r_u8(); })
            .def("r_float", +[](IReader* self) { reader_need(self, 4); return self->r_float(); })
            .def("r_u64", +[](IReader* self) { reader_need(self, 8); return self->r_u64(); })
            .def("r_s64", +[](IReader* self) { reader_need(self, 8); return self->r_s64(); })
            .def("r_u32", +[](IReader* self) { reader_need(self, 4); return self->r_u32(); })
            .def("r_s32", +[](IReader* self) { reader_need(self, 4); return self->r_s32(); })
            .def("r_u16", +[](IReader* self) { reader_need(self, 2); return self->r_u16(); })
            .def("r_s16", +[](IReader* self) { reader_need(self, 2); return self->r_s16(); })
            .def("r_u8", +[](IReader* self) { reader_need(self, 1); return self->r_u8(); })
            .def("r_s8", +[](IReader* self) { reader_need(self, 1); return self->r_s8(); })
            .def("r_float_q16", &IReader::r_float_q16)
            .def("r_float_q8", &IReader::r_float_q8)
            .def("r_angle16", &IReader::r_angle16)
            .def("r_angle8", &IReader::r_angle8)
            .def("r_dir", &IReader::r_dir)
            .def("r_sdir", &IReader::r_sdir)
            .def("r_stringZ", +[](IReader* self)
            {
                reader_need(self, 1);
                shared_str temp; // XXX: will the string be saved in shared memory?
                self->r_stringZ(temp);
                return temp.c_str();
            })
            .def("r_elapsed", &IReader::elapsed)
            .def("r_advance", &IReader::advance)
            .def("r_eof", &IReader::eof)
    ];
}
