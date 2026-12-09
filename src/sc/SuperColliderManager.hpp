#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "io/MapOSC.hpp"
#include "io/UDPServer.hpp"

/**
 * The app's scsynth resources -- node IDs, buffers, the envelope-buffer and chain-bus pools --
 * each released when its owning node's /n_end arrives; and the bundle the cue's /sc/ messages
 * are sent in.
 */

class SuperColliderManager
{
private:
  std::shared_mutex m_leaveMutex;
  bool m_left = false; // guarded by m_leaveMutex
  // One handler per address scsynth or the boot script sends; see processInputBundle.
  void onServerReset(const OSCAtomVector &args);
  void onGroupList(const OSCAtomVector &args);
  void onChainBusPool(const OSCAtomVector &args);
  void onNodeEndMessage(const OSCAtomVector &args);
  void onQueryTreeReply(const OSCAtomVector &args);
  void onStatusReply(const OSCAtomVector &args);
  void onServerFail(const OSCAtomVector &args);
  void onSampleMap(const OSCAtomVector &args);
  void onEnvBufMap(const OSCAtomVector &args);

  // The node IDs the app hands out. Below m_minId are the boot script's own: its ~nodes (from
  // 2000) and the voice group (1500).
  int m_minId = 4000;
  int m_maxId = 10000;
  int currentId;

  // Track persistent IDs by name (for Lua hot-reload)
  std::unordered_map<std::string, int> persistentNodes;

  // Track persistent float values by string key (for generic Lua state)
  std::unordered_map<std::string, float> persistentValues;

  // true = allocated. Indexed by (id - m_minId).
  std::vector<bool> idAllocationMap;

  // Full-pool reporting (guarded by managerMutex): one red line per episode, and a count of
  // refused requests for the yellow line when room returns.
  bool m_idPoolFullReported = false;
  int m_idsRefused = 0;

  // Parallel to idAllocationMap: what each allocated ID was for, and when it was
  // handed out. The leak sweep reads them: the age gates (pollStatusForSweep,
  // onStatusReply, and the young rule in onQueryTreeReply) and the type that
  // names a reclaimed ID in the log.
  std::vector<std::string> m_idType;
  std::vector<std::chrono::steady_clock::time_point> m_idAllocTime;

  // Leak sweep (see pollStatusForSweep). m_lastStatusCheckNs stamps the last /status poll
  // check (steady_clock ns). onStatusReply runs on the UDP receive thread and only raises
  // m_queryTreeWanted; tick() sends the /g_queryTree and stamps m_lastSweepSendNs, which
  // onQueryTreeReply reads as "now" for its young rule (an ID allocated within 2 s of
  // that moment may not have reached the server yet).
  std::atomic<int64_t> m_lastStatusCheckNs{0};
  std::atomic<bool> m_queryTreeWanted{false};
  // When /status was last actually sent, and the node count its reply reported (written before
  // m_queryTreeWanted is raised); sendQueryTreeIfWanted bounds the tree's growth with them.
  std::atomic<int64_t> m_lastStatusSendNs{0};
  std::atomic<int> m_statusNodes{0};
  std::atomic<int64_t> m_lastSweepSendNs{0};

  // Track owned resources (Buffer IDs) per Node ID
  // Key: Node ID, Value: List of Buffer IDs owned by this node
  std::unordered_map<int, std::vector<int>> nodeResources;

  // allocBuffer's range. Must stay clear of the buffers sclang allocates (samples, the envelope
  // pool) and inside the server's numBuffers (2048 in the SC framework's boot defaults).
  int m_minBufferId = 1025;
  int m_maxBufferId = 1536; // 512 buffers
  int currentBufferId;
  std::vector<bool> bufferAllocationMap;

  // Sample bufnums from "/sampleMap", by name and by index (for sample bank switching).
  std::unordered_map<std::string, int> bufferNameMap;
  std::vector<int> bufferIndexMap;

  // Envelope-buffer pool slot (0..N-1) -> the bufnum sclang allocated for it, from "/envBufMap".
  std::unordered_map<int, int> envBufIdMap;

  // ---------------------------------------------------------------------
  // Owned envelope-buffer pool.
  //
  // A slot is held by one (node, synth-arg-name) pair for the lifetime of the
  // node, so its data is rewritten in place on every update. Exhaustion is
  // bounded by concurrency (voices x buffer args), not by update rate, and it
  // reports rather than corrupting.
  // ---------------------------------------------------------------------
  int m_poolSize = 512;
  int m_currentPoolSlot = 0;

