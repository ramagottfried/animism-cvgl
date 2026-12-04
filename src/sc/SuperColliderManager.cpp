#include "SuperColliderManager.hpp"
#include "cvglUDPServer.hpp"
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <unordered_set>

namespace
{
// An ID younger than this may have an /s_new still in flight, so the sweep never counts or
// reclaims it.
constexpr std::chrono::seconds kSweepMinAge{2};
// Minimum spacing of the /status poll that gates the sweep.
constexpr int64_t kStatusPollIntervalNs = 2000000000LL;
// The node tree is requested only when the server reports at most this many nodes (see the
// note above onQueryTreeReply).
constexpr int kMaxServerNodesForTree = 200;

int oscAsInt(const OSCAtom &a)
{
  char t = a.typetag();
  if (t == 'i' || t == 'h')
    return a.getInt();
  if (t == 'f' || t == 'd')
    return (int)a.getFloat();
  return 0;
}
} // namespace

SuperColliderManager::SuperColliderManager()
{
  // Allocate map for ids [m_minId, m_maxId] -> size is (max - min) + 1
  // Shifting to m_minId to avoid collision with static IDs (2000-3xxx)
  idAllocationMap.resize((m_maxId - m_minId) + 1, false);
  m_idType.resize(idAllocationMap.size());
  m_idAllocTime.resize(idAllocationMap.size());

  currentId = m_minId;
  m_startupPendingNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count());

  // Allocate map for buffers [512, 1023] -> size is 512
  // We use this range to avoid conflicts with default SC buffers (1024 total)
  // while checking if we can use the upper half.
  bufferAllocationMap.resize((m_maxBufferId - m_minBufferId) + 1, false);
  currentBufferId = m_minBufferId;

  // Owned envelope-buffer pool. Slot count must match makeEnvBufPool's `size`
  // on the sclang side; configurePool() adjusts it at runtime.
  m_poolSlotOwner.assign(m_poolSize, -1);
  m_currentPoolSlot = 0;
}

void SuperColliderManager::init()
{
  if (!m_udp)
    return;

  // These two go to DIFFERENT processes: /getBuffers to the "sclang" destination (no-op if none
  // is configured), /notify to scsynth.
  //
  // /notify must also be sent FROM THE LISTENER SOCKET: scsynth registers the
  // source address of the request and sends notifications back to it, and the
  // listener socket is the only one we read.
  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  bundle.addMessage("/getBuffers", 1);
  m_udp->sendBundleFromListenerToDestination("sclang", bundle);

  // Registration is left to reset(), which the host calls immediately after
  // this and which must register anyway (it is also the /sc/reset path, where
  // a rebooted server has forgotten us). Registering here too just draws an
  // "already registered" reply from scsynth for the second one.
}

void SuperColliderManager::registerForNotifications(bool reg)
{
  if (!m_udp)
    return;

  if (m_sc_port <= 0)
  {
    std::cerr
        << "\033[1;33m[SuperColliderManager] No scsynth address configured; skipping /notify. "
           "Node IDs will never be reclaimed.\033[0m"
        << std::endl;
    return;
  }

  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  bundle.addMessage("/notify", reg ? 1 : 0);
  m_udp->sendBundleFromListenerTo(bundle, m_sc_ip, m_sc_port);
}

void SuperColliderManager::reset()
{
  // Cleanup local state first
  clearAllNodes();

  if (!m_udp || m_sc_port <= 0)
    return;

  // Both of these are for scsynth, not for the general destination. Sent from
  // the listener socket so scsynth knows where to send replies.
  //
  // /g_freeAll: frees every node in the group, sub-groups included, and keeps
  // the group itself (tests/sc/test_group_clear.scd). Everything under a
  // clearable group is the app's own -- its voices and its chains' groups --
  // so all of it goes. /g_deepFree, used before, freed synths but left each
  // chain's group standing empty, one per chain alive at every clear. A boot
  // script must not nest its own groups under a clearable group: this clear
  // would delete them (docs/sc-routing-plan.md, "decided against").
  //
  // Clearing the spawnable groups and not group 1 is the whole point. Group 1
  // also holds the boot script's persistent synths, so the old "/g_freeAll 1"
  // deleted the fx chain on every app launch and left the server running but
  // silent. See tests/sc/test_group_topology.scd.
  //
  // Note MapOSC is an unordered_map, so messages within one bundle have no
  // guaranteed order. Nothing here depends on it; anything that does has to be
  // sent separately or go through the ordered /sc/NNNNN/ prefix path.
  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  bundle.addMessage("/notify", 1);
  for (int groupID : m_clearGroupIDs)
    bundle.addMessage("/g_freeAll", groupID);
  m_udp->sendBundleFromListenerTo(bundle, m_sc_ip, m_sc_port);
}

void SuperColliderManager::freeVoiceGroup()
{
  if (!m_udp || m_sc_port <= 0)
    return;

  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  for (int groupID : m_clearGroupIDs)
    bundle.addMessage("/g_freeAll", groupID);
  m_udp->sendBundleFromListenerTo(bundle, m_sc_ip, m_sc_port);
}

void SuperColliderManager::reportSCFailure(const std::string &cmd, const std::string &why)
{
  if (cmd.empty())
    return;

  // A missing voice group fails EVERY spawn, so this arrives at whatever rate
  // the cue is spawning at. Throttle per distinct failure so a persistent
  // condition stays visible without burying the rest of the log.
  const std::string key = cmd + " " + why;
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = m_lastFailureReport.find(key);
    if (it != m_lastFailureReport.end() && now - it->second < std::chrono::seconds(5))
      return;
    m_lastFailureReport[key] = now;
  }

  std::cerr << "\033[1;31m[SuperColliderManager] scsynth rejected " << cmd;
  if (!why.empty())
    std::cerr << ": " << why;
  std::cerr << "\033[0m";

  // Name the likely cause rather than leaving it as a bare server error. The
  // group is created by the boot script and cleared (never created) by us, so
  // if it is gone something removed it after boot.
  if (why.find("Group") != std::string::npos &&
      why.find(std::to_string(m_voiceGroupID)) != std::string::npos)
  {
    std::cerr << "\n\033[1;31m    The voice group is gone, so every spawn is failing. It is "
                 "created by the SC boot script -- a hand-run m.freeAll removes it. Re-run "
                 "~bootServer.() to rebuild.\033[0m";
  }
  std::cerr << std::endl;
}

