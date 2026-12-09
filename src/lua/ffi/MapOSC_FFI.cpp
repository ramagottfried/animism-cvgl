#include "lua/ffi/MapOSC_FFI.hpp"
#include "io/MapOSC.hpp"
#include "lua.hpp"

#include <iostream>

static MapOSC *check_maposc_bundle(lua_State *L, int index = 1)
{
  void *userdata = luaL_checkudata(L, index, "cvgl.MapOSC");
  return *static_cast<MapOSC **>(userdata);
}

/**
 * @brief The 'add' method. Lua usage: bundle:add("/address", value1, value2,
 * ...)
 */
static int l_bundle_add(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  const char *address = luaL_checkstring(L, 2);
  if (!bundle || !address)
  {
    return luaL_error(L, "Invalid bundle or address passed to add()");
  }

  OSCAtomVector atoms;
  int n_stack_args = lua_gettop(L);

  // Value arguments run from index 3 to the top.
  for (int i = 3; i <= n_stack_args; ++i)
  {
    int type = lua_type(L, i);
    switch (type)
    {
    case LUA_TNUMBER:
    {
      // LuaJIT numbers are doubles: a whole value is sent as int32, else as float.
      double num = lua_tonumber(L, i);
      if (num == static_cast<double>(static_cast<int32_t>(num)))
      {
        atoms.appendValue(static_cast<int32_t>(num));
      }
      else
      {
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
      // A table is an array of numbers.
      lua_pushnil(L);
      while (lua_next(L, i) != 0)
      {
        if (lua_isnumber(L, -1))
        {
          atoms.appendValue(static_cast<float>(lua_tonumber(L, -1)));
        }
        lua_pop(L, 1); // pop value, leave key for next iteration
      }
      break;

    default:
      // other types (nil, function, ...) are ignored
      break;
    }
  }

  (*bundle)[address] = atoms;

  return 0;
}

/**
 * @brief The 'set' method. Sets multiple OSC messages from a Lua table.
 * Lua usage: bundle:set({ ["/address1"] = value1, ["/address2"] = {v1, v2} })
 */
static int l_bundle_set(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  if (!bundle)
  {
    return luaL_error(L, "Invalid bundle passed to set()");
  }

  if (!lua_istable(L, 2))
  {
    return luaL_error(L, "set() requires a table argument");
  }

  lua_pushnil(L); // First key
  while (lua_next(L, 2) != 0)
  {
    if (!lua_isstring(L, -2))
    {
      lua_pop(L, 1); // Pop value, continue
      continue;
    }

    const char *address = lua_tostring(L, -2);
    OSCAtomVector atoms;

    int value_type = lua_type(L, -1);
    switch (value_type)
    {
    case LUA_TNUMBER:
    {
      double num = lua_tonumber(L, -1);
      if (num == static_cast<double>(static_cast<int32_t>(num)))
      {
        atoms.appendValue(static_cast<int32_t>(num));
      }
      else
      {
        atoms.appendValue(static_cast<float>(num));
      }
    }
    break;
    case LUA_TSTRING:
      atoms.appendValue(std::string(lua_tostring(L, -1)));
      break;
    case LUA_TBOOLEAN:
      atoms.appendValue(static_cast<bool>(lua_toboolean(L, -1)));
      break;
    case LUA_TTABLE:
      // Value is an array of values
      lua_pushnil(L);
      while (lua_next(L, -2) != 0)
      {
        if (lua_isnumber(L, -1))
        {
          double num = lua_tonumber(L, -1);
          if (num == static_cast<double>(static_cast<int32_t>(num)))
          {
            atoms.appendValue(static_cast<int32_t>(num));
          }
          else
          {
            atoms.appendValue(static_cast<float>(num));
          }
        }
        else if (lua_isstring(L, -1))
        {
          atoms.appendValue(std::string(lua_tostring(L, -1)));
        }
        else if (lua_isboolean(L, -1))
        {
          atoms.appendValue(static_cast<bool>(lua_toboolean(L, -1)));
        }
        lua_pop(L, 1);
      }
      break;
    default:
      break;
    }

    if (atoms.size() > 0)
    {
      (*bundle)[address] = atoms;
    }

    lua_pop(L, 1); // Pop value, keep key for next iteration
  }

  return 0;
}

/**
 * @brief The 'clear' method. Lua usage: bundle:clear()
 */
static int l_bundle_clear(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  if (bundle)
  {
    bundle->clear();
  }
  return 0;
}

/**
 * @brief Checks if an address exists in the bundle.
 * Lua usage: exists = bundle:exists("/address")
 */
static int l_bundle_exists(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  const char *address = luaL_checkstring(L, 2);
  if (bundle)
  {
    lua_pushboolean(L, bundle->addressExists(address));
  }
  else
  {
    lua_pushboolean(L, 0);
  }
  return 1;
}

/**
 * @brief A generic getter that returns atoms for an address, with an optional
 * default.
 */
static int l_bundle_get(lua_State *L)
{
  int n_args = lua_gettop(L);
  MapOSC *bundle = check_maposc_bundle(L);
  const char *address = luaL_checkstring(L, 2);

  if (bundle && bundle->addressExists(address))
  {
    const OSCAtomVector &msg = bundle->at(address);
    size_t msgSize = msg.size();

    if (msgSize == 0)
    {
      lua_pushnil(L);
      return 1;
    }

    auto pushAtom = [&](const OSCAtom &atom)
    {
      char type = atom.typetag();
      switch (type)
      {
      case 'f':
        lua_pushnumber(L, atom.get<float>());
        break;
      case 'd':
        lua_pushnumber(L, atom.get<double>());
        break;
      case 'i':
        lua_pushnumber(L, atom.get<int32_t>());
        break;
      case 'h':
        lua_pushnumber(L, atom.get<int64_t>());
        break;
      case 's':
        lua_pushstring(L, atom.get<std::string>().c_str());
        break;
      case 'T':
      case 'F':
        lua_pushboolean(L, atom.get<bool>());
        break;
      default:
        lua_pushnil(L);
        break;
      }
    };

    // One value is returned directly, several as a 1-based table.
    if (msgSize == 1)
    {
      pushAtom(msg[0]);
      return 1;
    }

    lua_newtable(L);
    for (size_t i = 0; i < msgSize; ++i)
    {
      lua_pushinteger(L, i + 1);
      pushAtom(msg[i]);
      lua_settable(L, -3);
    }
    return 1;
  }

  // Address missing: the optional default, else nil.
  if (n_args >= 3)
  {
    lua_pushvalue(L, 3);
    return 1;
  }

  lua_pushnil(L);
  return 1;
}

/**
 * @brief Sets the bundle timetag. usage: bundle:setTimetag(value)
 */
static int l_bundle_setTimetag(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  if (bundle)
  {
    double val = luaL_checknumber(L, 2);
    // A double carries 53 bits, so a large timetag loses precision.
    bundle->setTimetag(static_cast<uint64_t>(val));
  }
  return 0;
}

/**
 * @brief Gets the bundle timetag. usage: val = bundle:getTimetag()
 */
static int l_bundle_getTimetag(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  if (bundle)
  {
    lua_pushnumber(L, static_cast<double>(bundle->getTimetag()));
  }
  else
  {
    lua_pushnil(L);
  }
  return 1;
}

/**
 * @brief Computes a timetag with offset. usage: val = bundle:computeTimetag(offset)
 */
static int l_computeTimetag(lua_State *L)
{
  // Static helper: self is ignored.
  double offset = luaL_optnumber(L, 2, 0.0);
  uint64_t tag = MapOSC::computeTimetag(offset);
  lua_pushnumber(L, static_cast<double>(tag));
  return 1;
}

/**
 * @brief Prints the bundle contents to stdout. usage: bundle:print()
 */
static int l_bundle_print(lua_State *L)
{
  MapOSC *bundle = check_maposc_bundle(L);
  if (bundle)
  {
    bundle->print();
  }
  return 0;
}

static const struct luaL_Reg bundle_methods[] = {
    {"add", l_bundle_add},
    {"set", l_bundle_set},
    {"clear", l_bundle_clear},
    {"print", l_bundle_print},
    {"exists", l_bundle_exists},
    {"get", l_bundle_get},
    {"setTimetag", l_bundle_setTimetag},
    {"getTimetag", l_bundle_getTimetag},
    {"computeTimetag", l_computeTimetag},
    {NULL, NULL}
};

void MapOSC_FFI::init(lua_State *L)
{
  luaL_newmetatable(L, "cvgl.MapOSC");
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  luaL_setfuncs(L, bundle_methods, 0);
  lua_pop(L, 1);
}
