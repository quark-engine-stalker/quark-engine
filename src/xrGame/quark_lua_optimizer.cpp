#include "pch_script.h"
#include "quark_lua_optimizer.h"

#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "script_game_object.h"
#include "script_ini_file.h"
#include "script_engine.h"
#include "../xrCore/quark_feature_settings.h"

#include <luabind/detail/class_registry.hpp>
#include <luabind/detail/convert_to_lua.hpp>
#include <bcrypt.h>
#include <cmath>
#include <cstring>
#include <limits>

#pragma comment(lib, "bcrypt.lib")

extern "C" LUA_API void* luaJIT_getcheckedref(lua_State*, int, int, int, size_t);
extern "C" LUA_API int luaJIT_isplainreffieldabsent(lua_State*, int, int);

extern "C" LUA_API int luaJIT_isstringfind(lua_State*, int);
extern "C" LUA_API int luaJIT_isstringdump(lua_State*, int);
extern "C" LUA_API int luaJIT_istypefunction(lua_State*, int);

CScriptGameObject* get_object_by_id(u16 id);
LPCSTR get_section_name(const CSE_Abstract*);
int auto_load(lua_State*);

namespace
{
constexpr LPCSTR kQuarkAlifeObjectFallbackRegistryKey = "QUARK_ENGINE.alife_object_fallback";

bool enabled()
{
	return quark_features::lua_optimizer.load(std::memory_order_relaxed) &&
		quark_features::lua_optimizer_allowed();
}

int call_original(lua_State* L)
{
	const int arguments = lua_gettop(L);
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, arguments, LUA_MULTRET);
	return lua_gettop(L);
}

int level_object_by_id(lua_State* L)
{
	if (enabled() && lua_gettop(L) == 1 && lua_type(L, 1) == LUA_TNUMBER)
	{
		const lua_Number number = lua_tonumber(L, 1);
		if (number >= 0 && number <= 0xffff)
		{
			const auto id = static_cast<u16>(number);
			if (number == id)
			{
				luabind::detail::convert_to_lua(L, get_object_by_id(id));
				return 1;
			}
		}
	}
	return call_original(L);
}

const CSE_ALifeDynamicObject* native_server_object(lua_State* L)
{
	if (!enabled() || lua_gettop(L) != 1 || lua_type(L, 1) != LUA_TUSERDATA || !lua_getmetatable(L, 1))
		return nullptr;
	const bool native_metatable = lua_rawequal(L, -1, lua_upvalueindex(3)) != 0;
	lua_pop(L, 1);
	if (!native_metatable || lua_objlen(L, 1) != sizeof(luabind::detail::object_rep))
		return nullptr;
	const auto* object = static_cast<const luabind::detail::object_rep*>(lua_touserdata(L, 1));
	if (object->crep() != lua_touserdata(L, lua_upvalueindex(2)))
		return nullptr;
	return static_cast<const CSE_ALifeDynamicObject*>(object->ptr());
}

int server_clsid(lua_State* L)
{
	if (const auto* object = native_server_object(L))
	{
		lua_pushinteger(L, object->script_clsid());
		return 1;
	}
	return call_original(L);
}

int server_section(lua_State* L)
{
	if (const auto* object = native_server_object(L))
	{
		lua_pushstring(L, object->name());
		return 1;
	}
	return call_original(L);
}

int optional_ini_string(lua_State* L)
{
	if (!enabled() || lua_type(L, 1) != LUA_TUSERDATA ||
		lua_type(L, 2) != LUA_TSTRING || lua_type(L, 3) != LUA_TSTRING ||
		lua_objlen(L, 1) != sizeof(luabind::detail::object_rep) || !lua_getmetatable(L, 1))
		return 0;
	const bool native_metatable = lua_rawequal(L, -1, lua_upvalueindex(2)) != 0;
	lua_pop(L, 1);
	if (!native_metatable)
		return 0;
	const auto* object = static_cast<const luabind::detail::object_rep*>(lua_touserdata(L, 1));
	if (object->crep() != lua_touserdata(L, lua_upvalueindex(1)) || !object->ptr())
		return 0;

	// A mod may replace either of the Lua-visible methods used by r_string_ex.
	lua_pushliteral(L, "line_exist");
	lua_rawget(L, lua_upvalueindex(3));
	lua_pushliteral(L, "r_string");
	lua_rawget(L, lua_upvalueindex(3));
	const bool original = lua_rawequal(L, -2, lua_upvalueindex(4)) &&
		lua_rawequal(L, -1, lua_upvalueindex(5));
	lua_pop(L, 2);
	if (!original)
		return 0;

	const auto* ini = static_cast<const CScriptIniFile*>(object->ptr());
	const auto* item = ini->find_item(lua_tostring(L, 2), lua_tostring(L, 3));
	const bool has_default = lua_gettop(L) >= 4;
	lua_pushboolean(L, true);
	if (item && *item->second)
		lua_pushstring(L, *item->second);
	else if (has_default)
		lua_pushvalue(L, 4);
	else
		lua_pushnil(L);
	return 2;
}

int script_alife_object_fast_lua(lua_State* L)
{
	if (lua_gettop(L) >= 1 && lua_type(L, 1) == LUA_TNUMBER)
	{
		const lua_Number number = lua_tonumber(L, 1);
		const lua_Integer integer = lua_tointeger(L, 1);

		if (number == static_cast<lua_Number>(integer) && integer >= 0 && integer < 0xffff)
		{
			const CALifeSimulator* const simulator = ai().get_alife();
			if (!simulator)
				goto fallback;

			CSE_ALifeDynamicObject* const object =
				simulator->objects().object(static_cast<ALife::_OBJECT_ID>(integer), true);
			luabind::detail::convert_to_lua(L, object);
			return 1;
		}
	}

 fallback:
	const int argument_count = lua_gettop(L);
	lua_getfield(L, LUA_REGISTRYINDEX, kQuarkAlifeObjectFallbackRegistryKey);
	if (!lua_isfunction(L, -1))
	{
		lua_pop(L, 1);
		return 0;
	}

	lua_insert(L, 1);
	lua_call(L, argument_count, LUA_MULTRET);
	return lua_gettop(L);
}