int SuperColliderManager::getNextId(const std::string &type)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  int probe = currentId;
  int attempts = 0;
  const int maxAttempts = static_cast<int>(idAllocationMap.size());

  // Simple rollover search
  while (idAllocationMap[probe - m_minId])
  {
    probe++;
    if (probe > m_maxId)
      probe = m_minId;

    attempts++;
    if (attempts >= maxAttempts)
    {
      // Every ID is taken: refuse rather than hand out one that is in use.
      ++m_idsRefused;
      if (!m_idPoolFullReported)
      {
        std::cerr << "\033[1;31m[SuperColliderManager] Node ID pool full (" << maxAttempts
                  << " IDs, " << m_minId << "-" << m_maxId
                  << "): refusing new nodes. IDs lost to a dropped /n_end come back once the "
                     "server is down to <= "
                  << kMaxServerNodesForTree << " nodes.\033[0m" << std::endl;
        m_idPoolFullReported = true;
      }
      return -1;
    }
  }

  currentId = probe;
  idAllocationMap[currentId - m_minId] = true;
  m_idType[currentId - m_minId] = type;
  m_idAllocTime[currentId - m_minId] = std::chrono::steady_clock::now();
  int allocatedId = currentId;

  if (m_idsRefused > 0)
  {
    std::cerr << "\033[1;33m[SuperColliderManager] Node ID pool has room again; " << m_idsRefused
              << " node(s) were refused while it was full.\033[0m" << std::endl;
  }
  m_idsRefused = 0;
  m_idPoolFullReported = false;

  // Advance for next call
  currentId++;
  if (currentId > m_maxId)
    currentId = m_minId;

  return allocatedId;
}

std::pair<int, bool> SuperColliderManager::getPersistentID(const std::string &key,
                                                           bool createIfMissing)
{
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = persistentNodes.find(key);
    if (it != persistentNodes.end())
    {
      return {it->second, false};
    }
  }

  if (!createIfMissing)
  {
    return {-1, false};
  }

  // Create new using normal allocator (which acquires the lock internally)
  int id = getNextId(key);
  if (id < 0)
    return {-1, false};

  std::lock_guard<std::mutex> lock(managerMutex);
  // Double-check in case another thread inserted it while we were unlocked
  auto it = persistentNodes.find(key);
  if (it != persistentNodes.end())
  {
    return {it->second, false};
  }

  persistentNodes[key] = id;
  return {id, true};
}

void SuperColliderManager::clearPersistentID(const std::string &key)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  auto it = persistentNodes.find(key);
  if (it != persistentNodes.end())
  {
    int id = it->second;
    persistentNodes.erase(it);

    // std::cout << "[SuperColliderManager] Cleared persistent ID for " << key << " (" << id << ")"
    // << std::endl;
  }
}

float SuperColliderManager::getPersistentValue(const std::string &key, float defaultValue)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  auto it = persistentValues.find(key);
  if (it != persistentValues.end())
  {
    return it->second;
  }
  return defaultValue;
}

void SuperColliderManager::setPersistentValue(const std::string &key, float value)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  persistentValues[key] = value;
}

float SuperColliderManager::nextRingID(const std::string &key, float minVal, float maxVal)
{
  float current = getPersistentValue(key, minVal);

  // Update for next time
  float next = current + 1.0f;
  if (next >= maxVal)
  {
    next = minVal;
  }
  setPersistentValue(key, next);

  return current;
}

void SuperColliderManager::onNodeEnd(int id)
{
  std::lock_guard<std::mutex> lock(managerMutex);

  // Pool slots are released for ANY node id, including the static ones defined
  // outside the allocator's range (the boot script's ~nodes: convBFormat 2000,
  // delay1 2001, ...). Those are legitimate targets for set with a
  // table-valued arg, and the range guard below would otherwise leak their slots
  // forever.
  releasePoolSlotsLocked(id);

  // Same reasoning, and the same unconditional placement: a chain's buses are
  // owned by the chain's GROUP, and a group freed by a stage's doneAction 14
  // gets its own /n_end like any other node. Nothing here is group-aware --
  // it does not need to be, because the group is just another node ID.
  releaseChainBusesLocked(id);

  if (id < m_minId || id > m_maxId)
    return;

  // 1. Check if this was a persistent node (reverse lookup)
  for (auto it = persistentNodes.begin(); it != persistentNodes.end();)
  {
    if (it->second == id)
    {
      it = persistentNodes.erase(it);
      break;
    }
    else
    {
      ++it;
    }
  }

  // 3. Mark as free in allocation map
  idAllocationMap[id - m_minId] = false;
  m_idType[id - m_minId].clear();

  // 4. Free any owned resources (Buffers)
  auto resIt = nodeResources.find(id);
  if (resIt != nodeResources.end())
  {
    for (int bufId : resIt->second)
    {
      if (bufId >= m_minBufferId && bufId <= m_maxBufferId)
      {
        bufferAllocationMap[bufId - m_minBufferId] = false;
        // std::cout << "Auto-freed linked buffer: " << bufId << " for node " << id << std::endl;
      }
    }
    nodeResources.erase(resIt);
  }
}

bool SuperColliderManager::stripSCInternalMessages(MapOSC &bundle) const
{
  // Deliberately NOT stripped: /tr (SendReply triggers) is show data a cue may
  // legitimately want, as is anything the user routes back from sclang.
  static const char *kInternal[] = {
      "/n_go",
      "/n_end",
      "/n_off",
      "/n_on",
      "/n_move",
      "/n_info",
      "/g_queryTree.reply",
      "/status.reply",
      "/done",
      "/fail",
      "/envBufMap",
      "/sampleMap",
      "/sc/reset",
      "/sc/groups",
      "/sc/chainBusPool",
  };

  for (const char *addr : kInternal)
    bundle.removeMessage(addr);

  return !bundle.getMap().empty();
}

