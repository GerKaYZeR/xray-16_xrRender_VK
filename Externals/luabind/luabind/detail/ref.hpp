// Copyright (c) 2003 Daniel Wallin and Arvid Norberg

// Permission is hereby granted, free of charge, to any person obtaining a
// copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:

// The above copyright notice and this permission notice shall be included
// in all copies or substantial portions of the Software.

// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF
// ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED
// TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT
// SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
// ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
// ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
// OR OTHER DEALINGS IN THE SOFTWARE.


#ifndef LUABIND_REF_HPP_INCLUDED
#define LUABIND_REF_HPP_INCLUDED

#include <cassert>
#include <algorithm>

#include <luabind/config.hpp>
#include <luabind/lua_include.hpp>

namespace luabind
{

	namespace detail
	{

		// Вылет (3.10, 15:37, выход из сетевой игры): ссылка живёт в состоянии Lua, которого
		// к моменту её освобождения уже нет (виртуальную машину пересоздали или поток
		// закончился), и luaL_unref обращался к освобождённой памяти. Движок вешает сюда
		// проверку «состояние ещё живо»; без проверки поведение прежнее.
		inline bool (*&lua_state_alive_hook())(lua_State*)
		{
			static bool (*hook)(lua_State*) = nullptr;
			return hook;
		}

		// Поколение виртуальной машины. Адрес закрытого lua_State может достаться новому, и тогда
		// проверки «жив ли адрес» мало: старая ссылка освободила бы чужую запись в реестре новой
		// машины. Движок увеличивает поколение при каждом lua_close; ссылка помнит то, в котором создана.
		inline unsigned (*&lua_state_epoch_hook())()
		{
			static unsigned (*hook)() = nullptr;
			return hook;
		}
		inline unsigned lua_state_epoch()
		{
			auto hook = lua_state_epoch_hook();
			return hook ? hook() : 0u;
		}

		struct lua_reference
		{
			lua_reference(lua_State* L_ = 0)
				: L(L_)
				, m_ref(LUA_NOREF)
				, m_epoch(lua_state_epoch())
			{}
			lua_reference(lua_reference const& r)
				: L(r.L)
				, m_ref(LUA_NOREF)
				, m_epoch(lua_state_epoch())
			{
				if(!r.is_valid()) return;
				r.get(L);
				set(L);
			}
			~lua_reference() { reset(); }

			lua_State* state() const { return L; }

			void operator=(lua_reference const& r)
			{
				// TODO: self assignment problems
				reset();
				if(!r.is_valid()) return;
				r.get(r.state());
				set(r.state());
			}

			bool is_valid() const
			{
				return m_ref != LUA_NOREF;
			}

			void set(lua_State* L_)
			{
				reset();
				L = L_;
				m_epoch = lua_state_epoch();
				m_ref = luaL_ref(L, LUA_REGISTRYINDEX);
			}

			void replace(lua_State* L_)
			{
				lua_rawseti(L_, LUA_REGISTRYINDEX, m_ref);
			}

			// L may not be the same pointer as
			// was used when creating this reference
			// since it may be a thread that shares
			// the same globals table.
			void get(lua_State* L_) const
			{
				assert(m_ref != LUA_NOREF);
				assert(L_);
				lua_rawgeti(L_, LUA_REGISTRYINDEX, m_ref);
			}

			void reset()
			{
				if(L && m_ref != LUA_NOREF)
				{
					auto alive = lua_state_alive_hook();
					if((!alive || alive(L)) && m_epoch == lua_state_epoch())
						luaL_unref(L, LUA_REGISTRYINDEX, m_ref);
				}
				m_ref = LUA_NOREF;
			}

			void swap(lua_reference& r)
			{
				assert(r.L == L);
				std::swap(r.m_ref, m_ref);
			}

		private:
			lua_State* L;
			int m_ref;
			unsigned m_epoch;
		};

	}
}

#endif // LUABIND_REF_HPP_INCLUDED

