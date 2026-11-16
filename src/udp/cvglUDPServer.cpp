#include "cvglUDPServer.hpp"

#include <chrono>

using namespace std;

void cvglUDPServer::openSendSocket()
{
  struct addrinfo hints;
  struct addrinfo *result, *rp;
  int sockfd = -1;
  char buf[INET_ADDRSTRLEN];

  if (m_fd >= 0)
  {
    cout << "udpsend: already connected" << endl;
    return;
  }

  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_family = AF_UNSPEC; // could be ipv6 also
  hints.ai_socktype = SOCK_DGRAM;

  char portStr[100];
  sprintf(portStr, "%d", m_send_port);

  int s = getaddrinfo(m_send_ip_addr.c_str(), portStr, &hints, &result);
  if (s != 0)
  {
    fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(s));
    return;
  }

  for (rp = result; rp != NULL; rp = rp->ai_next)
  {
    void *addr;
    char *ipver;

    // get the pointer to the address itself,
    // different fields in IPv4 and IPv6:
    if (rp->ai_family == AF_INET)
    { // IPv4
      struct sockaddr_in *ipv4 = (struct sockaddr_in *)rp->ai_addr;
      addr = &(ipv4->sin_addr);
      ipver = (char *)"IPv4";
    }
    else
    { // IPv6
      struct sockaddr_in6 *ipv6 = (struct sockaddr_in6 *)rp->ai_addr;
      addr = &(ipv6->sin6_addr);
      ipver = (char *)"IPv6";
    }

    // convert the IP to a string and print it:
    inet_ntop(rp->ai_family, addr, buf, sizeof buf);
    printf(" Send %s: %s\n  Send Port: %s \n", ipver, buf, portStr);

    sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sockfd == -1)
      continue;

    if (connect(sockfd, rp->ai_addr, rp->ai_addrlen) != -1)
      break;

    ::close(sockfd);
  }

  if (rp == NULL)
  {
    cout << "Could not connect" << endl;
    return;
  }

  freeaddrinfo(result);
  m_fd = sockfd;

  cout << "connected! on socket " << m_fd << endl;

  MapOSC overflowMessage;

  overflowMessage["/error"].appendValue("send buffer exceeded max size");

  m_overflowMessage.resize(overflowMessage.getSerializedSizeInBytes());

  overflowMessage.serializeIntoBuffer(m_overflowMessage.data(), m_overflowMessage.size());
}

void cvglUDPServer::openReceiveSocket()
{
  struct addrinfo hints;
  struct addrinfo *result, *rp;
  int sockfd = -1;
  char buf[INET_ADDRSTRLEN];

  if (m_recv_fd >= 0)
  {
    cout << "udpsend: already connected" << endl;
    return;
  }

  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_family = AF_UNSPEC; // could be ipv6 also
  hints.ai_socktype = SOCK_DGRAM;

  char portStr[100];
  sprintf(portStr, "%d", m_recv_port);

  int s = getaddrinfo("0.0.0.0", portStr, &hints, &result);
  if (s != 0)
  {
    fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(s));
    return;
  }

  for (rp = result; rp != NULL; rp = rp->ai_next)
  {
    void *addr;
    char *ipver;

    // get the pointer to the address itself,
    // different fields in IPv4 and IPv6:
    if (rp->ai_family == AF_INET)
    { // IPv4
      struct sockaddr_in *ipv4 = (struct sockaddr_in *)rp->ai_addr;
      addr = &(ipv4->sin_addr);
      ipver = (char *)"IPv4";
    }
    else
    { // IPv6
      struct sockaddr_in6 *ipv6 = (struct sockaddr_in6 *)rp->ai_addr;
      addr = &(ipv6->sin6_addr);
      ipver = (char *)"IPv6";
    }

    // convert the IP to a string and print it:
    inet_ntop(rp->ai_family, addr, buf, sizeof buf);
    printf("  Receive %s: %s\n  Receive Port: %s \n", ipver, buf, portStr);

    sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sockfd == -1)
      continue;

    int optval = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));

    if (::bind(sockfd, rp->ai_addr, rp->ai_addrlen) != -1)
      break;

    ::close(sockfd);
  }

  if (rp == NULL)
  {
    cout << "Could not connect" << endl;
    return;
  }

  freeaddrinfo(result);
  m_recv_fd = sockfd;

  cout << "receiving on socket " << m_recv_fd << endl;
}