void SuperColliderManager::tick()
{
  // IDs are reclaimed only by a real /n_end (processInputBundle -> onNodeEnd).
  // There is deliberately no timeout: a node's lifetime is not known when it is
  // spawned, and reclaiming a live node's ID hands it to the next spawn.
  requestBufferMapIfUnmapped();
  pollStatusForSweep();
  sendQueryTreeIfWanted();
}

bool SuperColliderManager::takeCueReloadAfterReset()
{
  int64_t pending = m_resetPendingNs.load();
  if (pending == 0)
    return false;

  bool ready;
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    ready = !envBufIdMap.empty();
  }
  if (!ready)
  {
    const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    ready = (nowNs - pending) > 2000000000LL;
  }
  return ready && m_resetPendingNs.compare_exchange_strong(pending, 0);
}

bool SuperColliderManager::readyForFirstCueInit()
{
  int64_t pending = m_startupPendingNs.load();
  if (pending == 0)
    return true;

  // no server or no sclang configured: nothing will answer /getBuffers, nothing to wait for
  bool ready = m_sc_port <= 0 || (m_udp && !m_udp->hasDestination("sclang"));
  if (!ready)
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    ready = !envBufIdMap.empty();
  }
  if (!ready)
  {
    const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    ready = (nowNs - pending) > 2000000000LL;
    if (ready)
      std::cout << "[SuperColliderManager] No answer to /getBuffers after 2 s; starting the "
                   "cue without the server (its boot will re-enter the cue)."
                << std::endl;
  }
  if (ready)
    m_startupPendingNs.store(0);
  return ready;
}

// scsynth queues node notifications in a 1024-entry FIFO drained once per audio callback and
// drops overflow silently, so a burst of ended nodes loses /n_end and leaks IDs. The sweep
// needs the server's node tree, which is only safe to ask for when the server is small (see
// the note above onQueryTreeReply); /status says how small without building one.
void SuperColliderManager::pollStatusForSweep()
{
  if (!m_udp || m_sc_port <= 0)
    return;

  const auto now = std::chrono::steady_clock::now();
  const int64_t nowNs =
      std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
  int64_t last = m_lastStatusCheckNs.load(std::memory_order_relaxed);
  if (last != 0 && (nowNs - last) < kStatusPollIntervalNs)
    return;
  if (!m_lastStatusCheckNs.compare_exchange_strong(last, nowNs, std::memory_order_relaxed))
    return;

  bool anyOld = false;
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    for (size_t k = 0; k < idAllocationMap.size(); k++)
    {
      if (idAllocationMap[k] && now - m_idAllocTime[k] > kSweepMinAge)
      {
        anyOld = true;
        break;
      }
    }
  }
  if (!anyOld)
    return;

  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  bundle.addMessage("/status");
  m_lastStatusSendNs.store(nowNs, std::memory_order_relaxed);
  m_udp->sendBundleFromListenerTo(bundle, m_sc_ip, m_sc_port);
}

void SuperColliderManager::sendQueryTreeIfWanted()
{
  if (!m_queryTreeWanted.load(std::memory_order_acquire))
    return;

  // The tree can grow between /status and the query (a chord spawns thousands of nodes). IDs
  // this app allocated since the /status went out bound the growth from our own spawns.
  const int nodes = m_statusNodes.load(std::memory_order_relaxed);
  const auto sentAt = std::chrono::steady_clock::time_point(
      std::chrono::nanoseconds(m_lastStatusSendNs.load(std::memory_order_relaxed)));
  int allocatedSince = 0;
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    for (size_t k = 0; k < idAllocationMap.size(); k++)
    {
      if (idAllocationMap[k] && m_idAllocTime[k] >= sentAt)
        allocatedSince++;
    }
  }
  if (nodes + allocatedSince > kMaxServerNodesForTree)
  {
    m_queryTreeWanted.store(false);
    return;
  }

  if (!m_udp || m_sc_port <= 0)
    return;
  if (!m_queryTreeWanted.exchange(false))
    return;

  m_lastSweepSendNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count(),
                          std::memory_order_relaxed);

  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  bundle.addMessage("/g_queryTree", 0, 0);
  m_udp->sendBundleFromListenerTo(bundle, m_sc_ip, m_sc_port);
}

void SuperColliderManager::markStatusSentForTest()
{
  m_lastStatusSendNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count(),
                           std::memory_order_relaxed);
}

void SuperColliderManager::backdateIdsForTest(std::chrono::steady_clock::duration by)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  for (auto &t : m_idAllocTime)
    t -= by;
}

void SuperColliderManager::requestBufferMapIfUnmapped()
{
  if (!m_udp)
    return;

  {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (!envBufIdMap.empty())
      return; // already have it
  }

  const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
  const int64_t intervalNs = 2000000000LL; // ask every 2s until answered

  int64_t last = m_lastBufferMapRequestNs.load(std::memory_order_relaxed);
  if (last != 0 && (nowNs - last) < intervalNs)
    return;

  if (!m_lastBufferMapRequestNs.compare_exchange_strong(last, nowNs, std::memory_order_relaxed))
    return;

  MapOSC bundle;
  bundle.setTimetag(OSC_TIME_IMMEDIATE);
  bundle.addMessage("/getBuffers", 1);
  m_udp->sendBundleFromListenerToDestination("sclang", bundle);
}

void SuperColliderManager::configurePool(int size)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  if (size <= 0)
    return;

  m_poolSize = size;
  m_poolSlotOwner.assign(size, -1);
  m_poolSlotByNodeArg.clear();
  m_poolArgsByNode.clear();
  m_currentPoolSlot = 0;
  m_poolMappingReported = false;
  m_warnedPoolPartial = false;
}

int SuperColliderManager::poolSlotsInUse() const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  return static_cast<int>(m_poolSlotByNodeArg.size());
}