// sim:object(id): GAMMA scripts call it for every id from 1 to 65534 (task targets,
// news). Same result as the (id) overload without luabind overload matching; any
// other call goes to the luabind overloads kept in upvalue 1.
int script_alife_object_method_lua(lua_State* L)
{
	const CALifeSimulator* const simulator = ai().get_alife();
	const luabind::detail::object_rep* const self = luabind::detail::is_class_object(L, 1);
	if (lua_gettop(L) == 2 && simulator && self && self->ptr() == simulator && lua_type(L, 2) == LUA_TNUMBER)
	{
		const lua_Number number = lua_tonumber(L, 2);
		const lua_Integer integer = lua_tointeger(L, 2);
		if (number == static_cast<lua_Number>(integer) && integer >= 0 && integer < 0xffff)
		{
			luabind::detail::convert_to_lua(L,
				simulator->objects().object(static_cast<ALife::_OBJECT_ID>(integer), true));
			return 1;
		}
	}

	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

// The reviewed scripts scan IDs 1..65534. Resume by ID instead of retaining a
// map iterator or taking a snapshot: bodies can release objects or spawn more.
constexpr u32 kScriptScanEnd = 0xffff;

int push_next_alife_object(lua_State* L, const CALifeSimulator* simulator, u32 id)
{
	if (!simulator)
		return 0;
	CSE_ALifeDynamicObject* const object = simulator->objects().next_script_object(id, kScriptScanEnd);
	if (!object)
		return 0;
	lua_pushinteger(L, id);
	luabind::detail::convert_to_lua(L, object);
	return 2;
}

enum class Scan { All, Stalkers, Anomalies, Monsters, Droppers };

template <Scan scan>
int push_next_candidate(lua_State* L, const CALifeSimulator* simulator, u32 id, int environment);

template <Scan scan>
int step_alife_id_scan(lua_State* L)
{
	const lua_Integer previous = luaL_checkinteger(L, 2);
	if (previous < 0 || previous >= kScriptScanEnd - 1)
		return 0;
	const u32 id = static_cast<u32>(previous) + 1;
	const CALifeSimulator* const simulator = ai().get_alife();
	lua_pushvalue(L, lua_upvalueindex(1)); // Lookup captured by the original script.
	if (enabled() && simulator && lua_touserdata(L, lua_upvalueindex(2)) == simulator)
	{
		if constexpr (scan != Scan::All)
		{
			lua_getfenv(L, lua_upvalueindex(3));
			return push_next_candidate<scan>(L, simulator, id, lua_gettop(L));
		}
		return push_next_alife_object(L, simulator, id);
	}

	// Respect substituted lookup functions, including their calls for absent IDs.
	lua_pushvalue(L, 1);
	lua_pushinteger(L, id);
	lua_call(L, 2, 1);
	lua_pushinteger(L, id);
	lua_insert(L, -2);
	return 2;
}

constexpr char kStalkerScanClass[] = "QUARK_ENGINE.stalker_scan_class";
constexpr char kStalkerScanPredicate[] = "QUARK_ENGINE.stalker_scan_predicate";
constexpr char kStalkerScanObject[] = "QUARK_ENGINE.stalker_scan_object";
constexpr const char* stalker_classes[] = {"script_stalker", "script_actor", "stalker", "actor"};

// Read a raw module binding or the usual __index = _G inheritance, without
// running a mod's lookup hooks. Leaves a non-nil value only on success.
bool push_plain_binding(lua_State* L, int environment, const char* name)
{
	lua_pushstring(L, name);
	lua_rawget(L, environment);
	if (!lua_isnil(L, -1))
		return true;
	lua_pop(L, 1);
	if (!lua_getmetatable(L, environment))
		return false;
	lua_pushliteral(L, "__index");
	lua_rawget(L, -2);
	const bool inherits_globals = lua_rawequal(L, -1, LUA_GLOBALSINDEX) != 0;
	lua_pop(L, 2);
	if (!inherits_globals)
		return false;
	lua_pushstring(L, name);
	lua_rawget(L, LUA_GLOBALSINDEX);
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		return false;
	}
	return true;
}

bool matches_saved_index(lua_State* L, int metatable, int saved)
{
	lua_pushliteral(L, "__index");
	lua_rawget(L, metatable);
	lua_rawgeti(L, saved, 2);
	const bool same = lua_rawequal(L, -1, -2) != 0;
	lua_pop(L, 2);
	return same;
}

bool read_stalker_classes(lua_State* L, int (&classes)[4])
{
	const auto read = [&]()
	{
		if (!push_plain_binding(L, 1, "IsStalker"))
			return false;
		const int predicate = lua_gettop(L);
		lua_getfield(L, LUA_REGISTRYINDEX, kStalkerScanPredicate);
		if (!lua_isfunction(L, -1) || !lua_rawequal(L, -1, predicate))
			return false;
		lua_getfenv(L, predicate);
		if (!lua_rawequal(L, -1, LUA_GLOBALSINDEX))
			return false;

		lua_getfield(L, LUA_REGISTRYINDEX, kStalkerScanClass);
		const int saved = lua_gettop(L);
		if (!lua_istable(L, saved))
			return false;
		lua_pushliteral(L, "clsid");
		lua_rawget(L, LUA_GLOBALSINDEX);
		lua_rawgeti(L, saved, 1);
		if (!lua_rawequal(L, -1, -2) || !lua_getmetatable(L, -1) ||
			!matches_saved_index(L, lua_gettop(L), saved))
			return false;
		lua_rawgeti(L, saved, 3); // live overrides in the class's default table
		const int members = lua_gettop(L);
		if (lua_getmetatable(L, members))
			return false;
		for (int i = 0; i < 4; ++i)
		{
			lua_pushstring(L, stalker_classes[i]);
			lua_rawget(L, members);
			if (lua_isnil(L, -1))
			{
				lua_pop(L, 1);
				lua_rawgeti(L, saved, 4 + i);
			}
			if (lua_type(L, -1) != LUA_TNUMBER)
				return false;
			const lua_Number number = lua_tonumber(L, -1);
			if (!(number >= 0 && number <= std::numeric_limits<int>::max()) || number != std::trunc(number))
				return false;
			classes[i] = static_cast<int>(number);
			lua_pop(L, 1);
		}
		return true;
	};
	const int top = lua_gettop(L);
	const bool valid = read();
	lua_settop(L, top);
	return valid;
}

