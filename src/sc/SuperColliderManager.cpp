#include "SuperColliderManager.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include "cvglUDPServer.hpp"

SuperColliderManager::SuperColliderManager()
{
  // Allocate map for ids [m_minId, m_maxId] -> size is (max - min) + 1
  // Shifting to m_minId to avoid collision with static IDs (2000-3xxx)
  idAllocationMap.resize((m_maxId - m_minId) + 1, false);
  
  currentId = m_minId;

  // Allocate map for buffers [512, 1023] -> size is 512
  // We use this range to avoid conflicts with default SC buffers (1024 total)
  // while checking if we can use the upper half.
  bufferAllocationMap.resize((m_maxBufferId - m_minBufferId) + 1, false);
  currentBufferId = m_minBufferId;

}

void SuperColliderManager::init()
{
  if (m_udp)
  {
    MapOSC bundle;
    bundle.setTimetag(OSC_TIME_IMMEDIATE);
    bundle.addMessage("/notify", 1);
    bundle.addMessage("/getBuffers", 1);
    m_udp->sendBundleFromListener(bundle);
    // note, could also request a full state dump on startup, 
    // but for now we just request buffers and require triggering a reset if we want to sync state.
  }
}

void SuperColliderManager::reset()
{
  // Cleanup local state first
  clearAllNodes();

  if (m_udp)
  {
    MapOSC bundle;
    bundle.setTimetag(OSC_TIME_IMMEDIATE);
    bundle.addMessage("/notify", 1);
    bundle.addMessage("/g_freeAll", 1);
    m_udp->sendBundleFromListener(bundle);
    // sending from listener port for sc to know where to send replies
  }
}

int SuperColliderManager::getNextId()
{
  std::lock_guard<std::mutex> lock(managerMutex);
  int startId = currentId;
  int attempts = 0;
  // Safety break to prevent infinite loops if 100% full
  int maxAttempts = idAllocationMap.size();

  // Simple rollover search
  while (idAllocationMap[currentId - m_minId])
  {
    currentId++;
    if (currentId > m_maxId)
      currentId = m_minId;

    attempts++;
    if (attempts >= maxAttempts)
    {
      std::cerr << "[SuperColliderManager] FATAL: ID Pool 100% Full! Returning valid ID but "
                   "collision imminent."
                << std::endl;
      break;
    }
  }

  // Found free spot (or forced)
  idAllocationMap[currentId - m_minId] = true;
  int allocatedId = currentId;

  // Advance for next call
  currentId++;
  if (currentId > m_maxId)
    currentId = m_minId;

  return allocatedId;
}

std::pair<int, bool> SuperColliderManager::getPersistentID(const std::string &key, bool createIfMissing)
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
  int id = getNextId();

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

    // Also remove from active tracking if present (though persistent nodes usually aren't there)
    activeNodes.erase(id);

    // std::cout << "[SuperColliderManager] Cleared persistent ID for " << key << " (" << id << ")" << std::endl;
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

void SuperColliderManager::registerNode(int id, const std::string &type, int durationMs)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  //std::cout << "[SC Job] Registered Node " << id << " (" << type << ") for " << durationMs << "ms" << std::endl;
  activeNodes[id] = {id, type, std::chrono::steady_clock::now(),
                     std::chrono::milliseconds(durationMs)};
}