  // slot index -> owning node ID, or -1 when free.
  std::vector<int> m_poolSlotOwner;

  // (node ID, synth arg name) -> slot index.
  std::map<std::pair<int, std::string>, int> m_poolSlotByNodeArg;

  // node ID -> the arg names it holds slots for, so onNodeEnd can release them.
  std::unordered_map<int, std::vector<std::string>> m_poolArgsByNode;

  // The pool is unusable until "/envBufMap" arrives: pushed when the server boots
  // (makeEnvBufPool), or re-sent in answer to the app's /getBuffers. Said once,
  // not per buffer-valued arg per frame. A slot whose mapping was lost from that
  // ~512-message burst stays unusable; m_warnedPoolPartial reports a short map.
  bool m_warnedPoolUnmapped = false;
  std::atomic<int64_t> m_lastBufferMapRequestNs{0};
  // steady-clock ns of the last /sc/reset not yet answered by a cue re-entry; 0 = none
  std::atomic<int64_t> m_resetPendingNs{0};
  // steady-clock ns of construction while the server has not yet answered the
  // app's startup /getBuffers; 0 = answered or given up (readyForFirstCueInit)
  std::atomic<int64_t> m_startupPendingNs{0};
  bool m_poolMappingReported = false;
  bool m_warnedPoolPartial = false;
  size_t m_droppedBufferArgs = 0;

  // ---------------------------------------------------------------------
  // Chain-bus pool.
  //
  // Private buses linking the stages of a runtime chain (lib/sc/chain.lua).
  // Same ownership as the envelope-buffer pool -- a claim is held by one
  // (node, link name) pair and released when that node ends -- with no server
  // round-trip.
  //
  // The pool is `m_chainBusChannels` channels starting at bus `m_chainBusBase`,
  // the two numbers of the boot script's "/sc/chainBusPool". A claim is a
  // first-fit run of exactly the width asked for; its bus is `base + start`.
  //
  // The owning node is normally the chain's GROUP, not a stage: scsynth sends
  // /n_end for a freed group as for a synth, so freeing the group releases its
  // buses.
  // ---------------------------------------------------------------------
  int m_chainBusBase = -1;
  int m_chainBusChannels = 0; // 0 = not configured

  // Per channel: 1 claimed, 0 free.
  std::vector<uint8_t> m_chainBusUsed;

  // A claimed run; `start` is relative to m_chainBusBase.
  struct ChainBusClaim
  {
    int start;
    int width;
  };

  // (node ID, link name) -> its claimed run.
  std::map<std::pair<int, std::string>, ChainBusClaim> m_chainBusClaims;

  // node ID -> the link names it holds claims for, so onNodeEnd can release them.
  std::unordered_map<int, std::vector<std::string>> m_chainBusArgsByNode;

  // Said once, not once per claim: the pool is unusable until the boot script
  // has been heard from, which is the normal state before the server boots.
  bool m_warnedChainPoolUnconfigured = false;

  // Releases every pool slot held by `id`. Caller must hold managerMutex.
  void releasePoolSlotsLocked(int id);

  // Releases every chain bus held by `id`. Caller must hold managerMutex.
  void releaseChainBusesLocked(int id);

  // Synchronization for multi-threaded OSC listeners
  mutable std::mutex managerMutex;

  UDPServer *m_udp = nullptr;

  // scsynth's own address (the "scsynth" destination). /notify must reach scsynth, /getBuffers
  // goes to the "sclang" destination.
  std::string m_sc_ip = "127.0.0.1";
  int m_sc_port = -1;

  // One-time confirmation that /n_end is actually arriving. Without it, a
  // failed /notify registration is invisible: no /n_end ever arrives, so IDs are
  // reclaimed only by the leak sweep, and nothing says so.
  bool m_reportedNodeEnd = false;

  // Last time each distinct scsynth /fail was reported, so a condition that
  // fails every spawn stays visible without flooding the log.
  std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_lastFailureReport;

  /**
   * Reports an scsynth /fail reply. Deliberately does NOT repair: a voice group
   * that vanished mid-session means something removed it after boot, and
   * re-creating it here would hide that.
   */
  void reportSCFailure(const std::string &cmd, const std::string &why);