// The stock predicates lazily initialize an upvalue table, then return
// classes[c] or false. Never initialize it here or skip a Lua lookup hook.
constexpr char kAnomalyPredicate[] = "QUARK_ENGINE.anomaly_predicate";
constexpr char kMonsterPredicate[] = "QUARK_ENGINE.monster_predicate";

constexpr char kGlobalIndex[] = "QUARK_ENGINE.global_index";

bool plain_global_index(lua_State* L)
{
	if (lua_isnil(L, -1))
		return true;
	if (lua_tocfunction(L, -1) != &auto_load)
	{
		// The reviewed global index wrapper resolves constants first, then
		// forwards to its captured loader. Recheck all three upvalues.
		lua_getfield(L, LUA_REGISTRYINDEX, kGlobalIndex);
		const int index = lua_gettop(L);
		if (!lua_isfunction(L, index) || !lua_rawequal(L, index, index - 1) ||
			!lua_getupvalue(L, index, 1) || !lua_istable(L, -1) || lua_getmetatable(L, -1))
			return false;
		lua_pushliteral(L, "_");
		lua_rawget(L, -2);
		if (lua_toboolean(L, -1) || !lua_getupvalue(L, index, 2) || !luaJIT_istypefunction(L, -1) ||
			!lua_getupvalue(L, index, 3) || lua_tocfunction(L, -1) != &auto_load)
			return false;
	}
	return ai().script_engine().no_file_exists("_");
}

bool plain_placeholder(lua_State* L, int environment)
{
	// IsAnomaly(_, cls) also evaluates the global "_". Only elide a plain
	// read, including the engine loader's previously confirmed missing file.
	if (push_plain_binding(L, environment, "_"))
	{
		lua_pop(L, 1);
		return true;
	}
	if (lua_getmetatable(L, environment))
	{
		lua_pushliteral(L, "__index");
		lua_rawget(L, -2);
		const bool globals = lua_rawequal(L, -1, LUA_GLOBALSINDEX) != 0;
		const bool plain = lua_isnil(L, -1) != 0;
		lua_pop(L, 2);
		if (!globals)
			return plain;
		if (lua_getmetatable(L, LUA_GLOBALSINDEX))
		{
			lua_pushliteral(L, "__index");
			lua_rawget(L, -2);
			const int top = lua_gettop(L) - 2;
			const bool safe = plain_global_index(L);
			lua_settop(L, top);
			return safe;
		}
	}
	return true;
}

template <Scan scan>
int push_class_set(lua_State* L, int environment)
{
	constexpr bool anomalies = scan == Scan::Anomalies;
	if (!plain_placeholder(L, environment) ||
		!push_plain_binding(L, environment, anomalies ? "IsAnomaly" : "IsMonster"))
		return 0;
	lua_getfield(L, LUA_REGISTRYINDEX, anomalies ? kAnomalyPredicate : kMonsterPredicate);
	if (!lua_isfunction(L, -1) || !lua_rawequal(L, -1, -2) ||
		!lua_getupvalue(L, -1, 1) || !lua_istable(L, -1) || lua_getmetatable(L, -1))
		return 0;
	return lua_gettop(L);
}

bool native_member_lookup(lua_State* L, const char* key, lua_CFunction expected)
{
	const int top = lua_gettop(L);
	lua_getfield(L, LUA_REGISTRYINDEX, kStalkerScanObject);
	const int object = lua_gettop(L);
	if (!lua_istable(L, object))
		return false;
	lua_rawgeti(L, object, 1);
	if (!matches_saved_index(L, lua_gettop(L), object))
		return false;
	lua_rawgeti(L, object, 3);
	lua_pushstring(L, key);
	lua_rawget(L, -2);
	const bool native = lua_tocfunction(L, -1) == expected;
	lua_settop(L, top);
	return native;
}

template <bool section>
bool is_native_method(lua_State* L)
{
	const auto function = lua_tocfunction(L, -1);
	if (function == (section ? &server_section : &server_clsid))
		return true;
	if (function != &luabind::detail::class_rep::function_dispatcher)
		return false;

	lua_getupvalue(L, -1, 2);
	const bool uses_instance = lua_isboolean(L, -1) && !lua_toboolean(L, -1);
	lua_pop(L, 1);
	if (!uses_instance)
		return false;
	lua_getupvalue(L, -1, 1);
	const auto* method = static_cast<const luabind::detail::method_rep*>(lua_touserdata(L, -1));
	lua_pop(L, 1);
	if (!method || method->overloads().size() != 1)
		return false;
	if constexpr (section)
	{
		using Callback = luabind::detail::mem_fn_callback<decltype(&get_section_name), CSE_Abstract>;
		const auto* bound = method->overloads().front().target<Callback>();
		return bound && bound->fn == &get_section_name;
	}
	using Callback = luabind::detail::mem_fn_callback<decltype(&CSE_Abstract::script_clsid), CSE_Abstract>;
	const auto* bound = method->overloads().front().target<Callback>();
	return bound && bound->fn == &CSE_Abstract::script_clsid;
}

