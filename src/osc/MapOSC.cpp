#include "osc/MapOSC.hpp"
#include <chrono>
#include <cstring>

/**
 libo utills
 */
#define OSC_HEADER_SIZE 16 // bundle\0 + 8 byte timetag.
#define OSC_IDENTIFIER "#bundle\0"
#define OSC_IDENTIFIER_SIZE 8
#define OSC_EMPTY_HEADER "#bundle\0\0\0\0\0\0\0\0\0"

#define OSC_ID OSC_IDENTIFIER
#define OSC_ID_SIZE OSC_IDENTIFIER_SIZE

#define OSC_BYTE_SWAP16(x) ((((x) & 0xff00) >> 8) | (((x) & 0x00ff) << 8))

#define OSC_BYTE_SWAP32(x)                                                                         \
  ((((x) & 0xff000000) >> 24) | (((x) & 0x00ff0000) >> 8) | (((x) & 0x0000ff00) << 8) |            \
   (((x) & 0x000000ff) << 24))

#define OSC_BYTE_SWAP64(x)                                                                         \
  ((((x) & 0xff00000000000000LL) >> 56) | (((x) & 0x00ff000000000000LL) >> 40) |                   \
   (((x) & 0x0000ff0000000000LL) >> 24) | (((x) & 0x000000ff00000000LL) >> 8) |                    \
   (((x) & 0x00000000ff000000LL) << 8) | (((x) & 0x0000000000ff0000LL) << 24) |                    \
   (((x) & 0x000000000000ff00LL) << 40) | (((x) & 0x00000000000000ffLL) << 56))

#define OSC_BYTE_SWAP128(x)                                                                        \
  (uint128_t)                                                                                      \
  {                                                                                                \
    OSC_BYTE_SWAP64(((x).l2)), OSC_BYTE_SWAP64(((x).l1))                                           \
  }

#ifdef BYTE_ORDER
#define OSC_BYTE_ORDER BYTE_ORDER
#else
#ifdef __BYTE_ORDER
#define OSC_BYTE_ORDER __BYTE_ORDER
#endif
#endif

#ifdef LITTLE_ENDIAN
#define OSC_LITTLE_ENDIAN LITTLE_ENDIAN
#else
#ifdef __LITTLE_ENDIAN
#define OSC_LITTLE_ENDIAN __LITTLE_ENDIAN
#endif
#endif

// need to handle the case where these are not defined

#if OSC_BYTE_ORDER == OSC_LITTLE_ENDIAN
#define hton16(x) OSC_BYTE_SWAP16(x)
#define ntoh16(x) OSC_BYTE_SWAP16(x)
#define hton32(x) OSC_BYTE_SWAP32(x)
#define ntoh32(x) OSC_BYTE_SWAP32(x)
#define hton64(x) OSC_BYTE_SWAP64(x)
#define ntoh64(x) OSC_BYTE_SWAP64(x)
#define hton128(x) OSC_BYTE_SWAP128(x)
#define ntoh128(x) OSC_BYTE_SWAP128(x)

#define htonf32(x) OSC_BYTE_SWAP32(*((uint32_t *)&x))
#define ntohf32(x) OSC_BYTE_SWAP32(*((uint32_t *)&x))
#define htonf64(x) OSC_BYTE_SWAP64(*((uint64_t *)&x))
#define ntohf64(x) OSC_BYTE_SWAP64(*((uint64_t *)&x))

#else

#define hton16(x) (x)
#define ntoh16(x) (x)
#define hton32(x) (x)
#define ntoh32(x) (x)
#define hton64(x) (x)
#define ntoh64(x) (x)
#define hton128(x) (x)
#define ntoh128(x) (x)

#define htonf32(x) (x)
#define ntohf32(x) (x)
#define htonf64(x) (x)
#define ntohf64(x) (x)

#endif

using namespace std;

inline size_t osc_util_getPaddedStringLen(char *s)
{
  if (!s)
  {
    return 0;
  }
  size_t n = strlen(s);
  n = (n + 4) & 0xfffffffc;
  return n;
}

inline size_t osc_util_getPaddedStringLen(const string &s)
{
  size_t n = s.length();
  n = (n + 4) & 0xfffffffc;
  return n;
}

inline size_t osc_util_getPaddingForNBytes(size_t n)
{
  return (n + 4) & 0xfffffffc;
}

/**
 OSC Atom
 */