void SuperColliderManager::configureChainBusPool(int base, int channels)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  if (base < 0 || channels < 1)
  {
    std::cerr << "\033[1;31m[SuperColliderManager] /sc/chainBusPool: base " << base
              << ", channels " << channels << " is not a pool -- ignoring.\033[0m" << std::endl;
    return;
  }

  // The boot script re-sends /sc/chainBusPool in answer to /getBuffers, which can
  // arrive after a chain has already claimed buses. Identical geometry changes
  // nothing, so keep the claims; reset() owns clearing them.
  if (base == m_chainBusBase && channels == m_chainBusChannels &&
      static_cast<int>(m_chainBusUsed.size()) == channels)
    return;

  m_chainBusBase = base;
  m_chainBusChannels = channels;
  m_chainBusUsed.assign(channels, 0);
  m_chainBusClaims.clear();
  m_chainBusArgsByNode.clear();
  m_warnedChainPoolUnconfigured = false;

  std::cout << "[SuperColliderManager] /sc/chainBusPool: " << channels << " ch from bus " << base
            << " (through " << (base + channels - 1) << ")" << std::endl;
}

SuperColliderManager::ChainBusPoolState SuperColliderManager::chainBusPool() const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  ChainBusPoolState state{m_chainBusChannels, 0, 0};
  int run = 0;
  for (uint8_t used : m_chainBusUsed)
  {
    if (used)
    {
      ++state.inUse;
      run = 0;
    }
    else
    {
      ++run;
      state.largestFree = std::max(state.largestFree, run);
    }
  }
  return state;
}

std::pair<int, bool> SuperColliderManager::poolChainBusFor(int nodeID, const std::string &argName,
                                                           int width)
{
  std::lock_guard<std::mutex> lock(managerMutex);

  if (width < 1)
  {
    std::cerr << "\033[1;31m[SuperColliderManager] Chain bus '" << argName << "' (node " << nodeID
              << "): width " << width << " is not a width.\033[0m" << std::endl;
    return {-1, false};
  }

  // Already claimed by this (node, link): hand back the same bus, so a chain
  // that is re-pointed mid-flight keeps the plumbing it already has.
  auto existing = m_chainBusClaims.find({nodeID, argName});
  if (existing != m_chainBusClaims.end())
  {
    if (existing->second.width != width)
    {
      std::cerr << "\033[1;31m[SuperColliderManager] Chain bus '" << argName << "' (node "
                << nodeID << ") is already claimed at width " << existing->second.width
                << ", asked again at width " << width << ".\033[0m" << std::endl;
      return {-1, false};
    }
    return {m_chainBusBase + existing->second.start, false};
  }

  // The normal state between app launch and server boot, and it self-corrects
  // the same way the envelope pool does: the boot script sends the two
  // numbers with /sc/reset, and re-sends them in its /getBuffers responder, so
  // an app that started SECOND gets them on the next request rather than never.
  if (m_chainBusBase < 0 || m_chainBusUsed.empty())
  {
    if (!m_warnedChainPoolUnconfigured)
    {
      m_warnedChainPoolUnconfigured = true;
      std::cerr << "\033[1;33m[SuperColliderManager] Chain bus pool not configured -- chains are "
                   "being skipped. It arrives with /sc/reset at server boot, and again in answer "
                   "to /getBuffers. If this never clears, check that the boot script sets "
                   "~chainBusPool from packChainBusPool, and that osc.destinations.sclang.port matches sclang's "
                   "NetAddr.langPort.\033[0m"
                << std::endl;
    }
    return {-1, false};
  }

  // First fit: the first run of `width` free channels. A scan of at most
  // numAudioBusChannels bytes per claim is microseconds.
  const int total = static_cast<int>(m_chainBusUsed.size());
  int run = 0;
  int largest = 0;
  int freeCount = 0;
  for (int i = 0; i < total; ++i)
  {
    if (m_chainBusUsed[i])
    {
      run = 0;
      continue;
    }
    ++freeCount;
    ++run;
    largest = std::max(largest, run);
    if (run == width)
    {
      int start = i - width + 1;
      std::fill(m_chainBusUsed.begin() + start, m_chainBusUsed.begin() + start + width, 1);
      m_chainBusClaims[{nodeID, argName}] = {start, width};
      m_chainBusArgsByNode[nodeID].push_back(argName);
      return {m_chainBusBase + start, true};
    }
  }

  std::cerr << "\033[1;31m[SuperColliderManager] Chain bus pool exhausted for '" << argName
            << "' (node " << nodeID << ") needing " << width << " ch: " << freeCount << " of "
            << total << " free, largest free run " << largest
            << ". Raise serverOptions.numAudioBusChannels in the boot script, or free chains."
            << "\033[0m" << std::endl;
  return {-1, false};
}

void SuperColliderManager::releaseChainBusesLocked(int id)
{
  auto it = m_chainBusArgsByNode.find(id);
  if (it == m_chainBusArgsByNode.end())
    return;

  for (const auto &argName : it->second)
  {
    auto claimIt = m_chainBusClaims.find({id, argName});
    if (claimIt == m_chainBusClaims.end())
      continue;

    const ChainBusClaim &claim = claimIt->second;
    int end = std::min(claim.start + claim.width, static_cast<int>(m_chainBusUsed.size()));
    if (claim.start >= 0 && claim.start < end)
      std::fill(m_chainBusUsed.begin() + claim.start, m_chainBusUsed.begin() + end, 0);

    m_chainBusClaims.erase(claimIt);
  }
  m_chainBusArgsByNode.erase(it);
}

void SuperColliderManager::releasePoolSlotsLocked(int id)
{
  auto it = m_poolArgsByNode.find(id);
  if (it == m_poolArgsByNode.end())
    return;

  for (const auto &argName : it->second)
  {
    auto slotIt = m_poolSlotByNodeArg.find({id, argName});
    if (slotIt == m_poolSlotByNodeArg.end())
      continue;

    int slot = slotIt->second;
    if (slot >= 0 && slot < static_cast<int>(m_poolSlotOwner.size()))
      m_poolSlotOwner[slot] = -1;

    m_poolSlotByNodeArg.erase(slotIt);
  }
  m_poolArgsByNode.erase(it);
}