// A script-derived wrapper may override a method on the instance, on its class,
// or via an index hook. Only skip it if ordinary lookup reaches the native binding.
template <bool section>
bool wrapped_method_is_native(lua_State* L, int table, int ref, int metatable, int key,
	const luabind::detail::class_rep*& last_class, bool& last_is_native)
{
	const auto* rep = static_cast<const luabind::detail::object_rep*>(
		luaJIT_getcheckedref(L, table, ref, metatable, sizeof(luabind::detail::object_rep)));
	if (!rep || (rep->flags() & luabind::detail::object_rep::call_super))
		return false;

	const auto& fields = rep->get_lua_table();
	if (!fields.is_valid() || !luaJIT_isplainreffieldabsent(L, fields.registry_index(), key))
		return false;

	const auto* type = rep->crep();
	if (type != last_class)
	{
		type->get_table(L);
		lua_pushvalue(L, key);
		lua_rawget(L, -2);
		last_class = type;
		last_is_native = is_native_method<section>(L);
		lua_pop(L, 2);
	}
	return last_is_native;
}

template <Scan scan>
int push_next_candidate(lua_State* L, const CALifeSimulator* simulator, u32 id, int environment)
{
	constexpr bool section = scan == Scan::Droppers;
	constexpr const char* member = section ? "section_name" : "clsid";
	if (lua_gethook(L) || !native_member_lookup(L, member, section ? &server_section : &server_clsid))
		return push_next_alife_object(L, simulator, id);

	int classes[4];
	int class_set = 0;
	if constexpr (scan == Scan::Stalkers)
	{
		if (!read_stalker_classes(L, classes))
			return push_next_alife_object(L, simulator, id);
	}
	else if constexpr (section)
	{
		if (!push_plain_binding(L, environment, "string") || !lua_istable(L, -1))
			return push_next_alife_object(L, simulator, id);
		lua_pushliteral(L, "find");
		lua_rawget(L, -2);
		if (!luaJIT_isstringfind(L, -1))
			return push_next_alife_object(L, simulator, id);
	}
	else
	{
		class_set = push_class_set<scan>(L, environment);
		if (!class_set)
			return push_next_alife_object(L, simulator, id);
	}

	// The raw lookups below do not run Lua. Recheck the dispatcher and start
	// with an empty method cache when the iterator resumes after a Lua callback.
	const auto* registry = luabind::detail::class_registry::get_registry(L);
	luabind::detail::getref(L, registry->lua_instance());
	const int metatable = lua_gettop(L);
	lua_pushliteral(L, "__index");
	lua_rawget(L, metatable);
	const bool plain_dispatch = lua_tocfunction(L, -1) == &luabind::detail::class_rep::lua_class_gettable;
	lua_pop(L, 1);
	lua_pushstring(L, member);
	const int key = lua_gettop(L);
	// No callback during this batch. The table stays on the stack, but the
	// weak values are never retained. Reacquire it on every iterator resume.
	lua_pushliteral(L, "__luabind_weak_refs");
	lua_rawget(L, LUA_REGISTRYINDEX);
	const int table = lua_gettop(L);
	const void* identity = lua_topointer(L, table);
	const luabind::detail::class_rep* last_class = nullptr;
	bool last_is_native = false;
	while (auto* object = simulator->objects().next_script_object(id, kScriptScanEnd))
	{
		bool candidate;
		if constexpr (section)
		{
			const char* name = object->name();
			candidate = !name || std::strstr(name, "dropper_");
		}
		else if constexpr (scan == Scan::Stalkers)
			candidate = std::find(std::begin(classes), std::end(classes), object->script_clsid()) != std::end(classes);
		else
		{
			lua_rawgeti(L, class_set, object->script_clsid());
			candidate = lua_toboolean(L, -1) != 0;
			lua_pop(L, 1);
		}
		if (candidate)
		{
			lua_pushinteger(L, id);
			luabind::detail::convert_to_lua(L, object);
			return 2;
		}
		if (luabind::back_reference<CSE_ALifeDynamicObject>::has_wrapper)
		{
			if (const auto* wrapper = luabind::detail::extract_wrap_base<CSE_ALifeDynamicObject>::extract(object))
			{
				const auto& self = luabind::detail::wrap_access::ref(*wrapper);
				if (!plain_dispatch || !wrapped_method_is_native<section>(L, table, self.id_for_table(identity),
					metatable, key, last_class, last_is_native))
				{
					lua_pushinteger(L, id);
					self.get(L);
					return 2;
				}
			}
		}
		++id;
	}
	return 0;
}

template <Scan scan>
int step_global_alife_id_scan(lua_State* L)
{
	const lua_Integer previous = luaL_checkinteger(L, 2);
	if (previous < 0 || previous >= kScriptScanEnd - 1)
		return 0;
	const u32 id = static_cast<u32>(previous) + 1;
	const bool optimize = enabled();

	// setfenv may have replaced the calling function's environment.
	lua_getfenv(L, lua_upvalueindex(1));
	lua_replace(L, 1);
	const bool plain_lookup = push_plain_binding(L, 1, "alife_object");
	if (!plain_lookup)
		lua_getfield(L, 1, "alife_object");
	if (optimize && plain_lookup && lua_tocfunction(L, -1) == &script_alife_object_fast_lua)
	{
		if (const CALifeSimulator* simulator = ai().get_alife())
		{
			if constexpr (scan != Scan::All)
				return push_next_candidate<scan>(L, simulator, id, 1);
			return push_next_alife_object(L, simulator, id);
		}
	}

	lua_pushinteger(L, id);
	lua_call(L, 1, 1);
	lua_pushinteger(L, id);
	lua_insert(L, -2);
	return 2;
}