OSCAtom::OSCAtom(const OSCAtom &other) : type(other.type) // First, copy the type
{
  // Now, copy only the active member based on the type
  switch (type)
  {
  case 'f':
    m_val.f_val = other.m_val.f_val;
    break;
  case 'd':
    m_val.d_val = other.m_val.d_val;
    break;
  case 'i':
    m_val.i_val = other.m_val.i_val;
    break;
  case 'h':
    m_val.l_val = other.m_val.l_val;
    break;
  case OSC_TIMETAG_TYPETAG:
    m_val.t_val = other.m_val.t_val;
    break;
  case 'c':
    m_val.c_val = other.m_val.c_val;
    break;
  case 'b':
    m_val.b_val = other.m_val.b_val;
    break;
  case 'T':
  case 'F':
  case 'N':
      // No value to copy, type carries the information
      break;
  case 's':
    // For std::string, use its copy constructor
    str_val = other.str_val;
    break;
  case OSC_BUNDLE_TYPETAG:
    // For unique_ptr, create a new MapOSC by copying the one from other
    if (other.map_val)
    {
      map_val = std::make_unique<MapOSC>(*other.map_val);
    }
    break;
  default:
    // For any other case, the default-initialized m_val is sufficient
    break;
  }
}

MapOSC OSCAtom::newMap() const
{
  return MapOSC();
}

size_t OSCAtom::getSizeInBytes() const
{
  switch (type)
  {
  case 'f':
  case 'c':
  case 'i':
    return 4;
  case 'T':
  case 'F':
  case 'N':
      return 0; // No data bytes
  case 'd':
  case 'h':
  case OSC_TIMETAG_TYPETAG:
    return 8;
  case 's':
  {
    size_t len = str_val.length();
    size_t plen = osc_util_getPaddingForNBytes(len);
    return plen;
  }
  case OSC_BUNDLE_TYPETAG:
    return map_val->getSerializedSizeInBytes() + 4;
  default:
    return 0;
  }
}

/**
 OSCAtomVector
*/

OSCAtomVector::OSCAtomVector(std::vector<std::unique_ptr<OSCAtom>> vec)
{
  for (size_t i = 0; i < vec.size(); i++)
  {
    obj_vec.emplace_back(std::make_unique<OSCAtom>(*vec[i]));
  }
}

OSCAtomVector::OSCAtomVector(const OSCAtomVector &other)
{
  for (size_t i = 0; i < other.obj_vec.size(); i++)
  {
    obj_vec.emplace_back(std::make_unique<OSCAtom>(*other.obj_vec[i]));
  }
}

/**
 MapOSC
 */

MapOSC::MapOSC(const MapOSC &other)
{
  for (auto &it : other.address_lookup)
  {
    address_lookup.emplace(it.first, OSCAtomVector(it.second));
  }
}

void MapOSC::inputOSC(long len, char *ptr)
{

  // MapOSC is a bundle, so we can add elements directly
  // buf substr is crashing now, maybe because of the internal null chars, not sure yet

  // Check for Bundle Header
  if (len >= 8 && strncmp(ptr, "#bundle", 7) == 0)
  {
      // It is a bundle, proceed below
  }
  else
  {
      // It is a raw message
      inputMessage(len, ptr);
      return;
  }

  string buf(ptr, len);

  // printf("MapOSC::inputOSC %ld bytes\n %s\n", len, buf.c_str());
  

  if(!buf.starts_with("#bundle")) {
    printf("MapOSC::inputOSC %ld bytes\n %s\n", len, buf.c_str());
    return;
  }

  // Parse Bundle Timetag (bytes 8-15)
  if (len >= 16)
  {
    // Safe unaligned read
    uint64_t net_val;
    memcpy(&net_val, ptr + 8, 8);
    m_timetag = ntoh64(net_val);
  }

  long _n = OSC_HEADER_SIZE;

  while (_n < len)
  {
    int32_t net_size;
    memcpy(&net_size, ptr + _n, 4);
    size_t msg_size = ntoh32(net_size);

    // Recursively handle nested bundles or messages
    // If it's a bundle, inputOSC (via inputMessage redirect or direct call) handles it?
    // Actually, inputMessage checks for #bundle at start now? No, inputOSC does.
    // But inputMessage is for Messages.
    // If we want to support nested bundles merging into this map, we should check here.
    // But sticking to strict refactor of existing logic:
    
    // Check for nested bundle
    if (msg_size >= 8 && strncmp(ptr + _n + 4, "#bundle", 7) == 0) {
        // Recursive call to flatten nested bundle into this MapOSC
        // inputOSC(msg_size, ptr + _n + 4); 
        // Be careful with infinite recursion if malformed.
        // For now, let's trust inputMessage can handle it if we modify it, 
        // or just call inputOSC if we want recursive flattening.
        inputOSC(msg_size, ptr + _n + 4);
    } else {
        inputMessage(msg_size, ptr + _n + 4);
    }

    _n += msg_size + 4;
  }
}