void cvglUDPServer::resizeSendBuffer()
{

  int res = 0;
  socklen_t optlen = sizeof(int);
  int val = 0;

  getsockopt(m_fd, SOL_SOCKET, SO_SNDBUF, &val, &optlen);
  if (res == -1)
    printf("Error getsockopt one");
  else
    printf("send buffer size = %d\n", val);

  int new_size = 4 * 1024 * 1024; // 4MB buffer for high-res/high-fps data
  setsockopt(m_fd, SOL_SOCKET, SO_SNDBUF, &new_size, sizeof(new_size));
  getsockopt(m_fd, SOL_SOCKET, SO_SNDBUF, &val, &optlen);
  if (res == -1)
    printf("Error getsockopt one");
  else
    printf("send buffer size = %d\n", val);

  m_max_buf_size = val;
}

cvglUDPServer::cvglUDPServer()
{
}

void cvglUDPServer::init(int receivePort, int sendPort, std::string sendIP)
{
  m_recv_port = receivePort;
  m_send_port = sendPort;
  m_send_ip_addr = sendIP;

  openSendSocket();
  resizeSendBuffer();
  openReceiveSocket();
}

cvglUDPServer::cvglUDPServer(int receivePort, int sendPort, std::string sendIP)
    : m_recv_port(receivePort), m_send_port(sendPort), m_send_ip_addr(sendIP)
{

  openSendSocket();
  resizeSendBuffer();
  openReceiveSocket();

  start();
}

cvglUDPServer::~cvglUDPServer()
{
  cout << "closing socket " << m_fd << endl;

  cvglUDPServer::close();

  if (m_fd > -1)
    ::close(m_fd);

  if (m_recv_fd > -1)
    ::close(m_recv_fd);

  if (m_sc_fd > -1)
    ::close(m_sc_fd);

  m_fd = -1;
  m_recv_fd = -1;
  m_sc_fd = -1;
}

void cvglUDPServer::sendBundle(const MapOSC &b)
{
  if (m_fd < 0)
    return;

  size_t len = b.getSerializedSizeInBytes();
  if (len < 9)
    return;

  // char buf[len];
  std::vector<char> buf(len);
  /*
  char *buf = NULL;
  buf = (char *)malloc(len);
  */
  b.serializeIntoBuffer(buf.data(), len);

  ssize_t sentbytes = send(m_fd, buf.data(), len, 0);
  if (sentbytes < 0)
  {
    send(m_fd, m_overflowMessage.data(), m_overflowMessage.size(), 0);
    //        cout << "failed to send " << len << " returned: " << sentbytes << " errno " <<
    //        strerror(errno) << endl;
  }

  // free(buf);
  // buf = NULL;

  /*
  t_osc_bundle_s *serialized = b.getBundle();

  ssize_t sentbytes = send(m_fd, osc_bundle_s_getPtr(serialized),
  (size_t)osc_bundle_s_getLen(serialized), 0); if( sentbytes < 0 )
  {
    // cout << "failed to send " << serialized.getLen() << " returned: " << sentbytes << " errno "
  << strerror(errno) << endl;
  }

  osc_bundle_s_deepFree(serialized);
  */
}

void cvglUDPServer::sendRawBuffer(const char *data, size_t size)
{
  if (size > 0 && m_fd != -1)
  {
    // Use send() because m_fd is already connected to the destination.
    // Using sendto() with an address on a connected socket causes EISCONN.
    ssize_t sentbytes = send(m_fd, data, size, 0);
    if (sentbytes < 0)
    {
      perror("cvglUDPServer::sendRawBuffer send");
    }
  }
}