int step_live_method_scan(lua_State* L)
{
	const lua_Integer previous = luaL_checkinteger(L, 2);
	if (previous < 0 || previous >= kScriptScanEnd - 1)
		return 0;
	const u32 id = static_cast<u32>(previous) + 1;
	lua_getfield(L, 1, "object");
	const CALifeSimulator* const simulator = ai().get_alife();
	if (enabled() && simulator && lua_touserdata(L, lua_upvalueindex(1)) == simulator &&
		lua_tocfunction(L, -1) == &script_alife_object_method_lua)
		return push_next_alife_object(L, simulator, id);

	lua_pushvalue(L, 1);
	lua_pushinteger(L, id);
	lua_call(L, 2, 1);
	lua_pushinteger(L, id);
	lua_insert(L, -2);
	return 2;
}

void push_scan_caller(lua_State* L)
{
	lua_Debug caller{};
	if (!lua_getstack(L, 1, &caller) || !lua_getinfo(L, "f", &caller))
		luaL_error(L, "ALife ID scan requires a Lua caller");
}

int script_alife_id_scan(lua_State* L)
{
	const int arguments = lua_gettop(L);
	const bool droppers = arguments == 1 && lua_type(L, 1) == LUA_TSTRING &&
		std::strcmp(lua_tostring(L, 1), "dropper_") == 0;
	if (arguments == 2 || arguments == 3)
	{
		const CALifeSimulator* const simulator = ai().get_alife();
		const auto* self = luabind::detail::is_class_object(L, 2);
		lua_pushvalue(L, 1);
		if (simulator && self && self->ptr() == simulator &&
			lua_tocfunction(L, 1) == &script_alife_object_method_lua)
			lua_pushlightuserdata(L, const_cast<CALifeSimulator*>(simulator));
		else
			lua_pushnil(L);
		if (arguments == 3)
		{
			push_scan_caller(L);
			lua_pushcclosure(L, lua_toboolean(L, 3) ? &step_alife_id_scan<Scan::Anomalies> :
				&step_alife_id_scan<Scan::Monsters>, 3);
		}
		else
			lua_pushcclosure(L, &step_alife_id_scan<Scan::All>, 2);
		lua_pushvalue(L, 2);
	}
	else if (arguments == 1 && !droppers && !lua_isboolean(L, 1))
	{
		const CALifeSimulator* const simulator = ai().get_alife();
		const auto* self = luabind::detail::is_class_object(L, 1);
		if (simulator && self && self->ptr() == simulator &&
			LUABIND_TYPE_INFO_EQUAL(self->crep()->type(), LUABIND_TYPEID(CALifeSimulator)))
			lua_pushlightuserdata(L, const_cast<CALifeSimulator*>(simulator));
		else
			lua_pushnil(L);
		lua_pushcclosure(L, &step_live_method_scan, 1);
		lua_pushvalue(L, 1);
	}
	else
	{
		// Global alife_object in the optimized caller may differ from _G.
		const bool stalkers = arguments && lua_isboolean(L, 1) && lua_toboolean(L, 1);
		push_scan_caller(L);
		lua_getfenv(L, -1);
		lua_insert(L, -2);
		lua_pushcclosure(L, droppers ? &step_global_alife_id_scan<Scan::Droppers> :
			stalkers ? &step_global_alife_id_scan<Scan::Stalkers> : &step_global_alife_id_scan<Scan::All>, 1);
		lua_insert(L, -2);
	}
	lua_pushinteger(L, 0);
	return 3;
}

struct AlifeScan
{
	u64 epoch;
	u32 first;
	u32 end;
	int clsid;
	bool filter;
};

int scan_integer(lua_State* L, int arg, int minimum, int maximum)
{
	const lua_Number value = luaL_checknumber(L, arg);
	if (!(value >= minimum && value <= maximum) || value != std::trunc(value))
		luaL_argerror(L, arg, "integer outside the supported range");
	return static_cast<int>(value);
}

template <bool return_object>
int step_public_scan(lua_State* L)
{
	const auto& scan = *static_cast<const AlifeScan*>(lua_touserdata(L, lua_upvalueindex(1)));
	const lua_Integer previous = luaL_checkinteger(L, 2);
	if (previous < static_cast<lua_Integer>(scan.first) - 1 ||
		previous >= static_cast<lua_Integer>(scan.end) - 1)
		return 0;
	const CALifeSimulator* const simulator = ai().get_alife();
	if (!simulator || simulator->objects().scan_epoch() != scan.epoch)
		return 0;

	const auto& registry = simulator->objects();
	u32 id = static_cast<u32>(previous + 1);
	while (CSE_ALifeDynamicObject* object = registry.next_script_object(id, scan.end))
	{
		if (!scan.filter || object->script_clsid() == scan.clsid)
		{
			lua_pushinteger(L, id);
			if constexpr (return_object)
			{
				luabind::detail::convert_to_lua(L, object);
				return 2;
			}
			return 1;
		}
		++id;
	}
	return 0;
}

template <bool return_object>
int public_scan(lua_State* L)
{
	constexpr int last_id = kScriptScanEnd - 1;
	const int first = lua_isnoneornil(L, 1) ? 0 : scan_integer(L, 1, 0, last_id);
	const int last = lua_isnoneornil(L, 2) ? last_id : scan_integer(L, 2, 0, last_id);
	const bool filter = !lua_isnoneornil(L, 3);
	const int clsid = filter ? scan_integer(L, 3, -1, std::numeric_limits<int>::max()) : 0;
	const CALifeSimulator* const simulator = ai().get_alife();
	const u64 epoch = simulator ? simulator->objects().scan_epoch() : 0;
	void* data = lua_newuserdata(L, sizeof(AlifeScan));
	new (data) AlifeScan{epoch, static_cast<u32>(first), static_cast<u32>(last + 1), clsid, filter};
	lua_pushcclosure(L, &step_public_scan<return_object>, 1);
	lua_pushnil(L);
	lua_pushinteger(L, first - 1);
	return 3;
}

// Fingerprints of the reviewed GAMMA 0.9.5.1 providers (CRLF and LF).
// Unknown mod versions and local overrides are compiled as supplied.
struct AlifeScanSource
{
	std::string_view module;
	size_t size;
	const char* sha256;
	unsigned loops;
};