void SuperColliderManager::onNodeEnd(int id)
{
  std::lock_guard<std::mutex> lock(managerMutex);

  if (id < m_minId || id > m_maxId)
    return;

  // 1. Remove from active janitor list (if it was ephemeral)
  activeNodes.erase(id);

  // 2. Check if this was a persistent node (reverse lookup)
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

void SuperColliderManager::runJanitor()
{
  auto now = std::chrono::steady_clock::now();
  // Allow a 500ms safety buffer before assuming a packet was lost
  auto safetyBuffer = std::chrono::milliseconds(500);

  std::vector<int> expiredIds;

  {
    std::lock_guard<std::mutex> lock(managerMutex);
    for (const auto &pair : activeNodes)
    {
      if (now > (pair.second.startTime + pair.second.expectedDuration + safetyBuffer))
      {
        expiredIds.push_back(pair.first);
      }
    }
  }

  for (int id : expiredIds)
  {
    // onNodeEnd handles removing from activeNodes, freeing ID, and freeing resources
    // It locks internally, so we are safe (and no deadlock since we released lock above)
    onNodeEnd(id);
  }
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
  //bundle.print(); // Debug removed

  // Handle SC server reset notification
  if (bundle.addressExists("/sc/reset"))
  {
    /*
    const auto &args = bundle.getMap().at("/sc/reset");
    int newPort = m_sc_port;
    if (args.size() > 0 && args[0].typetag() == 'i')
    {
       newPort = args[0].getInt();
       setSCAddress(m_sc_ip, newPort);
    }
    std::cout << "[SuperColliderManager] Received /sc/reset (port " << newPort << ") - Resetting state and re-registering." << std::endl;
    */
    reset();
  }

  // Inspect input for SuperCollider notifications
  if (bundle.addressExists("/n_end"))
  {
    const auto &args = bundle.getMap().at("/n_end");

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
        // Don't lock here! onNodeEnd handles its own locking.
        onNodeEnd(nodeID);
      }
    }
  }
  
  if (bundle.addressExists("/n_go"))
  {
      const auto &args = bundle.getMap().at("/n_go");
      if (args.size() > 0) {
           int nodeID = args[0].getInt();
           // Mark as active? Or just log? 
           // For now, if it's in our dynamic range, we ensure it's marked used.
           // If it's static (2000), we just ignore it as it's outside our pool.
           // std::cout << "[SuperColliderManager] /n_go detected for Node " << nodeID << std::endl;
      }
  }

  if (bundle.addressExists("/sampleMap"))
  {
    const auto &args = bundle.getMap().at("/sampleMap");
    if (args.size() >= 2)
    {
      std::string bufName = args[0].get<std::string>();
      int bufId = args[1].getInt();
      std::lock_guard<std::mutex> lock(managerMutex);
      bufferNameMap[bufName] = bufId;

      auto pos = std::lower_bound(bufferIndexMap.begin(), bufferIndexMap.end(), bufId);
      bufferIndexMap.insert(pos, bufId);

      //std::cout << "[SuperColliderManager] Registered buffer name '" << bufName << "' with ID " << bufId << std::endl;
    }
  }

  if (bundle.addressExists("/envBufMap"))
  {
    const auto &args = bundle.getMap().at("/envBufMap");
    if (args.size() >= 2)
    {
      int index = args[0].getInt();
      int bufId = args[1].getInt();
      std::lock_guard<std::mutex> lock(managerMutex);
      envBufIdMap[index] = bufId;

      //std::cout << "[SuperColliderManager] Registered env buffer slot " << index << " -> bufnum " << bufId << std::endl;
    }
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

size_t SuperColliderManager::getActiveNodeCount() const
{
  std::lock_guard<std::mutex> lock(managerMutex);
  return activeNodes.size();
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
  freeAllMsg.addMessage("/g_freeAll", groupID);

  std::vector<char> buffer(freeAllMsg.getSerializedSizeInBytes());
  freeAllMsg.serializeIntoBuffer(buffer.data(), buffer.size());
  return buffer;
}

void SuperColliderManager::clearAllNodes()
{
  std::lock_guard<std::mutex> lock(managerMutex);
  
  // Reset all tracking state
  activeNodes.clear();
  persistentNodes.clear();
  nodeResources.clear();
  
  bufferNameMap.clear();
  envBufIdMap.clear();

  // Reset allocation maps
  std::fill(idAllocationMap.begin(), idAllocationMap.end(), false);
  std::fill(bufferAllocationMap.begin(), bufferAllocationMap.end(), false);
  
  // Reset counters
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