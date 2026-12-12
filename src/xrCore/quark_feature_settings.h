#pragma once

#include "xrCore.h"
#include <atomic>
#include <cstring>

namespace quark_features
{
extern XRCORE_API std::atomic_bool lua_optimizer;
extern XRCORE_API std::atomic_bool memory_management;

inline bool lua_optimizer_allowed()
{
	static const bool allowed = !std::strstr(Core.Params, "-no_quark_lua_optimizer");
	return allowed;
}

inline bool memory_management_allowed()
{
	static const bool allowed = !std::strstr(Core.Params, "-no_quark_memory_management");
	return allowed;
}
}
