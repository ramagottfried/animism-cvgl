#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "MapOSC.hpp"
#include "cvglUDPServer.hpp"

/**
 * SuperColliderManager
 * * A C++ handler for managing scsynth resources (Node IDs) and timing.
 * Designed to work with OpenCV/C++ systems and a custom OSC library.
 */

struct SCNode
{
  int id;
  std::string type;
  std::chrono::steady_clock::time_point startTime;
  std::chrono::milliseconds expectedDuration;
};

class SuperColliderManager
{
private:
  // Partitioned ID range (avoiding conflicts with sclang/scsynth defaults)
  int m_minId = 4000;
  int m_maxId = 10000;
  int currentId;

  // Track active nodes for the "Janitor" cleanup
  std::unordered_map<int, SCNode> activeNodes;

  // Track persistent IDs by name (for Lua hot-reload)
  std::unordered_map<std::string, int> persistentNodes;

  // Track persistent float values by string key (for generic Lua state)
  std::unordered_map<std::string, float> persistentValues;

  // Simple allocation map for O(1) ID collision checking
  // Indexed by (id - 2000). Size = 8001.
  std::vector<bool> idAllocationMap;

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
  // The pool slot itself is handed out by nextRingID("buf_pool", ...); this
  // map lets that slot index resolve to wherever sclang really put the buffer,
  // instead of assuming a fixed absolute bufnum range.
  std::unordered_map<int, int> envBufIdMap;

  // Synchronization for multi-threaded OSC listeners
  mutable std::mutex managerMutex;

  cvglUDPServer *m_udp = nullptr;

public:
  SuperColliderManager();

  void setUDP(cvglUDPServer *udp)
  {
    m_udp = udp;
  }
  
  // Call this on startup to sync state with scsynth (e.g., after a reboot).
  void init();

  void reset();

  /**
   * Get the next available Node ID using a simple incrementer.
   * In a production system, you might use a Free List (stack) instead.
   */
  int getNextId();

  /**
   * Allocate a Buffer ID and link it to an owning Node ID.
   * When the Node dies (onNodeEnd), this Buffer ID is automatically released.
   */
  int allocBuffer(int ownerNodeID);

  /**
   * Get (or create) a persistent ID associated with a unique name string.
   * key: Name of the synth.
   * Returns: {id, isNew}. If isNew is true, the caller should spawn the synth.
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
   * Register a new synth node so the Janitor can track it.
   */
  void registerNode(int id, const std::string &type, int durationMs);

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
   * The Janitor: Run this once per video frame (e.g., 30/60 FPS).
   * Cleans up metadata for nodes that missed their /n_end packet (UDP loss).
   */
  void runJanitor();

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

  size_t getActiveNodeCount() const;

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