std::pair<int, bool> SuperColliderManager::poolBufferFor(int nodeID, const std::string &argName)
{
  std::lock_guard<std::mutex> lock(managerMutex);

  if (m_poolSlotOwner.empty())
    m_poolSlotOwner.assign(m_poolSize, -1);

  // Already claimed by this (node, arg): hand back the same slot so the caller
  // rewrites it in place rather than consuming another one.
  auto existing = m_poolSlotByNodeArg.find({nodeID, argName});
  if (existing != m_poolSlotByNodeArg.end())
  {
    auto mapped = envBufIdMap.find(existing->second);
    if (mapped == envBufIdMap.end())
      return {-1, false};
    return {mapped->second, false};
  }

  // Nothing usable until scsynth has reported the slot -> bufnum mapping. This
  // is the normal state between app launch and server boot, so warn once and
  // stay quiet, and do not disturb the ring pointer while failing.
  if (envBufIdMap.empty())
  {
    m_droppedBufferArgs++;
    if (!m_warnedPoolUnmapped)
    {
      m_warnedPoolUnmapped = true;
      std::cerr << "\033[1;33m[SuperColliderManager] Envelope buffer pool not mapped yet -- "
                   "spawns that need buffers are being skipped. Re-requesting /getBuffers from "
                   "sclang every "
                   "2s; if this never clears, check that osc.destinations.sclang.port matches sclang's "
                   "NetAddr.langPort.\033[0m"
                << std::endl;
    }
    return {-1, false};
  }

  // Claim a slot that is both free and actually mapped to a bufnum. A slot with
  // no mapping means the pool is configured larger than makeEnvBufPool created,
  // so skip rather than fail -- but only advance the ring on a real claim.
  const int poolSize = static_cast<int>(m_poolSlotOwner.size());
  int slot = -1;
  int scanned = m_currentPoolSlot;
  for (int attempts = 0; attempts < poolSize; ++attempts)
  {
    int candidate = scanned;
    scanned = (scanned + 1) % poolSize;

    if (m_poolSlotOwner[candidate] == -1 && envBufIdMap.count(candidate) > 0)
    {
      slot = candidate;
      break;
    }
  }

  if (slot < 0)
  {
    std::cerr << "\033[1;31m[SuperColliderManager] Buffer Pool exhausted for '" << argName
              << "' (node " << nodeID << "): " << poolSize << " slots, "
              << m_poolSlotByNodeArg.size() << " held by live nodes, " << envBufIdMap.size()
              << " mapped. Raise the pool size in makeEnvBufPool / configure_pool / numBuffers, "
                 "or reduce polyphony.\033[0m"
              << std::endl;
    return {-1, false};
  }

  m_currentPoolSlot = scanned;

  // A short map means some of the /envBufMap burst was lost. The pool still
  // works, just smaller -- but silently smaller is how a capacity limit turns
  // into a mystery later, so say it once.
  if (!m_warnedPoolPartial && static_cast<int>(envBufIdMap.size()) < m_poolSize)
  {
    m_warnedPoolPartial = true;
    std::cerr << "\033[1;33m[SuperColliderManager] Envelope buffer pool only partially mapped: "
              << envBufIdMap.size() << " of " << m_poolSize
              << " slots. Some /envBufMap messages were lost in the boot burst; the pool is "
                 "usable but smaller than configured. Re-send /getBuffers to repair.\033[0m"
              << std::endl;
  }

  auto mapped = envBufIdMap.find(slot);
  m_poolSlotOwner[slot] = nodeID;
  m_poolSlotByNodeArg[{nodeID, argName}] = slot;
  m_poolArgsByNode[nodeID].push_back(argName);

  return {mapped->second, true};
}

int SuperColliderManager::allocBuffer(int ownerNodeID)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  int attempts = 0;
  int maxAttempts = bufferAllocationMap.size();

  // Simple rollover search
  while (bufferAllocationMap[currentBufferId - m_minBufferId])
  {
    currentBufferId++;
    if (currentBufferId > m_maxBufferId)
      currentBufferId = m_minBufferId;

    attempts++;
    if (attempts >= maxAttempts)
    {
      std::cerr << "[SuperColliderManager] FATAL: Buffer Pool 100% Full!" << std::endl;
      return -1; // Error
    }
  }

  // Found free spot
  bufferAllocationMap[currentBufferId - m_minBufferId] = true;
  int allocatedBufId = currentBufferId;

  // Link to owner
  nodeResources[ownerNodeID].push_back(allocatedBufId);

  // Advance
  currentBufferId++;
  if (currentBufferId > m_maxBufferId)
    currentBufferId = m_minBufferId;

  return allocatedBufId;
}

void SuperColliderManager::processInputBundle(const MapOSC &bundle)
{
  using Handler = void (SuperColliderManager::*)(const OSCAtomVector &);
  static constexpr std::pair<const char *, Handler> handlers[] = {
      {"/sc/reset", &SuperColliderManager::onServerReset},
      {"/sc/groups", &SuperColliderManager::onGroupList},
      {"/sc/chainBusPool", &SuperColliderManager::onChainBusPool},
      {"/n_end", &SuperColliderManager::onNodeEndMessage},
      {"/g_queryTree.reply", &SuperColliderManager::onQueryTreeReply},
      {"/status.reply", &SuperColliderManager::onStatusReply},
      {"/fail", &SuperColliderManager::onServerFail},
      {"/sampleMap", &SuperColliderManager::onSampleMap},
      {"/envBufMap", &SuperColliderManager::onEnvBufMap},
  };

  const auto &messages = bundle.getMap();
  for (const auto &[address, handler] : handlers)
  {
    auto it = messages.find(address);
    if (it != messages.end())
      (this->*handler)(it->second);
  }
}

  // Handle SC server reset notification