bool matches_script_digest(std::string_view source, const char* expected)
{
	BCRYPT_ALG_HANDLE algorithm = nullptr;
	if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
		return false;
	UCHAR digest[32];
	BCRYPT_HASH_HANDLE hash = nullptr;
	NTSTATUS status = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
	if (status >= 0)
	{
		status = BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(source.data())),
			static_cast<ULONG>(source.size()), 0);
		if (status >= 0)
			status = BCryptFinishHash(hash, digest, sizeof(digest), 0);
		BCryptDestroyHash(hash);
	}
	BCryptCloseAlgorithmProvider(algorithm, 0);
	return status >= 0 && std::memcmp(digest, expected, sizeof(digest)) == 0;
}

constexpr AlifeScanSource alife_scan_sources[] = {
	{"drx_da_main", 123556, "\x83\x91\xac\xc8\x41\x6f\xa5\x8b\x70\xeb\x17\x27\x36\x9e\xbe\x42\x02\xca\x56\x36\x25\x1d\xc4\xe3\x76\x64\xb2\xfd\x91\x63\xda\x8c", 4},
	{"drx_da_main", 120015, "\xec\x49\xf8\x0b\xf4\xcd\xb9\x80\x88\x27\xf2\xee\x3a\xe1\x95\x6c\xfc\x29\x76\xf8\xdc\xbf\x85\x8a\xc3\x5f\xd3\xe2\x6a\x89\xad\x90", 4},
	{"model_dropper_mcm", 8878, "\x71\xca\xac\x0d\x2a\x6e\xd8\xa5\xba\xc5\xd5\x4d\x7b\x9e\xf3\x51\xcb\x38\xeb\x03\x84\x4d\xae\x6a\x5d\x19\x48\xc8\x84\xe8\xb5\x08", 1},
	{"model_dropper_mcm", 8608, "\x33\x8e\xdd\xeb\xbe\x08\xe2\x9d\xc0\xae\xdb\xb0\x82\x27\x65\xa5\xd6\x52\xf4\xcd\x9b\xce\xd8\x3a\x28\x38\x7c\xed\xe4\x13\x1b\x24", 1},
	{"new_tasks_addon_tasks_utils", 11970, "\x49\xb7\xeb\x8a\x38\x20\x3e\xcc\xee\x88\x36\xca\x6b\xa3\xaf\xe7\x36\x12\x33\x6b\x4e\x73\x98\x46\x8e\xd1\x5c\x94\x16\x59\x8c\x06", 1},
	{"tasks_measure", 20688, "\xdf\x44\x9e\x75\xa5\xba\xf3\x0f\x94\x3a\x14\x0d\x80\x25\x51\xf8\x7e\x68\x09\x6f\xe6\x20\x3c\x14\x64\x4f\xf9\x40\x06\x5f\xab\x75", 1},
	{"tasks_measure", 20030, "\x1e\xa0\xf3\x73\x1a\xfe\x2f\x89\x56\xe9\xb8\xa6\x9d\x88\x6f\x8d\x79\x7d\x86\x9f\x3c\x70\xca\xd1\x32\xb9\x69\x82\xe6\xe8\x47\x6c", 1},
	{"tasks_bounty", 8466, "\xc8\x3e\x42\xd6\xa0\xf1\xcb\x9a\xf3\xbf\x0d\x4a\x2f\xdb\x32\xc6\x48\xd2\x56\xb6\x9d\x1c\x70\xa8\xd0\x7b\xab\x26\x15\x01\x4b\x05", 1},
	{"tasks_defense", 18889, "\xac\xd8\xee\x3d\xe4\xb6\xca\xcf\x5d\xbb\x75\x2c\x3c\x2e\x68\x84\x25\xbf\xd2\x23\x4c\x7c\x95\x27\xef\xb1\x82\x85\x88\x2b\x3a\x08", 1},
	{"tasks_defense", 18348, "\xb4\x9b\xe6\x22\xab\xbc\x48\x5b\x0f\xe5\x41\x69\xc3\xa9\xf6\xa7\xef\x13\xa0\xce\x53\x11\x84\xad\x4a\xae\xd5\x1c\x09\x85\xfd\x11", 1},
	{"tasks_delivery", 12322, "\x23\xa9\x49\x35\xfa\x90\x66\x9e\xc2\x77\xcb\xef\xcc\xac\xb5\xa7\x7f\x83\x7b\x7b\x91\x66\x58\x81\x53\x07\x50\x18\x0a\x93\x5a\xb3", 1},
	{"tasks_agent_rescue", 17346, "\x31\xe0\x59\x96\xd5\xa0\xcf\x1f\xa2\x67\xf3\xb2\x13\x26\x29\xcf\x1b\x56\x93\x65\xd9\x79\x5b\xd6\x9c\x93\x18\xd9\xe8\x5a\x68\xae", 1},
};

}

void quark_lua::register_alife(lua_State* L)
{
	luabind::detail::set_member_lookup_enabled(&enabled);

	// These two lookup bindings already shipped independently of source rules.
	lua_pushcfunction(L, &script_alife_object_fast_lua);
	lua_setglobal(L, "__quark_alife_object_fast");
	lua_pushcfunction(L, &script_alife_id_scan);
	lua_setglobal(L, "__quark_alife_id_scan");

	if (auto* simulator_class =
		luabind::detail::class_registry::get_registry(L)->find_class(LUABIND_TYPEID(CALifeSimulator)))
	{
		simulator_class->get_table(L);
		lua_getfield(L, -1, "object");
		lua_pushcclosure(L, &script_alife_object_method_lua, 1);
		lua_setfield(L, -2, "object");
		lua_pop(L, 1);
	}

	lua_createtable(L, 0, 2);
	lua_pushcfunction(L, &public_scan<false>);
	lua_setfield(L, -2, "alife_ids");
	lua_pushcfunction(L, &public_scan<true>);
	lua_setfield(L, -2, "alife_objects");
	lua_setglobal(L, "quark_lua");
}