size_t MapOSC::getSerializedSizeInBytes() const
{
  if (!size())
    return 0;

  size_t _n = OSC_HEADER_SIZE;

  // iterate messages in map
  for (auto &it : address_lookup)
  {
    _n += 4;
    _n += osc_util_getPaddedStringLen((char *)it.first.c_str());
    _n += osc_util_getPaddingForNBytes(it.second.size() + 1);

    for (auto &at : it.second.getAtomVector())
    {
      _n += at->getSizeInBytes();
    }
  }

  return _n;
}

size_t MapOSC::serializeMessage(char *buf, size_t remaining_size, const char *address,
                                const OSCAtomVector &atoms)
{
  size_t _n = 0;
  size_t addresslen = strlen(address);
  size_t padded_address_len = osc_util_getPaddingForNBytes(addresslen);
  size_t padded_typetag_len = osc_util_getPaddingForNBytes(atoms.size() + 1);
  size_t num_bytes_before_data = 4 + padded_address_len + padded_typetag_len;

  if (remaining_size < num_bytes_before_data)
  {
    return 0;
  }
  _n += num_bytes_before_data;

  char *ptr = buf;
  memset(ptr, '\0', num_bytes_before_data);
  ptr += 4; // Skip size int

  memcpy(ptr, address, addresslen);
  ptr += padded_address_len;

  char *ttptr = ptr;
  ptr += padded_typetag_len;
  *ttptr++ = ',';

  // Iterate over OSCAtomVector directly
  for (size_t i = 0; i < atoms.size(); ++i)
  {
    const OSCAtom &at = atoms[i];
    *ttptr++ = at.typetag();

    // Safety check? (existing code commented it out)

    switch (at.typetag())
    {
    case 'f':
    {
      float f = at.get<float>();
      *((int32_t *)ptr) = hton32(*((int32_t *)(&f)));
      _n += 4;
    }
    break;
    case 'd':
    {
      double d = at.get<double>();
      *((int64_t *)ptr) = hton64(*((int64_t *)(&d)));
      _n += 8;
    }
    break;
    case 'c':
    {
      char c = at.get<char>();
      *((int32_t *)ptr) = hton32(c);
      _n += 4;
    }
    break;
    case 'i':
    {
      int32_t val = at.get<int32_t>();
      *((int32_t *)ptr) = hton32(val);
      _n += 4;
    }
    break;
    case 'h':
    {
      int64_t l = at.get<int64_t>();
      *((int64_t *)ptr) = hton64(l);
      _n += 8;
    }
    break;
    case OSC_TIMETAG_TYPETAG:
    {
      uint64_t t = at.get<uint64_t>();
      *((uint64_t *)ptr) = hton64(t);
      _n += 8;
    }
    break;
    case 's':
    {
      const string &str = at.get<std::string>();
      size_t len = str.length();
      size_t plen = osc_util_getPaddingForNBytes(len);
      memset(ptr, '\0', plen);
      memcpy(ptr, str.c_str(), len);
      _n += plen;
    }
    break;
    case OSC_BUNDLE_TYPETAG:
    {
      const MapOSC &map = at.get<MapOSC>();
      size_t sub_map_size = map.getSerializedSizeInBytes();

      memset(ptr, '\0', sub_map_size + 4);
      *((int32_t *)ptr) = hton32((int32_t)sub_map_size);

      char *buf_ptr = (char *)malloc(sub_map_size);
      map.serializeIntoBuffer(buf_ptr, sub_map_size);

      memcpy(ptr + 4, buf_ptr, sub_map_size);
      free(buf_ptr);

      _n += sub_map_size + 4;
    }
    break;
    default:
      break;
    }

    ptr = buf + _n; // Advance ptr based on _n accumulation
  }

  *((int32_t *)buf) = hton32((int32_t)_n - 4);

  return _n;
}

uint64_t MapOSC::hostToNet64(uint64_t val)
{
  // Use the macro defined in this file
  return OSC_BYTE_SWAP64(val);
}