void SuperColliderManager::onServerReset(const OSCAtomVector &args)
{
  // The boot script sends its sclang port, then every group the app may
  // empty. Taking the list from here rather than from config.json is the
  // point: the boot script ASSIGNS those IDs, so a number mirrored on this
  // side is a number that must match and will therefore eventually not.
  // config.json's osc.voice_group survives only as what we start with, and
  // gets corrected the moment the server says otherwise -- the same shape as
  // /getBuffers re-sending when the app started second.
  std::vector<int> groups;
  for (size_t i = 1; i < args.size(); ++i)
  {
    if (args[i].typetag() == 'i')
      groups.push_back(args[i].getInt());
  }
  if (!groups.empty())
  {
    setClearGroups(groups);
    std::cout << "[SuperColliderManager] /sc/reset: clearable group(s)";
    for (int g : groups)
      std::cout << " " << g;
    std::cout << " (from the boot script)" << std::endl;
  }
  reset();
  // The clear just freed every voice the running cue made; the runner
  // re-enters the cue once the pools are back (takeCueReloadAfterReset).
  m_resetPendingNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count());
}

  // Every named group from the boot script's ~groups, as (name, id) pairs --
  // separate from /sc/reset's clearable-groups list because most of these
  // (fx, decode, master) hold persistent nodes reset() must never empty.
  // lib/sc.lua resolves spawn/order's `group` param through this map via
  // sc:groupID(name).
void SuperColliderManager::onGroupList(const OSCAtomVector &args)
{
  std::unordered_map<std::string, int> groups;
  for (size_t i = 0; i + 1 < args.size(); i += 2)
  {
    if (args[i].typetag() == 's' && args[i + 1].typetag() == 'i')
      groups[args[i].get<std::string>()] = args[i + 1].getInt();
  }
  if (!groups.empty())
  {
    setGroupIDs(groups);
    std::cout << "[SuperColliderManager] /sc/groups: " << groups.size()
              << " named group(s) from the boot script" << std::endl;
  }
}

  // The three numbers the chain-bus allocator is: base, width, count. Derived
  // by the boot script (above everything ~sends claimed) rather than mirrored
  // in config.json, for the same reason /sc/reset carries the group list --
  // a number restated on this side is a number that must match and eventually
  // will not.
void SuperColliderManager::onChainBusPool(const OSCAtomVector &args)
{
  if (args.size() == 2 && args[0].typetag() == 'i' && args[1].typetag() == 'i')
  {
    configureChainBusPool(args[0].getInt(), args[1].getInt());
  }
  else
  {
    std::cerr << "[SuperColliderManager] /sc/chainBusPool: expected 2 integers (base, channels), "
                 "got "
              << args.size() << " argument(s) -- ignoring." << std::endl;
  }
}

  // Inspect input for SuperCollider notifications
void SuperColliderManager::onNodeEndMessage(const OSCAtomVector &args)
{
  if (args.size() > 0)
  {
    int nodeID = 0;
    char type = args[0].typetag();

    if (type == 'i' || type == 'h')
      nodeID = args[0].getInt();
    else if (type == 'f' || type == 'd')
      nodeID = (int)args[0].getFloat();

    if (nodeID > 0)
    {
      if (!m_reportedNodeEnd)
      {
        m_reportedNodeEnd = true;
        std::cout << "\033[1;32m[SuperColliderManager] Receiving /n_end from scsynth -- node "
                     "reclamation is event-driven.\033[0m"
                  << std::endl;
      }
      // Don't lock here! onNodeEnd handles its own locking.
      onNodeEnd(nodeID);
    }
  }
}

  // /status.reply: 1, numUGens, numSynths, numGroups, numSynthDefs, then floats. Runs on the
  // UDP receive thread, so it only raises m_queryTreeWanted; tick() sends. Requests the tree
  // when the server is small and the app holds more IDs (older than the young rule) than the
  // server has nodes -- the surplus can only be IDs whose /n_end was lost.
void SuperColliderManager::onStatusReply(const OSCAtomVector &args)
{
  auto numeric = [](const OSCAtom &x)
  {
    char t = x.typetag();
    return t == 'i' || t == 'h' || t == 'f' || t == 'd';
  };
  if (args.size() < 4 || !numeric(args[2]) || !numeric(args[3]))
    return;
  const int nodes = oscAsInt(args[2]) + oscAsInt(args[3]);
  if (nodes > kMaxServerNodesForTree)
    return;

  const auto now = std::chrono::steady_clock::now();
  int oldHeld = 0;
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    for (size_t k = 0; k < idAllocationMap.size(); k++)
    {
      if (idAllocationMap[k] && now - m_idAllocTime[k] > kSweepMinAge)
        oldHeld++;
    }
  }
  if (oldHeld > nodes)
  {
    m_statusNodes.store(nodes, std::memory_order_relaxed);
    m_queryTreeWanted.store(true, std::memory_order_release);
  }
}

  // Leak sweep reply: /g_queryTree.reply flag, then depth-first entries of
  // (nodeID, numChildren); numChildren == -1 is a synth followed by its defName.
  // NOTE: scsynth sends the reply as ONE UDP packet, and macOS loopback refuses datagrams over
  // 9216 B (measured, EMSGSIZE). A synth entry is at most 43 B (3 type tags + nodeID + -1 + a
  // defName of <= 31 chars padded to 32; kSCNameLen is 8 int32s, SC_Types.h), so 200 nodes is
  // ~8.6 KB and always fits. scsynth also builds the reply on the AUDIO thread into a 64 KB
  // buffer and throws on overflow (SC_MiscCmds.cpp), whereas /status's counts are read on the
  // NRT thread. That is why the tree is requested only after /status says the server is small.
