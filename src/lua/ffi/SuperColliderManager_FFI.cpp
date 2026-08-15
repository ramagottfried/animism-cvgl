#include "SuperColliderManager_FFI.h"
#include "SuperColliderManager.hpp"
#include <iostream>

// Helper to access the manager from Lua userdata
static SuperColliderManager *check_sc_manager(lua_State *L, int index = 1)
{
  void *userdata = luaL_checkudata(L, index, "cvgl.SuperColliderManager");
  return *static_cast<SuperColliderManager **>(userdata);
}

static int l_sc_verify(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  if (mgr)
    std::cout << "SuperColliderManager verified" << std::endl;
  else
    std::cout << "SuperColliderManager NOT verified" << std::endl;
  return 0;
}

static int l_sc_nextID(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int id = mgr->getNextId();

  // Check for optional arguments: nextID(type, duration)
  // Only register if BOTH type and duration are provided.
  // If user calls nextID("type") or nextID(), we do NOT register (untracked/infinite).
  if (lua_gettop(L) >= 3)
  {
    const char *type = luaL_checkstring(L, 2);
    // luaL_checkinteger throws if not integer, but we want to allow nil/missing for 3rd arg?
    // But we are in if (gettop >= 3), so 3rd arg exists.
    int duration = luaL_checkinteger(L, 3);
    mgr->registerNode(id, type, duration);
  }
  // If only 2 args, we do nothing (no default registration)

  lua_pushinteger(L, id);
  return 1;
}

static int l_sc_timestamp(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  double offset = luaL_optnumber(L, 2, 0.0);
  uint64_t ts = mgr->getTimestamp(offset);
  // Push as number (double) since Lua 5.1/JIT doesn't support uint64 well.
  // Precision loss is possible but standard for these environments.
  lua_pushnumber(L, static_cast<double>(ts));
  return 1;
}

static int l_sc_immediate(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  lua_pushnumber(L, static_cast<double>(mgr->getImmediateTag()));
  return 1;
}

static int l_sc_register(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);

  int id = luaL_checkinteger(L, 2);
  const char *type = luaL_checkstring(L, 3);
  int duration = luaL_checkinteger(L, 4);

  mgr->registerNode(id, type, duration);
  return 0;
}

static int l_sc_persistent(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *name = luaL_checkstring(L, 2);
  bool createIfMissing = lua_toboolean(L, 3);

  std::pair<int, bool> result = mgr->getPersistentID(name, createIfMissing);

  lua_pushinteger(L, result.first);
  lua_pushboolean(L, result.second);
  return 2;
}

static int l_sc_get(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *key = luaL_checkstring(L, 2);
  float def = static_cast<float>(luaL_optnumber(L, 3, 0.0));

  float val = mgr->getPersistentValue(key, def);
  lua_pushnumber(L, val);
  return 1;
}

static int l_sc_set(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *key = luaL_checkstring(L, 2);
  float val = static_cast<float>(luaL_checknumber(L, 3));

  mgr->setPersistentValue(key, val);
  return 0;
}

static int l_sc_nextRingID(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *key = luaL_checkstring(L, 2);
  float minVal = static_cast<float>(luaL_checknumber(L, 3));
  float maxVal = static_cast<float>(luaL_checknumber(L, 4));

  float val = mgr->nextRingID(key, minVal, maxVal);
  lua_pushnumber(L, val);
  return 1;
}

static int l_sc_allocBuffer(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int nodeID = luaL_checkinteger(L, 2);

  int bufID = mgr->allocBuffer(nodeID);
  lua_pushinteger(L, bufID);
  return 1;
}

/**
 * @brief Pool buffer for a (node, synth arg name) pair, claimed on first use.
 * usage: buf_id, is_new = sc:poolBufferFor(node_id, "ampTimeBuf")
 * Returns buf_id = -1 if the pool is exhausted or /envBufMap has not arrived.
 */
static int l_sc_poolBufferFor(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int nodeID = luaL_checkinteger(L, 2);
  const char *argName = luaL_checkstring(L, 3);

  auto result = mgr->poolBufferFor(nodeID, argName);
  lua_pushinteger(L, result.first);
  lua_pushboolean(L, result.second);
  return 2;
}

/**
 * @brief Set the pool slot count. usage: sc:configurePool(512)
 * Must match makeEnvBufPool's size on the sclang side.
 */
static int l_sc_configurePool(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int size = luaL_checkinteger(L, 2);
  mgr->configurePool(size);
  return 0;
}

/**
 * @brief Number of pool slots currently claimed. usage: n = sc:poolSlotsInUse()
 */
static int l_sc_poolSlotsInUse(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  lua_pushinteger(L, mgr->poolSlotsInUse());
  return 1;
}

/**
 * @brief Chain bus for a (node, link name) pair, claimed on first use.
 * usage: bus, is_new = sc:poolChainBusFor(group_id, "link1")
 *
 * The owning node is normally the chain's GROUP: the bus belongs to the chain,
 * and freeing the group hands it back through /n_end like any other node's
 * resources. Returns bus = -1 if the pool is exhausted or the boot script has
 * not sent /sc/chainBusPool yet.
 */
