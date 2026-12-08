#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "MapOSC.hpp"
#include "cvglUDPServer.hpp"

/**
 * SuperColliderManager
 * * A C++ handler for managing scsynth resources (Node IDs) and timing.
 * Designed to work with OpenCV/C++ systems and a custom OSC library.
 */

class SuperColliderManager
{
private:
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

  // Partitioned ID range (avoiding conflicts with sclang/scsynth defaults)
  int m_minId = 4000;
  int m_maxId = 10000;
  int currentId;

  // Track persistent IDs by name (for Lua hot-reload)
  std::unordered_map<std::string, int> persistentNodes;

  // Track persistent float values by string key (for generic Lua state)
  std::unordered_map<std::string, float> persistentValues;

  // Simple allocation map for O(1) ID collision checking
  // Indexed by (id - m_minId). Size = m_maxId - m_minId + 1.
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

  // Buffer allocation map (range [m_minBufferId, m_maxBufferId])
  // Fits within default SC numBuffers (1024).
  // Leaves 0-511 for manual/static use.
  // now starting from 1025 because I needed to allocate the buffers
  // via sclang, later could be improved to send a message from sclang to report the id numbers
  int m_minBufferId = 1025;
  int m_maxBufferId = 1536; // 512 buffers
  int currentBufferId;
  std::vector<bool> bufferAllocationMap;

  // Log buffer names from SC, used for lookup by name
  std::unordered_map<std::string, int> bufferNameMap;
  std::vector<int> bufferIndexMap; // lookup by index for simple sample bank switching

  // Maps a logical envelope-buffer pool slot (0..N-1) to the real bufnum
  // scsynth actually allocated for it, as reported by "/envBufMap".
  // The pool slot itself is handed out by poolBufferFor(); this map lets that
  // slot index resolve to wherever sclang really put the buffer, instead of
  // assuming a fixed absolute bufnum range.
  std::unordered_map<int, int> envBufIdMap;

  // ---------------------------------------------------------------------
  // Owned envelope-buffer pool.
  //
  // A slot is held by one (node, synth-arg-name) pair for the lifetime of the
  // node, so the data can be rewritten in place rather than by claiming a
  // fresh slot per update. Without this, a long-lived voice's buffers are
  // silently recycled out from under it while scsynth reads them at audio
  // rate. See docs/sc-sequencing-plan.md item 2.
  //
  // Exhaustion is therefore bounded by concurrency (voices x buffer args),
  // not by update rate, and it reports rather than corrupting.
  // ---------------------------------------------------------------------
  int m_poolSize = 512;
  int m_currentPoolSlot = 0;

  // slot index -> owning node ID, or -1 when free.
  std::vector<int> m_poolSlotOwner;

  // (node ID, synth arg name) -> slot index.
  std::map<std::pair<int, std::string>, int> m_poolSlotByNodeArg;

  // node ID -> the arg names it holds slots for, so onNodeEnd can release them.
  std::unordered_map<int, std::vector<std::string>> m_poolArgsByNode;

  // The pool is unusable until scsynth reports "/envBufMap". That is the normal
  // state between app launch and server boot, so say so once rather than once
  // per buffer-valued arg per frame.
  //
  // Server startup is manual, so either boot order is expected and both
  // recover: booting the server pushes the whole map (makeEnvBufPool), and
  // starting the app sends /getBuffers, which makes sclang re-send it. What
  // is NOT self-correcting is packet loss inside that ~512-message burst --
  // a slot whose mapping never arrived is silently unusable forever. These
  // counters make a partial map visible instead.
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
  // Private buses for runtime synth chains: a cue assembles source ->
  // distortion -> filter at spawn time and each stage writes the next one's
  // input through one of these. Same ownership shape as the envelope-buffer
  // pool above -- a claim is held by one (node, link name) pair and released
  // when that node ends -- but with no server round-trip at all, because a bus
  // is an integer.
  //
  // The pool is a contiguous run of `m_chainBusChannels` channels starting at
  // bus `m_chainBusBase`, the two numbers the boot script sends once as
  // "/sc/chainBusPool". A claim is a run of exactly the width the caller asks
  // for, found first-fit in the per-channel occupancy array; its bus is
  // `base + start`.
  //
  // The owning node is normally the chain's GROUP, not a stage: the bus
  // belongs to the chain, and the chain is the group. scsynth sends /n_end
  // for a freed group as it does for a synth, so freeing the group hands the
  // buses back through exactly the same path a voice's buffers take.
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

  cvglUDPServer *m_udp = nullptr;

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

  // The group every dynamic voice is spawned into, and the ONLY group reset()
  // is allowed to clear.
  //
  // This used to be group 1, which the boot script also puts its persistent
  // synths in (reverb at addToTail of 1). Group 1 is therefore shared, and
  // clearing it at app startup deleted the fx chain -- leaving the server
  // running but silent until it was rebooted by hand. Measured in
  // tests/sc/test_group_topology.scd.
  int m_voiceGroupID = 1500;