void SuperColliderManager::onQueryTreeReply(const OSCAtomVector &args)
{
  const auto asInt = oscAsInt;

  // Every group states its child count, so the reply proves its own
  // completeness: entries seen must equal 1 (the root) plus the sum of those
  // counts, with nothing left over. A short or malformed tree would be missing
  // LIVE nodes, and reclaiming those is the very bug this sweep replaced -- so
  // anything that does not add up reclaims nothing.
  std::unordered_set<int> live;
  size_t i = 1;
  long entries = 0, expected = 1;
  bool wellFormed = true;
  while (i + 1 < args.size())
  {
    int id = asInt(args[i]);
    int n = asInt(args[i + 1]);
    i += 2;
    entries++;
    live.insert(id);
    if (n == -1)
    {
      if (i >= args.size() || args[i].typetag() != 's')
      {
        wellFormed = false;
        break;
      }
      i += 1; // defName
    }
    else if (n >= 0)
      expected += n;
    else
    {
      wellFormed = false;
      break;
    }
  }
  if (!wellFormed || i != args.size() || entries != expected || !live.count(0))
  {
    std::cerr << "\033[1;33m[SuperColliderManager] leak sweep: /g_queryTree.reply did not add "
                 "up ("
              << entries << " of " << expected << " nodes), so nothing was reclaimed.\033[0m"
              << std::endl;
    return;
  }

  struct Leak
  {
    int id;
    std::string type;
    double age;
  };
  std::vector<Leak> leaks;
  const auto now = std::chrono::steady_clock::now();
  const int64_t sentNs = m_lastSweepSendNs.load(std::memory_order_relaxed);
  const auto sentAt = std::chrono::steady_clock::time_point(std::chrono::nanoseconds(sentNs));
  {
    std::lock_guard<std::mutex> lock(managerMutex);
    for (int id = m_minId; id <= m_maxId; id++)
    {
      size_t k = id - m_minId;
      if (!idAllocationMap[k] || live.count(id))
        continue;
      // Too young: its /s_new may not have reached the server yet.
      if (sentAt - m_idAllocTime[k] <= kSweepMinAge)
        continue;
      leaks.push_back(
          {id, m_idType[k], std::chrono::duration<double>(now - m_idAllocTime[k]).count()});
    }
  }

  for (const auto &l : leaks)
    onNodeEnd(l.id);

  if (!leaks.empty())
  {
    std::cerr << "\033[1;33m[SuperColliderManager] leak sweep: reclaimed " << leaks.size()
              << " IDs the server no longer has -- ";
    const size_t cap = 10;
    for (size_t k = 0; k < leaks.size() && k < cap; k++)
    {
      if (k)
        std::cerr << ", ";
      std::cerr << leaks[k].id << " (" << (leaks[k].type.empty() ? "?" : leaks[k].type) << ", "
                << std::fixed << std::setprecision(1) << leaks[k].age << " s)";
    }
    if (leaks.size() > cap)
      std::cerr << ", +" << (leaks.size() - cap) << " more";
    std::cerr << "\033[0m" << std::endl;
  }
}

  // Reported, never repaired. The app used to answer a failed clear by creating
  // the group itself, at a hardcoded position -- `/g_new 1500 0 1` -- which was
  // the ONLY place C++ asserted anything about the node tree, and it asserted
  // something the boot script now decides (~groups). Owning the ID is right;
  // owning the placement was not, and a repair that puts the group somewhere
  // the config did not ask for is worse than the failure it hides.
  //
  // So a missing group means every spawn fails, loudly, which is what wants
  // looking at: it is a hand-run m.freeAll or a server that came up without a
  // boot script, and re-running ~bootServer.() is the fix.
void SuperColliderManager::onServerFail(const OSCAtomVector &args)
{
  std::string cmd =
      (args.size() > 0 && args[0].typetag() == 's') ? args[0].get<std::string>() : "";
  std::string why =
      (args.size() > 1 && args[1].typetag() == 's') ? args[1].get<std::string>() : "";

  reportSCFailure(cmd, why);
}

void SuperColliderManager::onSampleMap(const OSCAtomVector &args)
{
  if (args.size() >= 2)
  {
    std::string bufName = args[0].get<std::string>();
    int bufId = args[1].getInt();
    std::lock_guard<std::mutex> lock(managerMutex);
    bufferNameMap[bufName] = bufId;

    // The map is re-sent on every /getBuffers and after SampleManager.add, so
    // the same bufnum arrives again: insert it once.
    auto pos = std::lower_bound(bufferIndexMap.begin(), bufferIndexMap.end(), bufId);
    if (pos == bufferIndexMap.end() || *pos != bufId)
      bufferIndexMap.insert(pos, bufId);

    // std::cout << "[SuperColliderManager] Registered buffer name '" << bufName << "' with ID "
    // << bufId << std::endl;
  }
}

void SuperColliderManager::onEnvBufMap(const OSCAtomVector &args)
{
  if (args.size() >= 2)
  {
    int index = args[0].getInt();
    int bufId = args[1].getInt();
    std::lock_guard<std::mutex> lock(managerMutex);

    // First mapping to arrive means the server is up: re-arm the "not mapped"
    // warning so a later restart says so again, and confirm it once.
    if (envBufIdMap.empty())
    {
      m_warnedPoolUnmapped = false;
      std::cout << "\033[1;32m[SuperColliderManager] Envelope buffer pool mapping arriving "
                   "from scsynth.\033[0m"
                << std::endl;
    }

    envBufIdMap[index] = bufId;

    // Announce completion once, with what was missed while waiting. Either
    // boot order lands here: the server pushes the map when it boots, and
    // /getBuffers makes it re-send if the app started second.
    if (!m_poolMappingReported && static_cast<int>(envBufIdMap.size()) >= m_poolSize)
    {
      m_poolMappingReported = true;
      std::cout << "\033[1;32m[SuperColliderManager] Envelope buffer pool ready: "
                << envBufIdMap.size() << " slots mapped";
      if (m_droppedBufferArgs > 0)
      {
        std::cout << " (" << m_droppedBufferArgs
                  << " buffer args were dropped while waiting for the server)";
      }
      std::cout << ".\033[0m" << std::endl;
      m_droppedBufferArgs = 0;
    }

    // std::cout << "[SuperColliderManager] Registered env buffer slot " << index << " -> bufnum "
    // << bufId << std::endl;
  }
}