void quark_lua::register_level_lookup(lua_State* L)
{
	if (!quark_features::lua_optimizer_allowed())
		return;
	lua_getglobal(L, "level");
	lua_getfield(L, -1, "object_by_id");
	lua_pushcclosure(L, &level_object_by_id, 1);
	lua_setfield(L, -2, "object_by_id");
	lua_pop(L, 1);
}

void quark_lua::register_server_metadata(lua_State* L)
{
	if (!quark_features::lua_optimizer_allowed())
		return;
	auto* type = luabind::detail::class_registry::get_registry(L)->find_class(LUABIND_TYPEID(CSE_ALifeDynamicObject));
	if (!type)
		return;
	type->get_table(L);
	const auto bind = [&](const char* name, lua_CFunction fast)
	{
		lua_getfield(L, -1, name);
		if (!lua_isfunction(L, -1))
		{
			lua_pop(L, 1);
			return;
		}
		lua_pushlightuserdata(L, type);
		luabind::detail::getref(L, type->metatable_ref());
		lua_pushcclosure(L, fast, 3);
		lua_setfield(L, -2, name);
	};
	bind("clsid", &server_clsid);
	bind("section_name", &server_section);
	lua_createtable(L, 3, 0);
	luabind::detail::getref(L, type->metatable_ref());
	lua_pushliteral(L, "__index");
	lua_rawget(L, -2);
	lua_rawseti(L, -3, 2);
	lua_rawseti(L, -2, 1);
	lua_pushvalue(L, -2);
	lua_rawseti(L, -2, 3);
	lua_setfield(L, LUA_REGISTRYINDEX, kStalkerScanObject);
	lua_pop(L, 1);
}

void quark_lua::register_scan_predicates(lua_State* L)
{
	if (!quark_features::lua_optimizer_allowed())
		return;
	struct RestoreStack
	{
		lua_State* state;
		int top;
		~RestoreStack() { lua_settop(state, top); }
	} restore{L, lua_gettop(L)};

	// Verify the exact stripped bytecode of the class predicates and the
	// optional forwarding hook. Unknown implementations keep Lua dispatch.
	const auto remember = [&](int table, const char* name, const char* key, size_t size, const char* digest)
	{
		const int top = lua_gettop(L);
		lua_pushstring(L, name);
		lua_rawget(L, table);
		lua_pushliteral(L, "string");
		lua_rawget(L, LUA_GLOBALSINDEX);
		if (lua_istable(L, -1) && lua_isfunction(L, -2) && !lua_iscfunction(L, -2))
		{
			lua_pushliteral(L, "dump");
			lua_rawget(L, -2);
			if (!luaJIT_isstringdump(L, -1))
			{
				lua_settop(L, top);
				return;
			}
			lua_pushvalue(L, top + 1);
			lua_pushboolean(L, true);
			if (!lua_pcall(L, 2, 1, 0) && lua_type(L, -1) == LUA_TSTRING &&
				lua_objlen(L, -1) == size && matches_script_digest({lua_tostring(L, -1), size}, digest))
			{
				lua_pushvalue(L, top + 1);
				lua_setfield(L, LUA_REGISTRYINDEX, key);
				Msg("* [Quark Lua Optimizer] verified %s", name);
			}
		}
		lua_settop(L, top);
	};
	remember(LUA_GLOBALSINDEX, "IsAnomaly", kAnomalyPredicate, 722,
		"\x34\x72\xf0\xa0\xa4\x27\x8f\x40\x33\x45\x4d\x7f\x0f\x90\xf3\x2c\xb6\xe7\xce\x16\xfa\xa1\xb4\xf1\x38\xa8\x57\x81\xd9\xe0\x83\x25");
	remember(LUA_GLOBALSINDEX, "IsMonster", kMonsterPredicate, 963,
		"\x03\x63\xaa\xd5\x68\x8c\x8f\x15\x00\x5a\x69\x75\x71\x87\x2d\xed\x3e\xaa\x5e\x10\x27\x12\xcd\xf3\x43\x63\x78\xc5\x0d\xea\x4f\xc5");

	if (lua_getmetatable(L, LUA_GLOBALSINDEX))
	{
		remember(lua_gettop(L), "__index", kGlobalIndex, 167,
			"\x91\xd3\x1b\xa8\xdb\xdd\xf9\x14\x5d\xfa\x46\xa2\xce\x45\x9b\x7f\x6a\x9b\x4b\x79\x49\x9c\xb1\xb3\x74\x3c\xf8\x35\xae\x43\x33\xdd");
		lua_pop(L, 1);
	}

	// Compare stripped Lua bytecode against the reviewed, side-effect-free
	// predicate. Accept formatting/version differences, never a custom predicate.
	constexpr char verify[] = R"lua(
		local actual = IsStalker
		if type(actual) ~= 'function' then return end
		local function stock(o,c)
			if not (c) then c = o and o:clsid() end
			return c and (c == clsid.script_stalker or c == clsid.script_actor or c == clsid.stalker or c == clsid.actor) or false
		end
		local ok, bytes = pcall(string.dump, actual, true)
		if ok and bytes == string.dump(stock, true) then return actual end
	)lua";
	if (luaL_loadbuffer(L, verify, sizeof(verify) - 1, "@engine/quark_stalker_classifier") ||
		lua_pcall(L, 0, 1, 0) || !lua_isfunction(L, -1))
		return;
	lua_setfield(L, LUA_REGISTRYINDEX, kStalkerScanPredicate);

	lua_getglobal(L, "clsid");
	const int clsid = lua_gettop(L);
	if (!luabind::detail::is_class_rep(L, clsid))
		return;
	const auto* clsid_type = static_cast<const luabind::detail::class_rep*>(lua_touserdata(L, clsid));
	lua_createtable(L, 7, 0);
	const int saved = lua_gettop(L);
	for (int i = 0; i < 4; ++i)
	{
		lua_getfield(L, clsid, stalker_classes[i]);
		lua_rawseti(L, saved, 4 + i);
	}
	lua_pushvalue(L, clsid);
	lua_rawseti(L, saved, 1);
	lua_getmetatable(L, clsid);
	lua_pushliteral(L, "__index");
	lua_rawget(L, -2);
	lua_rawseti(L, saved, 2);
	lua_pop(L, 1);
	clsid_type->get_default_table(L);
	lua_rawseti(L, saved, 3);
	lua_setfield(L, LUA_REGISTRYINDEX, kStalkerScanClass);
	Msg("* [Quark Lua Optimizer] verified stalker classifier");
}

