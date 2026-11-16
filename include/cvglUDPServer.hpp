
#pragma once

#include <fstream>
#include <functional>
#include <iostream>

#include <mutex>
#include <string>
#include <thread>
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
  cvglUDPServer(int receivePort, int sendPort, std::string sendIP);

  ~cvglUDPServer();

  void init(int receivePort, int sendPort, std::string sendIP);
  void loop();
  void start();
  void close();

  void sendBundle(const MapOSC &b);
  void sendBundleTo(const MapOSC &b, const std::string &ip, int port);
  void sendBundleFromListener(const MapOSC &b);

  /**
   * Sends from the LISTENER socket to an explicit address. Use this for any
   * message whose reply must come back to us: scsynth replies to the source
   * address of the request, and the listener socket is the only one we read.
   */
  void sendBundleFromListenerTo(const MapOSC &b, const std::string &ip, int port);
  void sendRawBuffer(const char *data, size_t size);
  void sendRawBufferTo(const char *data, size_t size, const std::string &ip, int port);

  /**
   * Opens a persistent socket CONNECTED to scsynth. Worth doing explicitly:
   * an unconnected sendto() re-resolves the route on every call, which
   * measures ~110us/send on loopback versus ~10us on a connected socket that
   * is reused. Reuse alone only gets to ~82us -- both properties are needed.
   *
   * scsynth is a different destination from the general send socket (which is
   * connected to sclang/Max), so it needs its own.
   */
  void openSCSendSocket(const std::string &ip, int port);

  /**
   * Sends to scsynth over the persistent connected socket. Fire-and-forget
   * traffic only (/s_new, /n_set, /b_setn). Anything expecting a reply must go
   * through sendRawBufferFromListenerTo instead -- scsynth replies to the
   * source address, and the listener socket is the only one we read.
   */
  void sendRawBufferToSC(const char *data, size_t size);
  void sendRawBufferFromListenerTo(const char *data, size_t size, const std::string &ip, int port);

  // Called on the listener thread for every bundle received. Set before start().
  void setReceiveCallback(std::function<void(MapOSC &)> callback)
  {
    m_receive_callback = std::move(callback);
  }

  // What the listener thread calls. A subclass that overrides it receives the bundle itself and
  // the callback is not used.
  virtual void receivedBundle(MapOSC &b)
  {
    if (m_receive_callback)
      m_receive_callback(b);
  }

private:
  std::function<void(MapOSC &)> m_receive_callback;
  void openSendSocket();
  void resizeSendBuffer();
  void openReceiveSocket();

  // Persistent connected socket for scsynth. Kept separate from m_fd, which is
  // connected to the general destination.
  int m_sc_fd = -1;
  std::string m_sc_send_ip = "127.0.0.1";
  int m_sc_send_port = -1;
  bool m_warnedSCUnreachable = false;
  int64_t m_lastSCSendErrorNs = 0;

  struct addrinfo m_send_addr, m_recv_addr;

  int m_fd = -1;
  int m_send_port = 7777;
  std::string m_send_ip_addr = "127.0.0.1";
  size_t m_max_buf_size = 0;

  int m_recv_fd = -1;
  int m_recv_port = 8888;

  bool m_closing = false;

  std::thread m_listenLoop;

  std::mutex m_mutex;
  // OdotBundle m_state_bundle;

  std::vector<char> m_overflowMessage;
};
