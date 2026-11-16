
#pragma once

#include <atomic>
#include <fstream>
#include <functional>
#include <iostream>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
// #include "OdotBundle.hpp"
#include "MapOSC.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

class cvglUDPServer
{
public:
  cvglUDPServer();
  ~cvglUDPServer();

  // Binds the receive socket. Destinations are opened separately, any number of them, before
  // start().
  void init(int receivePort);
  void loop();
  void start();
  void close();

  /**
   * Opens a named destination: one persistent socket CONNECTED to ip:port. Worth doing
   * explicitly: an unconnected sendto() re-resolves the route on every call, which measures
   * ~110us/send on loopback versus ~10us on a connected socket that is reused. Reuse alone only
   * gets to ~82us -- both properties are needed. Returns false (and says why) if it could not
   * be opened. Call before start(); the table is not locked afterwards.
   */
  bool openDestination(const std::string &name, const std::string &ip, int port);
  bool hasDestination(const std::string &name) const;
  bool destinationAddress(const std::string &name, std::string &ip, int &port) const;

  // Fire-and-forget over the destination's connected socket; a name not open is a no-op.
  void sendBundleToDestination(const std::string &name, const MapOSC &b);
  void sendRawBufferToDestination(const std::string &name, const char *data, size_t size);

  /**
   * Sends from the LISTENER socket. Use this for any message whose reply must come back to us:
   * scsynth and sclang reply to the source address of the request, and the listener socket is
   * the only one we read. The ToDestination form looks the address up by name (no-op if not
   * open); the To form takes an explicit dotted-quad address.
   */
  void sendBundleFromListenerToDestination(const std::string &name, const MapOSC &b);
  void sendBundleFromListenerTo(const MapOSC &b, const std::string &ip, int port);
  void sendRawBufferFromListenerTo(const char *data, size_t size, const std::string &ip, int port);

  // Called on the listener thread for every bundle received. Set before start().
  void setReceiveCallback(std::function<void(MapOSC &)> callback)
  {
    m_receive_callback = std::move(callback);
  }

private:
  std::function<void(MapOSC &)> m_receive_callback;
  void openReceiveSocket();

  struct Destination
  {
    int fd = -1;
    std::string ip;
    int port = -1;
    std::atomic<bool> warnedUnreachable{false};
    std::atomic<int64_t> lastErrorNs{0};
  };
  std::map<std::string, std::unique_ptr<Destination>> m_destinations;

  int m_recv_fd = -1;
  int m_recv_port = 8888;

  bool m_closing = false;

  std::thread m_listenLoop;

  std::mutex m_mutex;
  // OdotBundle m_state_bundle;

};