size_t SuperColliderManager::processSCMessages(MapOSC &bundle, std::vector<char> &buffer)
{
  buffer.clear();

  // 1. Collect /sc/ messages
  std::vector<std::pair<std::string, OSCAtomVector>> scMessages;
  uint64_t scTimetag = OSC_TIME_IMMEDIATE;

  // We must iterate a copy of keys or manage erasure carefully.
  // Iterating and generating a list of keys to remove is safer.
  std::vector<std::string> keysToRemove;

  for (const auto &pair : bundle.getMap())
  {
    const std::string &addr = pair.first;
    if (addr.rfind("/sc/", 0) == 0) // Starts with /sc/
    {
      if (addr == "/sc/sc_timetag")
      {
        if (pair.second.size() > 0)
        {
          // Check type.
          // Ideally getInt64 or similar. MapOSC stores timetags as uint64 but Lua passes numbers
          // (double). If passed as number from Lua:
          if (pair.second[0].typetag() == 'd')
            scTimetag = (uint64_t)pair.second[0].get<double>();
          else if (pair.second[0].typetag() == 'h')
            scTimetag = pair.second[0].get<int64_t>();
          else if (pair.second[0].typetag() == 't')
            scTimetag = pair.second[0].get<uint64_t>();
          else if (pair.second[0].typetag() == 'f')
            scTimetag = (uint64_t)pair.second[0].get<float>();
        }
      }
      else
      {
        scMessages.push_back(pair);
      }
      keysToRemove.push_back(addr);
    }
  }

  if (scMessages.empty())
    return 0;

  // Remove from original bundle
  for (const auto &key : keysToRemove)
  {
    bundle.removeMessage(key);
  }

  // 2. Sort messages by key (Prefix Order)
  std::sort(scMessages.begin(), scMessages.end(),
            [](const std::pair<std::string, OSCAtomVector> &a,
               const std::pair<std::string, OSCAtomVector> &b) { return a.first < b.first; });

  // 3. Serialize to Raw Buffer
  size_t estimatedSize = 16 + (scMessages.size() * 128); // Conservative estimate
  buffer.resize(estimatedSize);

  char *ptr = buffer.data();
  size_t currentOffset = 0;

  // Header "#bundle\0"
  const char *oscId = "#bundle";
  memcpy(ptr + currentOffset, oscId, 8);
  currentOffset += 8;

  // Timetag
  *((uint64_t *)(ptr + currentOffset)) = MapOSC::hostToNet64(scTimetag);
  currentOffset += 8;

  // Messages
  for (const auto &pair : scMessages)
  {
    std::string realAddr;
    size_t lastSlash = pair.first.rfind('/');
    if (lastSlash != std::string::npos && lastSlash > 3)
      realAddr = pair.first.substr(lastSlash);
    else
      realAddr = pair.first.substr(3);

    // Ensure buffer capacity
    if (buffer.size() - currentOffset < 4096)
    {
      size_t newSize = buffer.size() * 2;
      buffer.resize(newSize);
      ptr = buffer.data(); // Re-acquire ptr after resize
    }

    size_t written = MapOSC::serializeMessage(ptr + currentOffset, buffer.size() - currentOffset,
                                              realAddr.c_str(), pair.second);
    currentOffset += written;
  }

  buffer.resize(currentOffset);
  return currentOffset;
}

uint64_t SuperColliderManager::getImmediateTag()
{
  return OSC_TIME_IMMEDIATE;
}

std::vector<char> SuperColliderManager::createNotifyMessage(bool reg)
{
  MapOSC notifyMsg;
  notifyMsg.setTimetag(OSC_TIME_IMMEDIATE);
  notifyMsg.addMessage("/notify", reg ? 1 : 0);

  std::vector<char> buffer(notifyMsg.getSerializedSizeInBytes());
  notifyMsg.serializeIntoBuffer(buffer.data(), buffer.size());
  return buffer;
}

std::vector<char> SuperColliderManager::createGroupFreeAllMessage(int groupID)
{
  MapOSC freeAllMsg;
  freeAllMsg.setTimetag(OSC_TIME_IMMEDIATE);
  // Same command as reset()'s clear (see the comment there).
  freeAllMsg.addMessage("/g_freeAll", groupID);

  std::vector<char> buffer(freeAllMsg.getSerializedSizeInBytes());
  freeAllMsg.serializeIntoBuffer(buffer.data(), buffer.size());
  return buffer;
}

void SuperColliderManager::clearAllNodes()
{
  std::lock_guard<std::mutex> lock(managerMutex);

  // Reset all tracking state
  persistentNodes.clear();
  nodeResources.clear();

  bufferNameMap.clear();
  envBufIdMap.clear();

  // Release every pool slot; nothing is alive to be reading them any more.
  // The mapping is gone too, so re-arm the "not mapped yet" warning.
  m_poolSlotByNodeArg.clear();
  m_poolArgsByNode.clear();
  m_warnedPoolUnmapped = false;
  m_poolMappingReported = false;
  m_warnedPoolPartial = false;
  m_droppedBufferArgs = 0;
  std::fill(m_poolSlotOwner.begin(), m_poolSlotOwner.end(), -1);
  m_currentPoolSlot = 0;

  // Same for the chain buses. The pool's GEOMETRY survives, unlike the
  // envelope pool's bufnum map: base/channels are the boot script's numbers
  // and are still true after a voice-group clear -- only the claims are stale.
  m_chainBusClaims.clear();
  m_chainBusArgsByNode.clear();
  std::fill(m_chainBusUsed.begin(), m_chainBusUsed.end(), 0);

  // Reset allocation maps
  std::fill(idAllocationMap.begin(), idAllocationMap.end(), false);
  std::fill(m_idType.begin(), m_idType.end(), std::string());
  std::fill(bufferAllocationMap.begin(), bufferAllocationMap.end(), false);

  // Reset counters
  m_idPoolFullReported = false;
  m_idsRefused = 0;
  currentId = m_minId;
  currentBufferId = m_minBufferId;

  std::cout << "[SuperColliderManager] Cleared all node state" << std::endl;
}

int SuperColliderManager::getSampleBufferIdByName(const std::string &name) const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  auto it = bufferNameMap.find(name);
  if (it != bufferNameMap.end())
  {
    return it->second;
  }
  return 0; // zero buffer is silent
}

int SuperColliderManager::getSampleBufferIdByIndex(int index) const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  if (index >= 0 && index < bufferIndexMap.size())
  {
    return bufferIndexMap[index];
  }
  return 0; // zero buffer is silent
}

int SuperColliderManager::getSampleBufferCount() const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  return bufferIndexMap.size();
}

int SuperColliderManager::getEnvBufId(int index) const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  auto it = envBufIdMap.find(index);
  if (it != envBufIdMap.end())
  {
    return it->second;
  }
  return 0; // zero buffer is silent
}