  // Every group the app is allowed to EMPTY on reset, in the order SC sent
  // them. A list rather than one ID because a piece can have more than one
  // spawnable region -- a group's children are contiguous, so two spawnable
  // regions cannot share a parent without enclosing the persistent nodes
  // between them. Defaults to just the voice group, which is what it was.
  //
  // Filled from the /sc/reset message, so the server is the one place the
  // topology is described; the config value is only what we start with.
  std::vector<int> m_clearGroupIDs{1500};

  // Every group name -> ID the boot script declared in ~groups (hwIn, source,
  // fx, decode, master, hwOut, ...), from the /sc/groups message. Separate
  // from m_clearGroupIDs on purpose: those are the groups reset() may EMPTY
  // (the voice group only), while this is every group a cue might target by
  // name -- fx and decode hold persistent nodes reset() must never touch.
  std::unordered_map<std::string, int> m_groupIDs;

public:
  SuperColliderManager();

  void setUDP(cvglUDPServer *udp)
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
   * the default `group_id`, so the two cannot drift apart.
   */
  void setVoiceGroup(int groupID)
  {
    m_voiceGroupID = groupID;
    m_clearGroupIDs = {groupID};
  }

  /**
   * The groups to empty on reset, as the SC boot script declared them.
   *
   * Sent with /sc/reset rather than configured on this side: the boot script
   * assigns the IDs, so mirroring them in config.json is a number that must
   * match and therefore a number that will eventually not. The first entry is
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
   * /sc/groups message. Replaces the whole map, same as setClearGroups --
   * the server is the one place the topology is described.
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
   * Re-asks sclang for the envelope buffer map, at most every couple of
   * seconds, and only while we do not have one.
   *
   * The map arrives either because the server boot pushes it (makeEnvBufPool)
   * or because sclang answers /getBuffers. Restarting the APP while the server
   * keeps running gets neither: there is no boot push, and a single startup
   * request is lost if it races setup or is simply missed. Asking again until
   * answered makes every startup order recover on its own.
   */
  void requestBufferMapIfUnmapped();

  void reset();

  /**
   * Frees every synth in the clearable groups, leaving the groups themselves.
   * Used at shutdown so persistent voices (which have no doneAction) do not
   * outlive the app that was controlling them.
   */
  void freeVoiceGroup();

  /**
   * Get the next available Node ID using a simple incrementer.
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
   * message. Unlike the envelope pool there is nothing to wait for: a bus is
   * an integer, so these two numbers are the whole allocator.
   * Drops existing claims when the numbers change, same as configurePool; the
   * same numbers again change nothing.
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
   * Get (or create) a persistent ID associated with a unique name string.
   * key: Name of the synth.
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

  /**
   * Get a persistent value (or default if not found).
   */
  float getPersistentValue(const std::string &key, float defaultValue = 0.0f);

  /**
   * Set a persistent value.
   */
  void setPersistentValue(const std::string &key, float value);

  /**
   * Increment a persistent value within a range [min, max).
   * Useful for cycling through buffer pools (round-robin).
   * Returns the current value and increments the stored state for the next call.
   * State wraps to minVal when it reaches maxVal.
   */
  float nextRingID(const std::string &key, float minVal, float maxVal);

  /**
   * Call this when an /n_end message is received from scsynth.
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
   * Strips scsynth's internal notification/reply messages from `bundle` after
   * processInputBundle has consumed them, and reports whether anything is left.
   *
   * Registering for /notify means scsynth sends /n_go and /n_end for EVERY
   * synth. Those are engine bookkeeping, not show input: forwarding them to
   * the cue system drives a full Lua tick (including an AnalysisData copy) per
   * message, and merges them into the state cache. Returns false when the
   * bundle held nothing but SC internals, so the caller can skip Lua entirely.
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
   * Generates a 64-bit NTP timestamp for OSC Bundles using MapOSC util.
   * Use delaySeconds (e.g., 0.01 for 10ms) to ensure jitter-free scheduling.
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
   * @brief Extracts, sorts, and serializes SuperCollider messages from a MapOSC bundle.
   * Removes processed messages from the input bundle.
   *
   * @param bundle The input Lua bundle containing /sc/ prefixed messages
   * @param buffer The output raw byte buffer to append to (cleared first)
   * @return size_t Number of bytes written to buffer
   */
  size_t processSCMessages(MapOSC &bundle, std::vector<char> &buffer);

  /**
   * @brief Creates the /notify handshake message for SuperCollider.
   * registers the client to receive /n_end and other notifications.
   * @param reg If true "1" (subscribe), if false "0" (unsubscribe).
   */
  std::vector<char> createNotifyMessage(bool reg = true);

  /**
   * @brief Creates a /g_freeAll message to clear a specific group.
   * Useful for robust startup (clearing Group 1).
   */
  std::vector<char> createGroupFreeAllMessage(int groupID);

  /**
   * @brief Clears all node tracking state (IDs, persistent nodes, buffers).
   * Call this when SC server restarts to resync state.
   */
  void clearAllNodes();
};