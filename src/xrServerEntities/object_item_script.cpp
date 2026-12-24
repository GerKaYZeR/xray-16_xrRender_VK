////////////////////////////////////////////////////////////////////////////
//	Module 		: object_item_script.cpp
//	Created 	: 27.05.2004
//  Modified 	: 30.06.2004
//	Author		: Dmitriy Iassenev
//	Description : Object item script class
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "xrEngine/Engine.h"
#include "xrScriptEngine/Functor.hpp"

#include "object_item_script.h"
#include "object_factory.h"

ObjectFactory::ClientObjectBaseClass* CObjectItemScript::client_object() const
{
    ObjectFactory::ClientObjectBaseClass* object = nullptr;
    try
    {
        object = m_client_creator();
    }
    catch (...)
    {
        return (0);
    }
    // Конструктор класса из скрипта мода вернул nil (ошибка в скрипте): R_ASSERT в релизе пуст, дальше шёл вызов по nullptr
    // (SIGSEGV 0x18 в CMainMenu::ReloadUI, 18.11, Redmi 15C, мод ЗП) -- теперь объект просто не создаётся
    if (!object)
    {
        Msg("! Скрипт мода: конструктор клиентского класса вернул nil -- объект не создан");
        return (0);
    }
    // Ошибка внутри конструктора скрипта (mod: ui_main_menu.script, вызов несуществующей функции): luabind отдаёт
    // недостроенный экземпляр -- указатель не нулевой, но первое слово (таблица виртуальных функций) пустое, и вызов
    // _construct() падал на адресе 0x18 (TCL T612B, 22.11; Redmi 15C, 18.11).
    if (!*reinterpret_cast<void* const*>(object))
    {
        Msg("! Скрипт мода: конструктор клиентского класса завершился ошибкой (см. [LUA] выше) -- объект не создан");
        return (0);
    }
    return (object->_construct());
}

ObjectFactory::ServerObjectBaseClass* CObjectItemScript::server_object(LPCSTR section) const
{
    ObjectFactory::ServerObjectBaseClass* object = nullptr;

    try
    {
        object = m_server_creator(section);
    }
    catch (const std::exception& e)
    {
        Msg("Exception [%s] raised while creating server object from section [%s]", e.what(), section);
        return (nullptr);
    }
    catch (...)
    {
        Msg("Exception raised while creating server object from section [%s]", section);
        return (nullptr);
    }

    R_ASSERT(object);
    object = object->init();
    R_ASSERT(object);
    return (object);
}

CObjectItemScript::CObjectItemScript(luabind::object client_creator, luabind::object server_creator,
    const CLASS_ID& clsid, LPCSTR script_clsid)
    : inherited(clsid, script_clsid)
{
    m_client_creator = client_creator;
    m_server_creator = server_creator;
}

CObjectItemScript::CObjectItemScript(luabind::object unknown_creator, const CLASS_ID& clsid, LPCSTR script_clsid)
    : inherited(clsid, script_clsid)
{
    m_client_creator = m_server_creator = unknown_creator;
}