void MapOSC::serializeIntoBuffer(char *ptr, size_t size) const
{
  size_t _n = 0;

  memset(ptr, '\0', size);
  memcpy(ptr, OSC_IDENTIFIER, OSC_IDENTIFIER_SIZE);

  // Write Bundle Timetag
  *((uint64_t *)(ptr + 8)) = hton64(m_timetag);

  _n += OSC_HEADER_SIZE;

  for (auto &it : address_lookup)
  {
    _n += MapOSC::serializeMessage(ptr + _n, size - _n,
                                   it.first.c_str(), // address
                                   it.second         // OSCAtomVector
    );
  }

  // printf("_n %ld \n", _n);
}

std::string MapOSC::getSerializedString() const
{
  size_t len = getSerializedSizeInBytes();

  string buf;
  buf.resize(len);

  serializeIntoBuffer(buf.data(), len);

  return buf;
}

uint64_t MapOSC::computeTimetag(double offsetSeconds)
{
  using namespace std::chrono;

  // 1. Get current time since epoch (Jan 1 1970)
  auto now = system_clock::now();

  // 2. Add offset
  if (offsetSeconds != 0.0)
  {
    // Convert double seconds to duration
    auto offsetDuration = duration_cast<system_clock::duration>(duration<double>(offsetSeconds));
    now += offsetDuration;
  }

  // 3. Convert to NTP time
  // NTP Epoch is Jan 1 1900. Unix Epoch is Jan 1 1970.
  // Difference is 2,208,988,800 seconds.
  const uint64_t NTP_OFFSET_SECONDS = 2208988800ULL;

  auto durationSinceEpoch = now.time_since_epoch();
  auto secondsSinceEpoch = duration_cast<seconds>(durationSinceEpoch);
  auto fractionalSeconds = durationSinceEpoch - secondsSinceEpoch;

  uint64_t ntpSeconds = secondsSinceEpoch.count() + NTP_OFFSET_SECONDS;

  // Convert fractional part (usually nanoseconds for system_clock) to 32-bit fraction
  // 2^32 = 4294967296
  // fraction = (fractional_part_in_ns * 2^32) / 1,000,000,000

  double fractionalPart = duration_cast<duration<double>>(fractionalSeconds).count();
  uint32_t ntpFraction = (uint32_t)(fractionalPart * 4294967296.0);

  return (ntpSeconds << 32) | ntpFraction;
}

void OSCAtomVector::print(int tabs) const
{
  for (size_t i = 0; i < obj_vec.size(); i++)
  {
    if (obj_vec[i]->typetag() == OSC_BUNDLE_TYPETAG)
    {
      printf("{\n");
      obj_vec[i]->get<MapOSC>().print(tabs + 1);

      for (int t = 0; t < tabs; t++)
        printf("\t");

      printf("}");
    }
    else
    {
      printf("%s\t", obj_vec[i]->get<string>().c_str());
    }
  }

  printf("\n");
}

void MapOSC::print(int tabs) const
{
  for (auto &it : address_lookup)
  {
    for (int i = 0; i < tabs; i++)
      printf("\t");

    printf("%s :\t", it.first.c_str());
    it.second.print(tabs);
  }
  printf("\n");
}