static int l_sc_poolChainBusFor(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int nodeID = luaL_checkinteger(L, 2);
  const char *argName = luaL_checkstring(L, 3);

  auto result = mgr->poolChainBusFor(nodeID, argName);
  lua_pushinteger(L, result.first);
  lua_pushboolean(L, result.second);
  return 2;
}

/**
 * @brief Channels per chain-bus slot. usage: w = sc:chainBusWidth()
 * 0 means the boot script has not been heard from. lib/sc.lua reports the
 * width when a chain cannot be built, since a stage's \link `chans:` has to
 * match it.
 */
static int l_sc_chainBusWidth(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  lua_pushinteger(L, mgr->chainBusWidth());
  return 1;
}

/**
 * @brief Number of chain buses currently claimed. usage: n = sc:chainBusesInUse()
 */
static int l_sc_chainBusesInUse(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  lua_pushinteger(L, mgr->chainBusesInUse());
  return 1;
}

/**
 * @brief Node ID of the group dynamic voices belong in. usage: g = sc:voiceGroup()
 * lib/sc.lua uses this as the default `group_id` so the Lua side and the group
 * the app clears at startup cannot drift apart.
 */
static int l_sc_voiceGroup(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  lua_pushinteger(L, mgr->voiceGroup());
  return 1;
}

/**
 * @brief Node ID of a named group ("fx", "source", "decode", ...) declared in
 * the boot script's ~groups. usage: id = sc:groupID("fx")
 * Returns -1 if the boot script has not sent that name (not booted yet, or a
 * typo) -- lib/sc.lua is the place that warns about it.
 */
static int l_sc_groupID(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *name = luaL_checkstring(L, 2);
  lua_pushinteger(L, mgr->groupID(name));
  return 1;
}

/**
 * @brief Release everything a node holds, as if /n_end had arrived for it.
 * usage: sc:releaseNode(node_id)
 *
 * For nodes that will never exist server-side, so no /n_end is ever coming:
 * a spawn abandoned because its buffers could not be resolved has already
 * claimed pool slots and an ID, and a persistent spawn is not Janitor-tracked,
 * so without this both leak for the lifetime of the process.
 */
static int l_sc_releaseNode(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int nodeID = luaL_checkinteger(L, 2);
  mgr->onNodeEnd(nodeID);
  return 0;
}

static int l_sc_clearAllNodes(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  mgr->clearAllNodes();
  return 0;
}

static int l_sc_clearPersistentID(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *name = luaL_checkstring(L, 2);
  mgr->clearPersistentID(name);
  return 0;
}

static int l_sc_getSampleBufferIdByName(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  const char *name = luaL_checkstring(L, 2);
  int bufId = mgr->getSampleBufferIdByName(name);
  lua_pushinteger(L, bufId);
  return 1;
}

static int l_sc_getSampleBufferIdByIndex(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int index = luaL_checkinteger(L, 2);
  int bufId = mgr->getSampleBufferIdByIndex(index);
  lua_pushinteger(L, bufId);
  return 1;
}

static int l_sc_getSampleBufferCount(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int count = mgr->getSampleBufferCount();
  lua_pushinteger(L, count);
  return 1;
}

static int l_sc_getEnvBufId(lua_State *L)
{
  SuperColliderManager *mgr = check_sc_manager(L);
  int index = luaL_checkinteger(L, 2);
  int bufId = mgr->getEnvBufId(index);
  lua_pushinteger(L, bufId);
  return 1;
}

static const struct luaL_Reg sc_methods[] = {
    {"verify", l_sc_verify},
    {"nextID", l_sc_nextID},
    {"timestamp", l_sc_timestamp},
    {"immediate", l_sc_immediate},
    {"register", l_sc_register},
    {"persistentID", l_sc_persistent},
    {"clearPersistentID", l_sc_clearPersistentID},
    {"get", l_sc_get},
    {"set", l_sc_set},
    {"nextRingID", l_sc_nextRingID},
    {"allocBuffer", l_sc_allocBuffer},
    {"poolBufferFor", l_sc_poolBufferFor},
    {"configurePool", l_sc_configurePool},
    {"poolSlotsInUse", l_sc_poolSlotsInUse},
    {"poolChainBusFor", l_sc_poolChainBusFor},
    {"chainBusWidth", l_sc_chainBusWidth},
    {"chainBusesInUse", l_sc_chainBusesInUse},
    {"voiceGroup", l_sc_voiceGroup},
    {"groupID", l_sc_groupID},
    {"releaseNode", l_sc_releaseNode},
    {"clearAllNodes", l_sc_clearAllNodes},
    {"getSampleBufferIdByName", l_sc_getSampleBufferIdByName},
    {"getSampleBufferIdByIndex", l_sc_getSampleBufferIdByIndex},
    {"getSampleBufferCount", l_sc_getSampleBufferCount},
    {"getEnvBufId", l_sc_getEnvBufId},
    {NULL, NULL}};

void SuperColliderManager_FFI::init(lua_State *L)
{
  luaL_newmetatable(L, "cvgl.SuperColliderManager");
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  luaL_setfuncs(L, sc_methods, 0);
  lua_pop(L, 1);
}