  // The group dynamic voices are spawned into by default: the first of m_clearGroupIDs.
  int m_voiceGroupID = 1500;

  // Every group reset() empties, in the order /sc/reset sent them; until then,
  // the config's voice group. Never group 1: it holds the boot script's
  // persistent synths (tests/sc/test_group_topology.scd).
  std::vector<int> m_clearGroupIDs{1500};

  // Every group name -> ID the boot script declared in ~groups (hwIn, source,
  // fx, decode, master, hwOut, ...), from the /sc/groups message: what a cue
  // targets by name. Includes groups reset() must never empty (fx, decode).
  std::unordered_map<std::string, int> m_groupIDs;

public:
  SuperColliderManager();

  void setUDP(UDPServer *udp)
  {
    m_udp = udp;
  }

  /**
   * Tell the manager where scsynth is. Must be called before init(), because
   * /notify has to be addressed to scsynth rather than to the UDP server's
   * general destination (which is sclang).
   */
  void setSCAddress(const std::string &ip, int port)
  {
    m_sc_ip = ip;
    m_sc_port = port;
  }

  /**
   * Node ID of the group dynamic voices are spawned into. Set before init()
   * / reset(); lib/sc.lua reads it back through sc:voiceGroup() and uses it as
   * the default `group_id`.
   */
  void setVoiceGroup(int groupID)
  {
    m_voiceGroupID = groupID;
    m_clearGroupIDs = {groupID};
  }

  /**
   * The groups to empty on reset, as /sc/reset lists them. The first entry is
   * also the default spawn target, which is what sc:voiceGroup() reports.
   */
  void setClearGroups(const std::vector<int> &groupIDs)
  {
    if (groupIDs.empty())
      return;
    m_clearGroupIDs = groupIDs;
    m_voiceGroupID = groupIDs.front();
  }

  int voiceGroup() const
  {
    return m_voiceGroupID;
  }

  /**
   * Every named group the boot script declared in ~groups, as sent by the
   * /sc/groups message. Replaces the whole map.
   */
  void setGroupIDs(const std::unordered_map<std::string, int> &groupIDs)
  {
    m_groupIDs = groupIDs;
  }

  /**
   * Node ID of a named group ("fx", "source", "decode", ...), or -1 if the
   * boot script has not declared one by that name -- lib/sc.lua reads this
   * through sc:groupID() to resolve spawn/order's `group` param.
   */
  int groupID(const std::string &name) const
  {
    auto it = m_groupIDs.find(name);
    return it != m_groupIDs.end() ? it->second : -1;
  }

  // Call this on startup to sync state with scsynth (e.g., after a reboot).
  void init();

  /**
   * Register (or deregister) for scsynth notifications -- /n_end, /n_go, /done.
   * Sent from the listener socket to the scsynth address, because scsynth
   * replies to the source address of the request. Deregistering from any other
   * socket does not match the registration and is silently refused.
   */
  void registerForNotifications(bool reg);

  /**
   * Re-asks sclang for the envelope buffer map (/getBuffers), at most every 2 s,
   * while there is none. An app restarted under a running server gets no boot
   * push, and a single startup request can be missed; this is how it recovers.
   */
  void requestBufferMapIfUnmapped();

  void reset();

  /**
   * Frees every synth in the clearable groups, leaving the groups themselves.
   * leave() calls it, so persistent voices (which have no doneAction) do not
   * outlive the app that was controlling them.
   */
  void freeVoiceGroup();

  // Cue output to scsynth: runs processSCMessages on `bundle` (which removes its /sc/ messages)
  // and passes the bytes to `send` -- unless leave() has run, when they are dropped. Callable
  // from any thread.
  void sendCueMessages(MapOSC &bundle, const std::function<void(const std::vector<char> &)> &send);

  // The app is quitting: from here on cue /sc/ messages are dropped, and a sendCueMessages
  // already in progress finishes first, so no voice is spawned after the free. Then frees the
  // clearable groups (freeVoiceGroup) and deregisters (registerForNotifications(false)).
  void leave();

  /**
   * The next free node ID, round-robin through [m_minId, m_maxId].
   * `type` is recorded for the leak sweep's report (e.g. the synth name).
   * Returns -1 when every ID is in use (nothing is allocated).
   */
  int getNextId(const std::string &type = "");