void cvglUDPServer::sendBundleTo(const MapOSC &b, const std::string &ip, int port)
{
  // 1. Create a temporary socket for this ad-hoc send
  // (In a high-performance scenario, we'd cache this, but for occasional SC events it's fine)
  int sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (sock < 0)
  {
    perror("cvglUDPServer::sendBundleTo socket");
    return;
  }

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) <= 0)
  {
    std::cerr << "Invalid address for sendBundleTo: " << ip << std::endl;
    ::close(sock);
    return;
  }
  size_t len = b.getSerializedSizeInBytes();
  std::vector<char> buf(len);
  b.serializeIntoBuffer(buf.data(), len);

  sendto(sock, buf.data(), len, 0, (struct sockaddr *)&addr, sizeof(addr));

  ::close(sock);
}

void cvglUDPServer::sendBundleFromListener(const MapOSC &b)
{
  size_t len = b.getSerializedSizeInBytes();
  std::vector<char> buf(len);
  b.serializeIntoBuffer(buf.data(), len);

  sendRawBufferFromListenerTo(buf.data(), len, m_send_ip_addr, m_send_port);
}

void cvglUDPServer::sendBundleFromListenerTo(const MapOSC &b, const std::string &ip, int port)
{
  size_t len = b.getSerializedSizeInBytes();
  std::vector<char> buf(len);
  b.serializeIntoBuffer(buf.data(), len);

  sendRawBufferFromListenerTo(buf.data(), len, ip, port);
}

void cvglUDPServer::sendRawBufferFromListenerTo(const char *data, size_t size,
                                                const std::string &ip, int port)
{
  if (m_recv_fd < 0)
  {
    std::cerr << "sendRawBufferFromListenerTo: receive socket not open" << std::endl;
    return;
  }
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) <= 0)
  {
    std::cerr << "Invalid address for sendRawBufferFromListenerTo: " << ip << std::endl;
    return;
  }

  ssize_t sent = sendto(m_recv_fd, data, size, 0, (struct sockaddr *)&addr, sizeof(addr));
  if (sent < 0)
  {
    perror("cvglUDPServer::sendRawBufferFromListenerTo sendto");
  }
}

void cvglUDPServer::openSCSendSocket(const std::string &ip, int port)
{
  if (m_sc_fd > -1)
  {
    ::close(m_sc_fd);
    m_sc_fd = -1;
  }

  m_sc_send_ip = ip;
  m_sc_send_port = port;

  if (port <= 0)
    return; // no scsynth configured; nothing to open

  struct addrinfo hints;
  struct addrinfo *result, *rp;
  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_DGRAM;

  char portStr[16];
  snprintf(portStr, sizeof(portStr), "%d", port);

  int err = getaddrinfo(ip.c_str(), portStr, &hints, &result);
  if (err != 0)
  {
    std::cerr << "openSCSendSocket getaddrinfo: " << gai_strerror(err) << std::endl;
    return;
  }

  int sockfd = -1;
  for (rp = result; rp != NULL; rp = rp->ai_next)
  {
    sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sockfd == -1)
      continue;

    // connect() is the point of this: it pins the route in the socket so each
    // send skips the lookup an unconnected sendto would repeat every call.
    if (connect(sockfd, rp->ai_addr, rp->ai_addrlen) != -1)
      break;

    ::close(sockfd);
    sockfd = -1;
  }
  freeaddrinfo(result);

  if (sockfd < 0)
  {
    std::cerr << "openSCSendSocket: could not connect to " << ip << ":" << port << std::endl;
    return;
  }

  int sndbuf = 4 * 1024 * 1024;
  setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

  m_sc_fd = sockfd;
  m_warnedSCUnreachable = false;
  cout << "scsynth send socket connected to " << ip << ":" << port << " on socket " << m_sc_fd
       << endl;
}

