#include "cvglUDPServer.hpp"

#include <chrono>

using namespace std;

// Independent of any send socket: the listener works with no destinations configured. Larger
// than any UDP datagram.
static constexpr size_t kReceiveBufSize = 65536;

bool cvglUDPServer::openDestination(const std::string &name, const std::string &ip, int port)
{
  if (m_destinations.count(name))
  {
    std::cerr << "openDestination: \"" << name << "\" is already open" << std::endl;
    return false;
  }
  if (port <= 0)
    return false;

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
    std::cerr << "openDestination \"" << name << "\" getaddrinfo(" << ip
              << "): " << gai_strerror(err) << std::endl;
    return false;
  }

  int sockfd = -1;
  for (rp = result; rp != NULL; rp = rp->ai_next)
  {
    sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sockfd == -1)
      continue;

    // connect() is the point of this: it pins the route in the socket so each send skips the
    // lookup an unconnected sendto would repeat every call (~110us vs ~10us on loopback).
    if (connect(sockfd, rp->ai_addr, rp->ai_addrlen) != -1)
      break;

    ::close(sockfd);
    sockfd = -1;
  }
  freeaddrinfo(result);

  if (sockfd < 0)
  {
    std::cerr << "openDestination: could not connect \"" << name << "\" to " << ip << ":" << port
              << std::endl;
    return false;
  }

  int sndbuf = 4 * 1024 * 1024; // 4MB for high-res/high-fps data
  setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

  auto dest = std::make_unique<Destination>();
  dest->fd = sockfd;
  dest->ip = ip;
  dest->port = port;
  m_destinations[name] = std::move(dest);
  cout << "destination \"" << name << "\" connected to " << ip << ":" << port << " on socket "
       << sockfd << endl;
  return true;
}

bool cvglUDPServer::hasDestination(const std::string &name) const
{
  return m_destinations.count(name) > 0;
}

bool cvglUDPServer::destinationAddress(const std::string &name, std::string &ip, int &port) const
{
  auto it = m_destinations.find(name);
  if (it == m_destinations.end())
    return false;
  ip = it->second->ip;
  port = it->second->port;
  return true;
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

void cvglUDPServer::init(int receivePort)
{
  m_recv_port = receivePort;
  openReceiveSocket();
}

cvglUDPServer::cvglUDPServer()
{
}

cvglUDPServer::~cvglUDPServer()
{
  cvglUDPServer::close();

  for (auto &[name, dest] : m_destinations)
    if (dest->fd > -1)
      ::close(dest->fd);
  m_destinations.clear();

  if (m_recv_fd > -1)
    ::close(m_recv_fd);
  m_recv_fd = -1;
}

void cvglUDPServer::sendBundleToDestination(const std::string &name, const MapOSC &b)
{
  size_t len = b.getSerializedSizeInBytes();
  if (len < 9)
    return;

  std::vector<char> buf(len);
  b.serializeIntoBuffer(buf.data(), len);
  sendRawBufferToDestination(name, buf.data(), len);
}

void cvglUDPServer::sendRawBufferToDestination(const std::string &name, const char *data,
                                               size_t size)
{
  if (size == 0)
    return;

  auto it = m_destinations.find(name);
  if (it == m_destinations.end())
    return;
  Destination &d = *it->second;

  ssize_t sent = send(d.fd, data, size, 0);

  const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
  const int64_t quietNs = 5000000000LL; // 5s error-free before calling it recovered

  if (sent < 0)
  {
    // A connected UDP socket surfaces ICMP port-unreachable as ECONNREFUSED, which is how we
    // learn the peer went away. Say it once, not per message.
    d.lastErrorNs = nowNs;
    if (!d.warnedUnreachable.exchange(true))
    {
      std::cerr << "\033[1;33m[cvglUDPServer] destination \"" << name << "\" not reachable at "
                << d.ip << ":" << d.port << " (" << strerror(errno)
                << "). Messages are being dropped until it returns.\033[0m" << std::endl;
    }
  }
  else if (d.warnedUnreachable && (nowNs - d.lastErrorNs) > quietNs)
  {
    // NOT simply "sent >= 0". The ICMP error arrives asynchronously, is queued on the socket,
    // and is delivered to the NEXT send and then cleared -- so against a dead port the calls
    // alternate fail/succeed, and treating any success as recovery flaps this message once per
    // pair. Only a sustained error-free period is evidence the peer actually came back.
    d.warnedUnreachable = false;
    cout << "\033[1;32m[cvglUDPServer] destination \"" << name << "\" reachable again.\033[0m"
         << endl;
  }
}

void cvglUDPServer::sendBundleFromListenerToDestination(const std::string &name, const MapOSC &b)
{
  auto it = m_destinations.find(name);
  if (it == m_destinations.end())
    return;

  size_t len = b.getSerializedSizeInBytes();
  std::vector<char> buf(len);
  b.serializeIntoBuffer(buf.data(), len);

  sendRawBufferFromListenerTo(buf.data(), len, it->second->ip, it->second->port);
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

  if (m_recv_fd < 0)
  {
    printf("no open port!\n");
    return;
  }

  // struct sockaddr_in from;
  //  socklen_t fromlen = sizeof(from);

  printf("starting loop (buffersize %zu)\n", kReceiveBufSize);

  // Use heap allocation for large buffers to avoid stack overflow
  std::vector<char> buf(kReceiveBufSize);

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

      size_t read = recvfrom(m_recv_fd, buf.data(), kReceiveBufSize, 0, NULL, NULL);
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