  /**
   * Allocate a Buffer ID and link it to an owning Node ID.
   * When the Node dies (onNodeEnd), this Buffer ID is automatically released.
   *
   * Note this allocates from [m_minBufferId, m_maxBufferId] and requires the
   * caller to send /b_alloc, which is asynchronous. For control data that fits
   * the pre-allocated pool, prefer poolBufferFor() -- it has no alloc race.
   * Returns -1 when every ID in the range is in use.
   */
  int allocBuffer(int ownerNodeID);

  /**
   * Get the pool buffer this (node, synth arg name) pair uses, claiming one on
   * first request. The same pair always gets the same buffer for the lifetime
   * of the node, so updates rewrite it in place instead of consuming the pool.
   *
   * Returns {bufnum, isNew}. `isNew` is true only on the call that claimed the
   * slot -- callers use it to decide whether the synth still needs to be
   * pointed at the bufnum, since after the first time it already is.
   *
   * Returns {-1, false} if the pool is exhausted (a real capacity limit:
   * concurrent voices x buffer args per voice) or if the slot has no bufnum
   * mapping yet from "/envBufMap".
   */
  std::pair<int, bool> poolBufferFor(int nodeID, const std::string &argName);

  /**
   * Resize the pool. Must match the slot count sclang allocated via
   * makeEnvBufPool, and must not exceed the server's numBuffers.
   * Only meaningful before slots are handed out; it drops existing claims.
   */
  void configurePool(int size);

  /** Number of pool slots currently claimed. For diagnostics/tests. */
  int poolSlotsInUse() const;

  /**
   * Configure the chain-bus pool from the boot script's "/sc/chainBusPool"
   * message. Drops existing claims when the numbers change, same as
   * configurePool; the same numbers again change nothing.
   */
  void configureChainBusPool(int base, int channels);

  /**
   * Get the chain bus this (node, link name) pair uses, claiming a run of
   * `width` channels on first request. Same contract as poolBufferFor: the same
   * pair always gets the same bus for the lifetime of the node, and
   * {bus, isNew} says whether this call is the one that claimed it.
   *
   * Returns {-1, false} if `width` < 1, if the pair already holds a different
   * width, if no free run of `width` channels is left, or if the boot script
   * has not been heard from yet.
   */
  std::pair<int, bool> poolChainBusFor(int nodeID, const std::string &argName, int width);

  /** Chain-bus pool occupancy. `channels` == 0 means unconfigured. */
  struct ChainBusPoolState
  {
    int channels;
    int inUse;
    int largestFree;
  };

  /** For diagnostics/tests and chain.lua's exhaustion warning. */
  ChainBusPoolState chainBusPool() const;

  /**
   * Get (or create) a persistent ID associated with a unique name string
   * (lib.sc's spawn_persistent key).
   * Returns: {id, isNew}. If isNew is true, the caller should spawn the synth.
   * {-1, false} when the key is unknown and not created, or the ID pool is full
   * (the key is not registered then).
   */
  std::pair<int, bool> getPersistentID(const std::string &key, bool createIfMissing = true);

  /**
   * Manually remove a persistent ID from tracking.
   * Use this when you explicitly kill a persistent synth.
   */
  void clearPersistentID(const std::string &key);

  /** `defaultValue` when the key was never set. */
  float getPersistentValue(const std::string &key, float defaultValue = 0.0f);

  void setPersistentValue(const std::string &key, float value);

  /**
   * Increment a persistent value within a range [min, max).
   * Returns the current value and increments the stored state for the next call.
   * State wraps to minVal when it reaches maxVal.
   */
  float nextRingID(const std::string &key, float minVal, float maxVal);

  /**
   * Releases everything `id` held: its ID, persistent key, buffers, pool slots
   * and chain buses. Called for each /n_end, and by the leak sweep.
   */
  void onNodeEnd(int id);

  int getSampleBufferIdByName(const std::string &name) const;
  int getSampleBufferIdByIndex(int index) const;
  int getSampleBufferCount() const;

  /**
   * Resolve a logical envelope-buffer pool slot to the real server bufnum,
   * as reported by an incoming "/envBufMap" message. Returns 0 (the null
   * buffer) if this slot hasn't been reported yet.
   */
  int getEnvBufId(int index) const;