void cvglUDPServer::sendRawBufferToSC(const char *data, size_t size)
{
  if (size == 0)
    return;

  if (m_sc_fd < 0)
  {
    // Socket never opened (or failed): fall back so behaviour degrades rather
    // than going silent.
    sendRawBufferTo(data, size, m_sc_send_ip, m_sc_send_port);
    return;
  }

  ssize_t sent = send(m_sc_fd, data, size, 0);

  const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
  const int64_t quietNs = 5000000000LL; // 5s error-free before calling it recovered

  if (sent < 0)
  {
    // A connected UDP socket surfaces ICMP port-unreachable as ECONNREFUSED,
    // which is how we learn scsynth went away. Say it once, not per message.
    m_lastSCSendErrorNs = nowNs;
    if (!m_warnedSCUnreachable)
    {
      m_warnedSCUnreachable = true;
      std::cerr << "\033[1;33m[cvglUDPServer] scsynth not reachable at " << m_sc_send_ip << ":"
                << m_sc_send_port << " (" << strerror(errno)
                << "). Messages are being dropped until it returns.\033[0m" << std::endl;
    }
  }
  else if (m_warnedSCUnreachable && (nowNs - m_lastSCSendErrorNs) > quietNs)
  {
    // NOT simply "sent >= 0". The ICMP error arrives asynchronously, is queued
    // on the socket, and is delivered to the NEXT send and then cleared -- so
    // against a dead port the calls alternate fail/succeed, and treating any
    // success as recovery flaps this message once per pair. Only a sustained
    // error-free period is evidence the peer actually came back.
    m_warnedSCUnreachable = false;
    cout << "\033[1;32m[cvglUDPServer] scsynth reachable again.\033[0m" << endl;
  }
}

void cvglUDPServer::sendRawBufferTo(const char *data, size_t size, const std::string &ip, int port)
{
  if (size == 0)
    return;

  int sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (sock < 0)
  {
    perror("cvglUDPServer::sendRawBufferTo socket");
    return;
  }

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) <= 0)
  {
    std::cerr << "Invalid address for sendRawBufferTo: " << ip << std::endl;
    ::close(sock);
    return;
  }

  ssize_t sent = sendto(sock, data, size, 0, (struct sockaddr *)&addr, sizeof(addr));
  if (sent < 0)
  {
    perror("cvglUDPServer::sendRawBufferTo sendto");
  }

  ::close(sock);
}

void cvglUDPServer::start()
{
  /*
      std::ifstream readFile;
      readFile.open ( "cvglThreadlog.txt" );

      std::string str;
      while (std::getline(readFile, str)) {
          // output the line
          std::cout << "reading : " << str << std::endl;
          pthread_cancel(str);
          // now we loop back and get the next line in 'str'
      }
      readFile.close();

      */
  m_listenLoop = std::thread(&cvglUDPServer::loop, this);
  cout << "started loop thread id " << m_listenLoop.native_handle() << endl;

  /*
      std::ofstream writeFile;
      writeFile.open ( "cvglThreadlog.txt" );

      writeFile << m_listenLoop.native_handle() << "\n";
      writeFile.close();
    */
}

void cvglUDPServer::close()
{
  cout << "stoping " << endl;

  m_closing = true;

  if (m_listenLoop.joinable())
    m_listenLoop.join();

  cout << "stopped " << endl;
}

void cvglUDPServer::loop()
{

  if (m_recv_fd < 0 || m_max_buf_size == 0)
  {
    printf("no open port!\n");
    return;
  }

  // struct sockaddr_in from;
  //  socklen_t fromlen = sizeof(from);

  printf("starting loop (buffersize %ld)\n", m_max_buf_size);

  // Use heap allocation for large buffers to avoid stack overflow
  std::vector<char> buf(m_max_buf_size);

  fd_set readfds;
  struct timeval timeout;
  timeout.tv_sec = 0;
  timeout.tv_usec = 1000;

  int selectN = m_recv_fd + 1;

  while (!m_closing && m_recv_fd > -1)
  {

    FD_ZERO(&readfds);
    FD_SET(m_recv_fd, &readfds);

    if (select(selectN, &readfds, NULL, NULL, &timeout))
    {
      /*
      if( FD_ISSET(m_recv_fd, &readfds) )
          cout << "set selected" << endl;
      */

      size_t read = recvfrom(m_recv_fd, buf.data(), m_max_buf_size, 0, NULL, NULL);
      // cout << " read " << read << endl;

      if (read)
      {
        /*
                        for( size_t i = 0; i < read; ++i )
                        {

                            printf("%c[%ld] ", (buf[i] == '\0' ? '_' : buf[i]), i);
                        }

                        cout << endl;
        */
        MapOSC o;
        o.inputOSC(read, buf.data());
        if (m_receive_callback)
          m_receive_callback(o);
      }
    }
  }

  printf("exited loop\n");
}