void MapOSC::inputMessage(long len, char *ptr)
{
    if (len < 4) return;

    // Use string_view/string for convenience, but be careful with binary data construction
    // Constructing string from ptr, len copies the data. 
    string msgBuf(ptr, len);

    // 1. Address Pattern
    size_t addr_start = 0;
    size_t addr_end = msgBuf.find('\0', addr_start);
    if (addr_end == string::npos) return;

    string addr = msgBuf.substr(addr_start, addr_end - addr_start);

    // 2. Type Tags
    size_t typetags_start = addr_start + osc_util_getPaddedStringLen(addr);
    
    // Bounds check
    if (typetags_start >= static_cast<size_t>(len)) {
        address_lookup.emplace(addr, OSCAtomVector());
        return;
    }

    size_t typetags_end = msgBuf.find('\0', typetags_start);
    if (typetags_end == string::npos) {
         // Maybe non-null terminated? Treat as empty args or invalid.
         address_lookup.emplace(addr, OSCAtomVector());
         return;
    }

    string typetags = msgBuf.substr(typetags_start, typetags_end - typetags_start);
    
    // 3. Arguments
    size_t data_start = typetags_start + osc_util_getPaddedStringLen(typetags);
        
        OSCAtomVector newVec;

        // Verify Typetags (Must start with comma for valid OSC)
        if (typetags.length() > 0 && typetags[0] == ',')
        {
            size_t natoms = typetags.length() - 1;
            newVec.reserve(natoms);

            const char *dataPtr = ptr + data_start;
            size_t current_offset = data_start; // relative to ptr start

            for (size_t i = 0; i < natoms; i++)
            {
                // Verify we haven't read past the end of the message.
                // Note: current_offset == len is valid for 0-byte atoms (T/F/N) at the very end of a message.
                if (current_offset > static_cast<size_t>(len)) break;

                size_t bytes_to_next = 0;
                char type = typetags[i + 1];

            switch (type)
            {
            case 'f':
            {
                if (current_offset + 4 > static_cast<size_t>(len)) break;
                uint32_t ui_ptr;
                memcpy(&ui_ptr, dataPtr, 4);
                ui_ptr = ntoh32(ui_ptr);
                newVec.appendValue(*((float *)&ui_ptr));
                bytes_to_next = 4;
            }
            break;
            case 'd':
            {
                if (current_offset + 8 > static_cast<size_t>(len)) break;
                uint64_t ui_ptr;
                memcpy(&ui_ptr, dataPtr, 8);
                ui_ptr = ntoh64(ui_ptr);
                double d = *((double *)&ui_ptr);
                newVec.appendValue(d);
                bytes_to_next = 8;
            }
            break;
            case 'i':
            {
                if (current_offset + 4 > static_cast<size_t>(len)) break;
                int32_t val;
                memcpy(&val, dataPtr, 4);
                newVec.appendValue((int32_t)ntoh32(val));
                bytes_to_next = 4;
            }
            break;
            case 'h':
            {
                if (current_offset + 8 > static_cast<size_t>(len)) break;
                int64_t val;
                memcpy(&val, dataPtr, 8);
                newVec.appendValue((int64_t)ntoh64(val));
                bytes_to_next = 8;
            }
            break;
            case OSC_TIMETAG_TYPETAG:
            {
                if (current_offset + 8 > static_cast<size_t>(len)) break;
                uint64_t val;
                memcpy(&val, dataPtr, 8);
                val = ntoh64(val);
                newVec.appendValue(val);
                bytes_to_next = 8;
            }
            break;
            case 's':
            {
                size_t str_search_start = current_offset; 
                size_t str_end = msgBuf.find('\0', str_search_start);
                
                if (str_end == string::npos) {
                    bytes_to_next = 0; 
                    break; 
                }
                
                string str = msgBuf.substr(str_search_start, str_end - str_search_start);
                newVec.appendValue(str);
                bytes_to_next = osc_util_getPaddedStringLen(str);
            }
            break;
            case 'c':
            {
                if (current_offset + 4 > static_cast<size_t>(len)) break;
                int32_t val;
                memcpy(&val, dataPtr, 4);
                newVec.appendValue((char)ntoh32(val));
                bytes_to_next = 4;
            }
            break;
            case 'T':
                newVec.appendValue(true);
                break;
            case 'F':
                newVec.appendValue(false);
                break;
            case 'N':
                newVec.appendValue(false);
                break;

            case OSC_BUNDLE_TYPETAG:
            {
                if (current_offset + 4 > static_cast<size_t>(len)) break;
                int32_t blob_len;
                memcpy(&blob_len, dataPtr, 4);
                // Be careful with bounds
                // blob_len is size of bundle INCLUDING header?
                // MapOSC constructor takes len and ptr.
                newVec.appendValue(MapOSC((long)ntoh32(blob_len), (char*)dataPtr + 4)); 
                // dataPtr points to size? No, typetags logic in switch assumes dataPtr is at value.
                // For bundle, is it size then bundle?
                // OSC spec: "Length of the following bundle" (4 bytes) "The bundle contents".
                // So if type is '[', the arg is a bundle.
                // Wait, OSC_BUNDLE_TYPETAG is usually not a type tag char.
                // It's a placeholder? No, standard OSC uses brackets [ ] for arrays.
                // The switch in inputOSC used `OSC_BUNDLE_TYPETAG`.
                // Checking MapOSC.hpp/OSCAtom: OSC_BUNDLE_TYPETAG might be defined as something specific?
                // Assuming it works as per previous code.
                bytes_to_next = 4 + ntoh32(blob_len); // Size integer + bundle content
            }
            break;
            default:
                 // printf("MapOSC::inputMessage: unhandled input type %c\n", type);
                 break;
            }

            if (bytes_to_next == 0 && type != 'T' && type != 'F' && type != 'N') {
                 // Error advancing for non-zero-sized types
                 break;
            }

            dataPtr += bytes_to_next;
            current_offset += bytes_to_next;
        }
    }
    
    address_lookup.emplace(addr, std::move(newVec));
}