  /**
   * Process incoming OSC bundles from SuperCollider (e.g. /n_end).
   */
  void processInputBundle(const MapOSC &bundle);

  /**
   * Strips scsynth's internal notification/reply messages (/n_go and /n_end for
   * every synth, ...) from `bundle` after processInputBundle has consumed them;
   * forwarded, each would cost a full Lua tick. Returns false when nothing is
   * left, so the caller can skip Lua entirely.
   */
  bool stripSCInternalMessages(MapOSC &bundle) const;

  /**
   * Periodic housekeeping, called at a low throttled rate: re-requests the
   * envelope buffer map if unmapped, polls /status for the leak sweep, and sends
   * the /g_queryTree that onStatusReply asked for. IDs are NOT reclaimed on a
   * timeout -- only on a real /n_end, or by the sweep when one was lost.
   */
  void tick();

  /**
   * True once per SC boot, when the running cue should be re-entered: a
   * /sc/reset arrived (the boot script cleared the voice group, so every voice
   * the cue made is gone) AND the server is ready to spawn into again -- the
   * envelope buffer pool is mapped, or 2 s have passed (a project with no pool).
   * Clears the pending state, so a second call returns false. Called from
   * CueRunner::reenterIfSCBooted.
   */
  bool getCueReload();

  /**
   * Whether the first cue's init may run. At app start the server's state (env
   * pool, chain bus pool, sample and curve names) is unknown until it answers
   * the startup /getBuffers, and an init run before that has its spawns and
   * chains refused, with nothing to run it again. False until the envelope pool
   * is mapped (the last of that answer) or 2 s have passed since construction
   * (no server running: the cue runs anyway, and a later boot's /sc/reset
   * re-enters it). Once true, stays true. Called from CueRunner::holdFirstCue.
   */
  bool readyForFirstCueInit();

  /**
   * Leak sweep, step 1. At most every 2 s, and only while an allocated ID is more
   * than 2 s old, sends /status (answered to the listener socket). onStatusReply
   * decides whether the server is small enough to ask for its node tree.
   */
  void pollStatusForSweep();

  /**
   * Leak sweep, step 2. If onStatusReply raised the request flag, sends
   * /g_queryTree 0 0; the reply handler reclaims IDs the server confirms it does
   * not have (chain buses included, through onNodeEnd).
   */
  void sendQueryTreeIfWanted();

  /** Test only: whether onStatusReply has requested a node tree. */
  bool queryTreeWanted() const { return m_queryTreeWanted.load(); }

  /** Test only: make every allocated ID look `by` older than it is. */
  void backdateIdsForTest(std::chrono::steady_clock::duration by);

  /** Test only: record that /status was sent just now. */
  void markStatusSentForTest();

  /**
   * OSC timetag `delaySeconds` from now. A small delay (e.g. 0.01) lets scsynth
   * schedule the bundle without jitter.
   */
  uint64_t getTimestamp(double delaySeconds = 0.0)
  {
    return MapOSC::computeTimetag(delaySeconds);
  }

  /**
   * Special OSC 'Immediate' tag (0x0000000000000001)
   */
  uint64_t getImmediateTag();

  /**
   * @brief Moves every /sc/ message out of `bundle` into one OSC bundle, sorted by
   * address (so the /sc/NNNNN/ prefix sets the order) and sent under its last path
   * segment (/sc/00012/s_new -> /s_new). /sc/sc_timetag, if present, is the bundle's
   * timetag; otherwise it is immediate.
   *
   * @param buffer Output bytes; cleared first.
   * @return Bytes written; 0 when `bundle` held no /sc/ message.
   */
  size_t processSCMessages(MapOSC &bundle, std::vector<char> &buffer);

  /**
   * @brief Creates the /notify handshake message for SuperCollider.
   * registers the client to receive /n_end and other notifications.
   * @param reg If true "1" (subscribe), if false "0" (unsubscribe).
   */
  std::vector<char> createNotifyMessage(bool reg = true);

  /**
   * @brief Creates a /g_freeAll message: frees every node in the group, sub-groups
   * included, and keeps the group.
   */
  std::vector<char> createGroupFreeAllMessage(int groupID);

  /**
   * @brief Forgets every node the app tracks: IDs, persistent keys, buffers, pool
   * slots and chain-bus claims (the chain pool's base and width stay). reset() calls it.
   */
  void clearAllNodes();
};