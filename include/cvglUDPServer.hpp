
#pragma once

#include <fstream>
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
  void sendRawBufferFromListenerTo(const char *data, size_t size, const std::string &ip, int port);

  virtual void receivedBundle(MapOSC &b)
  {
  }

private:
  void openSendSocket();
  void resizeSendBuffer();
  void openReceiveSocket();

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
