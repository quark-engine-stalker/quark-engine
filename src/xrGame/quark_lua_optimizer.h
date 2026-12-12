#pragma once

#include <string>
#include <string_view>

struct lua_State;

namespace quark_lua
{
void register_alife(lua_State* L);
void register_level_lookup(lua_State* L);
void register_server_metadata(lua_State* L);
void register_ini_lookup(lua_State* L);
void register_scan_predicates(lua_State* L);
std::string optimize_source(lua_State* L, std::string_view module, std::string_view source);
}
