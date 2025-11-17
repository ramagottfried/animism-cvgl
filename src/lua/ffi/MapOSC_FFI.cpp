#include "MapOSC_FFI.h"
#include "MapOSC.hpp"
#include <iostream>

// Helper to safely get the MapOSC* from the Lua userdata object.
static MapOSC* check_bundle(lua_State* L, int index = 1) {
    void* userdata = luaL_checkudata(L, index, "cvgl.MapOSC");
    return *static_cast<MapOSC**>(userdata);
}

/**
 * @brief The 'add' method. Lua usage: bundle:add("/address", value1, value2, ...)
 */
static int l_bundle_add(lua_State* L) {
    MapOSC* bundle = check_bundle(L);
    const char* address = luaL_checkstring(L, 2);
    int n_args = lua_gettop(L);

    if (!bundle) return 0;

    OSCAtomVector& msg = (*bundle)[address];
    msg.clear();

    for (int i = 3; i <= n_args; ++i) {
        int type = lua_type(L, i);
        switch (type) {
            case LUA_TNUMBER:
                msg.appendValue((float)lua_tonumber(L, i));
                break;
            case LUA_TSTRING:
                msg.appendValue(lua_tostring(L, i));
                break;
            case LUA_TBOOLEAN:
                msg.appendValue(lua_toboolean(L, i) != 0);
                break;
            default:
                // Silently ignore unhandled types for now
                break;
        }
    }
    return 0;
}

/**
 * @brief The 'clear' method. Lua usage: bundle:clear()
 */
static int l_bundle_clear(lua_State* L) {
    MapOSC* bundle = check_bundle(L);
    if (bundle) {
        bundle->clear();
    }
    return 0;
}

// --- NEW GETTER METHODS ---

/**
 * @brief Checks if an address exists in the bundle.
 * Lua usage: exists = bundle:exists("/address")
 */
static int l_bundle_exists(lua_State* L) {
    MapOSC* bundle = check_bundle(L);
    const char* address = luaL_checkstring(L, 2);
    if (bundle) {
        lua_pushboolean(L, bundle->addressExists(address));
    } else {
        lua_pushboolean(L, 0);
    }
    return 1;
}

/**
 * @brief A generic getter that returns all atoms for an address as multiple return values.
 * Lua usage: val1, val2, ... = bundle:get("/address")
 */
static int l_bundle_get(lua_State* L) {
    MapOSC* bundle = check_bundle(L);
    const char* address = luaL_checkstring(L, 2);

    if (bundle && bundle->addressExists(address)) {
        const OSCAtomVector& msg = bundle->at(address);
        if (msg.size() == 0) {
            lua_pushnil(L);
            return 1; // Return nil if address exists but has no atoms
        }

        for (size_t i = 0; i < msg.size(); ++i) {
            const OSCAtom& atom = msg[i];
            char type = atom.typetag();

            // The typetag() method returns 'T' or 'F' for booleans
            if (type == 'T' || type == 'F') {
                lua_pushboolean(L, atom.get<bool>());
            } else {
                switch (type) {
                    case 'f':
                        lua_pushnumber(L, atom.get<float>());
                        break;
                    case 'd':
                        lua_pushnumber(L, atom.get<double>());
                        break;
                    case 'i':
                        lua_pushinteger(L, atom.get<int32_t>());
                        break;
                    case 'h':
                        lua_pushinteger(L, atom.get<int64_t>());
                        break;
                    case 's':
                        lua_pushstring(L, atom.get<std::string>().c_str());
                        break;
                    // Note: Not handling nested bundles ('.') for now to keep it simple
                    default:
                        lua_pushnil(L); // Push nil for other unhandled types
                        break;
                }
            }
        }
        return msg.size(); // Return the number of values pushed to the stack
    }

    lua_pushnil(L); // If address doesn't exist, return a single nil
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
