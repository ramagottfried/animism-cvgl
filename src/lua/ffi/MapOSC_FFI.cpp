// In /Users/rgottfri/Documents/dev/animism-cvgl/src/lua/ffi/MapOSC_FFI.cpp

#include "MapOSC_FFI.h"
#include "MapOSC.hpp"
#include "lua.hpp"

#include <iostream>

// Helper to safely get the MapOSC* from the Lua userdata object.
static MapOSC* check_maposc_bundle(lua_State* L, int index = 1) {
    void* userdata = luaL_checkudata(L, index, "cvgl.MapOSC");
    return *static_cast<MapOSC**>(userdata);
}

/**
 * @brief The 'add' method. Lua usage: bundle:add("/address", value1, value2, ...)
 */
static int l_bundle_add(lua_State* L) {
    // 1. Get the bundle and address.
    MapOSC* bundle = check_maposc_bundle(L);
    const char* address = luaL_checkstring(L, 2);
    if (!bundle || !address) {
        return luaL_error(L, "Invalid bundle or address passed to add()");
    }

    // 2. Create an OSCAtomVector to hold the arguments.
    OSCAtomVector atoms;
    int n_stack_args = lua_gettop(L); // Total number of items on the stack.

    // 3. Loop through all value arguments (from index 3 to top).
    for (int i = 3; i <= n_stack_args; ++i) {
        int type = lua_type(L, i);
        switch (type) {
            case LUA_TNUMBER:
            {
                // Use lua_tonumber and manually check if it's an integer for LuaJIT.
                double num = lua_tonumber(L, i);
                if (num == static_cast<double>(static_cast<int32_t>(num))) {
                    atoms.appendValue(static_cast<int32_t>(num));
                } else {
                    atoms.appendValue(static_cast<float>(num));
                }
            }
                break;
            case LUA_TSTRING:
                atoms.appendValue(std::string(lua_tostring(L, i)));
                break;
            case LUA_TBOOLEAN:
                atoms.appendValue(static_cast<bool>(lua_toboolean(L, i)));
                break;

            case LUA_TTABLE:
                // If we get a table, iterate through it assuming it's an array of numbers.
                lua_pushnil(L); // first key for lua_next
                while (lua_next(L, i) != 0) {
                    if (lua_isnumber(L, -1)) {
                        atoms.appendValue(static_cast<float>(lua_tonumber(L, -1)));
                    }
                    lua_pop(L, 1); // pop value, leave key for next iteration
                }
                break;

            default:
                // Ignore other types like nil, function, etc.
                break;
        }
    }

    // 4. FIX: Directly assign the completed atom vector to the bundle's map.
    // This avoids the incorrect template instantiation.
    (*bundle)[address] = atoms;

    return 0; // This function returns nothing to Lua.
}

/**
 * @brief The 'clear' method. Lua usage: bundle:clear()
 */
static int l_bundle_clear(lua_State* L) {
    MapOSC* bundle = check_maposc_bundle(L);
    if (bundle) {
        bundle->clear();
    }
    return 0;
}

/**
 * @brief Checks if an address exists in the bundle.
 * Lua usage: exists = bundle:exists("/address")
 */
static int l_bundle_exists(lua_State* L) {
    MapOSC* bundle = check_maposc_bundle(L);
    const char* address = luaL_checkstring(L, 2);
    if (bundle) {
        lua_pushboolean(L, bundle->addressExists(address));
    } else {
        lua_pushboolean(L, 0);
    }
    return 1;
}


/**
 * @brief A generic getter that returns atoms for an address, with an optional default.
 */
static int l_bundle_get(lua_State* L) {
    int n_args = lua_gettop(L);
    MapOSC* bundle = check_maposc_bundle(L);
    const char* address = luaL_checkstring(L, 2);

    // Case 1: The address exists in the bundle.
    if (bundle && bundle->addressExists(address)) {
        const OSCAtomVector& msg = bundle->at(address);
        if (msg.size() == 0) {
            lua_pushnil(L);
            return 1;
        }

        for (size_t i = 0; i < msg.size(); ++i) {
            const OSCAtom& atom = msg[i];
            char type = atom.typetag();

            switch (type) {
                case 'f': lua_pushnumber(L, atom.get<float>()); break;
                case 'd': lua_pushnumber(L, atom.get<double>()); break;
                // FIX: Use lua_pushnumber for LuaJIT compatibility
                case 'i': lua_pushnumber(L, atom.get<int32_t>()); break;
                case 'h': lua_pushnumber(L, atom.get<int64_t>()); break;
                case 's': lua_pushstring(L, atom.get<std::string>().c_str()); break;
                case 'T':
                case 'F':
                    lua_pushboolean(L, atom.get<bool>());
                    break;
                default: lua_pushnil(L); break;
            }
        }
        return msg.size();
    }

    // Case 2 & 3 (default value handling)
    if (n_args >= 3) {
        lua_pushvalue(L, 3);
        return 1;
    }

    lua_pushnil(L);
    return 1;
}


// A list of all methods to be registered for our bundle object.
static const struct luaL_Reg bundle_methods[] = {
    // Setters
    { "add",   l_bundle_add },
    { "clear", l_bundle_clear },
    // Getters
    { "exists", l_bundle_exists },
    { "get",    l_bundle_get },
    { NULL,    NULL } // Sentinel
};

// The main initialization function that sets up the Lua environment.
void MapOSC_FFI::init(lua_State* L) {
    luaL_newmetatable(L, "cvgl.MapOSC");
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_setfuncs(L, bundle_methods, 0);
    lua_pop(L, 1);
}