void quark_lua::register_ini_lookup(lua_State* L)
{
	if (!quark_features::lua_optimizer_allowed())
		return;
	auto* type = luabind::detail::class_registry::get_registry(L)->find_class(LUABIND_TYPEID(CScriptIniFile));
	if (!type)
		return;
	lua_pushlightuserdata(L, type);
	luabind::detail::getref(L, type->metatable_ref());
	type->get_table(L);
	lua_getfield(L, -1, "line_exist");
	lua_getfield(L, -2, "r_string");
	lua_pushcclosure(L, &optional_ini_string, 5);
	lua_setglobal(L, "__quark_optional_ini_string");
}

std::string quark_lua::optimize_source(lua_State* L, std::string_view module, std::string_view source)
{
	if (!quark_features::lua_optimizer_allowed())
		return {};
	if (module == "_g_patches" && source.size() == 47659 &&
		matches_script_digest(source, "\x7a\x51\x4d\x1c\x2f\x10\x2e\x08\x9a\x79\x10\x58\xe7\xcf\x48\xf4\x75\x4d\x52\xca\x0b\x36\x41\x09\x65\x0e\x8c\x53\x75\xd6\xf9\xa2"))
	{
		lua_getglobal(L, "__quark_optional_ini_string");
		const bool available = lua_iscfunction(L, -1) != 0;
		lua_pop(L, 1);
		if (!available)
			return {};
		constexpr std::string_view original = "return ini:line_exist(s, k) and ini:r_string(s, k) or def";
		const size_t offset = source.find(original);
		if (offset == std::string_view::npos)
			return {};
		std::string result(source);
		result.insert(offset,
			"local handled, value = __quark_optional_ini_string(ini, s, k, def); if handled then return value end; ");
		Msg("* [Quark Lua Optimizer] _g_patches: native optional INI read");
		return result;
	}

	const auto* rule = std::find_if(std::begin(alife_scan_sources), std::end(alife_scan_sources),
		[&](const AlifeScanSource& candidate)
		{
			return candidate.module == module && candidate.size == source.size();
		});
	if (rule == std::end(alife_scan_sources))
		return {};

	lua_getglobal(L, "__quark_alife_id_scan");
	const bool available = lua_iscfunction(L, -1) != 0;
	lua_pop(L, 1);
	if (!available)
		return {};

	if (!matches_script_digest(source, rule->sha256))
		return {};

	constexpr std::string_view lookup_prefix = "local se_obj = ";
	std::string result(source);
	unsigned loops = 0;
	size_t offset = 0;
	while ((offset = result.find("for ", offset)) != std::string::npos)
	{
		const size_t header_start = offset;
		offset += 4;
		const size_t previous_line = result.rfind('\n', header_start);
		const size_t line_start = previous_line == std::string::npos ? 0 : previous_line + 1;
		if (result.find_first_not_of("\t ", line_start) != header_start)
			continue;
		const size_t newline = result.find('\n', offset);
		if (newline == std::string::npos)
			break;

		std::string_view variable;
		std::string header;
		for (char ch : std::string_view(result).substr(header_start, newline - header_start))
		{
			if (ch != ' ' && ch != '\t' && ch != '\r')
				header.push_back(ch);
		}
		if (header == "fori=1,65534do")
			variable = "i";
		else if (header == "forid=1,65534do")
			variable = "id";
		else
			continue;

		const size_t lookup = result.find_first_not_of("\t ", newline + 1);
		if (lookup == std::string::npos)
			break;
		const size_t end = result.find_first_of("\r\n", lookup);
		const std::string_view line = std::string_view(result).substr(lookup, end - lookup);
		if (line.find(lookup_prefix) != 0)
			continue;

		const auto expression = line.substr(lookup_prefix.size());
		std::string_view arguments;
		if (module == "drx_da_main" && expression == "sim_object(sim, i)" && loops == 2)
			arguments = "sim_object, sim, true";
		else if (module == "drx_da_main" && expression == "alife_object(alife, i)")
			arguments = "alife_object, alife, false";
		else if (expression == "alife_object(alife, i)")
			arguments = "alife_object, alife";
		else if (expression == "sim_object(sim, i)")
			arguments = "sim_object, sim";
		else if (expression == "sim:object(i)" || expression == "sim:object(id)")
			arguments = "sim";
		else if (expression != "alife_object(i)")
			continue;
		else if (module == "new_tasks_addon_tasks_utils")
			arguments = "true";
		else if (module == "model_dropper_mcm")
			arguments = "\"dropper_\"";

		// Retain the blank line and its original ending for Lua stack traces.
		const size_t header_end = result[newline - 1] == '\r' ? newline - 1 : newline;
		result.erase(lookup, end - lookup);
		result.replace(header_start, header_end - header_start,
			"for " + std::string(variable) + ", se_obj in __quark_alife_id_scan(" + std::string(arguments) + ") do");
		++loops;
	}
	if (loops != rule->loops)
		return {};
	Msg("* [Quark Lua Optimizer] %s: %u native ALife ID scans", rule->module.data(), loops);
	return result;
}
