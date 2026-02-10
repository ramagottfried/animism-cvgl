#pragma once

#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility> // For std::swap
#include <vector>

#define WITH_EIGEN

#ifdef WITH_EIGEN
#include <Eigen/Dense>
#endif

#define OSC_BUNDLE_TYPETAG '.'
#define OSC_TIMETAG_TYPETAG 't'
#define OSC_TIME_IMMEDIATE 1ULL

// --- Helper struct to detect std::vector ---
// This goes at the top of your file, after the includes.
template <typename T> struct is_std_vector : std::false_type
{
};

template <typename... Args> struct is_std_vector<std::vector<Args...>> : std::true_type
{
};

// New helper to detect any Eigen array/matrix type
template <typename T> struct is_eigen_type
{
  static constexpr bool value =
      std::is_base_of_v<Eigen::ArrayBase<std::decay_t<T>>, std::decay_t<T>> ||
      std::is_base_of_v<Eigen::MatrixBase<std::decay_t<T>>, std::decay_t<T>>;
};

class MapOSC;

class OSCAtom
{
public:
  // Make single-argument constructors explicit to prevent implicit conversions.
  explicit OSCAtom(float val) : type('f')
  {
    m_val.f_val = val;
  }
  explicit OSCAtom(double val) : type('d')
  {
    m_val.d_val = val;
  }
  explicit OSCAtom(int32_t val) : type('i')
  {
    m_val.i_val = val;
  }
  explicit OSCAtom(int64_t val) : type('h')
  {
    m_val.l_val = val;
  }
  explicit OSCAtom(uint64_t val) : type(OSC_TIMETAG_TYPETAG)
  {
    m_val.t_val = val;
  }
  explicit OSCAtom(char val) : type('c')
  {
    m_val.c_val = val;
  }
  explicit OSCAtom(bool val) : type(val ? 'T' : 'F')
  {
    m_val.b_val = val;
  }
  // Use pass-by-value and std::move for sink arguments
  explicit OSCAtom(std::string val) : type('s'), str_val(std::move(val))
  {
  }
  explicit OSCAtom(const char *val) : type('s'), str_val(val)
  {
  }
  explicit OSCAtom(const MapOSC &val) : type('.'), map_val(std::make_unique<MapOSC>(val))
  {
  }

  OSCAtom(const OSCAtom &other);
  ~OSCAtom() = default;

  // Add [[nodiscard]] to functions whose return value should not be ignored.
  [[nodiscard]] MapOSC newMap() const;

  template <typename T> [[nodiscard]] T get() const;

  [[nodiscard]] inline int getInt() const
  {
    return get<int32_t>();
  }
  [[nodiscard]] inline float getFloat() const
  {
    return get<float>();
  }

  [[nodiscard]] inline char typetag() const
  {
    return type;
  }

  [[nodiscard]] size_t getSizeInBytes() const;

private:
  const char type;

  union Val
  {
    float f_val;
    double d_val;
    int32_t i_val;
    int64_t l_val;
    uint64_t t_val;
    char c_val;
    bool b_val;
  } m_val = {};

  std::unique_ptr<MapOSC> map_val;
  std::string str_val;
};

class OSCAtomVector
{
public:
  OSCAtomVector() = default;

  // This constructor is now correctly marked explicit
  explicit OSCAtomVector(std::vector<std::unique_ptr<OSCAtom>> vec);

  OSCAtomVector(const OSCAtomVector &other);

  // This constructor now correctly takes a const reference
  explicit OSCAtomVector(const std::vector<OSCAtom> &vec)
  {
    obj_vec.reserve(vec.size());
    for (const auto &v : vec)
      obj_vec.emplace_back(std::make_unique<OSCAtom>(v));
  }

  OSCAtomVector &operator=(OSCAtomVector other) noexcept
  {
    swap(*this, other);
    return *this;
  }

  inline void clear()
  {
    obj_vec.clear();
  }

  // --- CORRECTED appendValue Overload Set ---

  // 1. The generic "catch-all" template, now with an expanded SFINAE guard.
  // This overload is now ONLY enabled if T is NOT a std::vector AND NOT an Eigen type.
  template <typename T, typename = std::enable_if_t<!is_std_vector<std::decay_t<T>>::value &&
                                                    !is_eigen_type<T>::value>>
  void appendValue(T &&val)
  {
    obj_vec.emplace_back(std::make_unique<OSCAtom>(std::forward<T>(val)));
  }

  // 2. The specific overload for std::vector.
  template <typename Derived> void appendValue(const std::vector<Derived> &val)
  {
    for (const auto &item : val)
    {
      appendValue(item); // Recursively calls the appropriate appendValue for each item
    }
  }

  // This specific overload for size_t is still useful.
  void appendValue(size_t val)
  {
    obj_vec.emplace_back(std::make_unique<OSCAtom>(static_cast<int32_t>(val)));
  }

#ifdef WITH_EIGEN
  // 3. The specific overload for Eigen types. This will now be chosen correctly.
  template <typename Derived> void appendValue(const Eigen::ArrayBase<Derived> &val)
  {
    for (Eigen::Index i = 0; i < val.size(); ++i)
    {
      appendValue(val(i)); // Recursively calls the generic appendValue for each scalar
    }
  }
#endif

  template <typename T> [[nodiscard]] T get(size_t idx = 0) const
  {
    if (idx >= obj_vec.size()) return T{};
    return obj_vec.at(idx)->get<T>();
  }

  [[nodiscard]] int getInt() const
  {
    return get<int32_t>();
  }
  [[nodiscard]] float getFloat() const
  {
    return get<float>();
  }

  [[nodiscard]] char typetag(size_t idx = 0) const
  {
    return obj_vec.at(idx)->typetag();
  }

  [[nodiscard]] OSCAtom &operator[](size_t idx)
  {
    return *obj_vec[idx];
  }
  [[nodiscard]] const OSCAtom &operator[](size_t idx) const
  {
    return *obj_vec[idx];
  }

  [[nodiscard]] const std::vector<std::unique_ptr<OSCAtom>> &getAtomVector() const
  {
    return obj_vec;
  }

  [[nodiscard]] std::vector<char> typetags() const
  {
    std::vector<char> tags;
    tags.reserve(obj_vec.size());
    for (const auto &it : obj_vec)
    {
      tags.push_back(it->typetag());
    }
    return tags;
  }

  void reserve(size_t size)
  {
    obj_vec.reserve(size);
  }
  [[nodiscard]] size_t size() const
  {
    return obj_vec.size();
  }

  void print(int tabs = 0) const;

  friend void swap(OSCAtomVector &first, OSCAtomVector &second) noexcept
  {
    using std::swap;
    swap(first.obj_vec, second.obj_vec);
  }

private:
  std::vector<std::unique_ptr<OSCAtom>> obj_vec;
};

class MapOSC
{

public:
  MapOSC() = default;
  MapOSC(const MapOSC &other);
  explicit MapOSC(long len, char *ptr)
  {
    inputOSC(len, ptr);
  }

  void inputOSC(long len, char *ptr);

  inline void addMessage(const char *address)
  {
    if (!address_lookup.count(address))
      address_lookup.emplace(address, OSCAtomVector());
  }

  template <typename... Ts> void addMessage(const std::string &address, Ts &&...args)
  {
    auto &msg = address_lookup[address];
    msg.clear();
    (msg.appendValue(std::forward<Ts>(args)), ...);
  }

  template <typename... Ts> void addMessage(const char *address, Ts &&...args)
  {
    auto &msg = address_lookup[address];
    msg.clear();
    (msg.appendValue(std::forward<Ts>(args)), ...);
  }

  template <typename... Ts> void add(const std::string &address, Ts &&...args)
  {
    addMessage(address, std::forward<Ts>(args)...);
  }

  template <typename... Ts> void add(const char *address, Ts &&...args)
  {
    addMessage(address, std::forward<Ts>(args)...);
  }

  void removeMessage(const std::string &addr)
  {
    address_lookup.erase(addr);
  }

  [[nodiscard]] OSCAtomVector &operator[](const std::string &addr)
  {
    return address_lookup[addr];
  }
  [[nodiscard]] OSCAtomVector &operator[](const char *addr)
  {
    return address_lookup[addr];
  }

  /**
   * @brief Gets the argument vector for a given address. Throws if not found.
   */
  [[nodiscard]] const OSCAtomVector &at(const std::string &addr) const
  {
    return address_lookup.at(addr);
  }
  [[nodiscard]] const OSCAtomVector &at(const char *addr) const
  {
    return address_lookup.at(addr);
  }

  [[nodiscard]] inline bool addressExists(const char *address) const
  {
    return address_lookup.count(address);
  }
  [[nodiscard]] inline bool addressExists(const std::string &address) const
  {
    return address_lookup.count(address);
  }

  [[nodiscard]] inline OSCAtomVector &getMessage(const char *address)
  {
    return address_lookup[address];
  }

  [[nodiscard]] std::string getSerializedString() const;

  [[nodiscard]] size_t getSerializedSizeInBytes() const;
  void serializeIntoBuffer(char *ptr, size_t size) const;

  void print(int tabs = 0) const;

  [[nodiscard]] const std::unordered_map<std::string, OSCAtomVector> &getMap() const
  {
    return address_lookup;
  }

  inline void clear()
  {
    address_lookup.clear();
  }
  inline void reserve(size_t n)
  {
    address_lookup.reserve(n);
  }
  [[nodiscard]] inline size_t size() const
  {
    return address_lookup.size();
  }

  /**
   * @brief Merges another MapOSC bundle into this one.
   * If an address exists in both bundles, the one from the 'other'
   * bundle will overwrite the one in this bundle. This is a direct
   * and efficient way to combine state.
   * @param other The MapOSC bundle to merge from.
   */
  void merge(const MapOSC &other)
  {
    // This directly copies the address/argument pairs from the other map.
    // It relies on OSCAtomVector being copyable, which it is.
    for (const auto &[address, atom_vector] : other.address_lookup)
    {
      address_lookup[address] = atom_vector;
    }
  }

  static uint64_t computeTimetag(double offsetSeconds = 0.0);

  /**
   * @brief Manually serializes a single OSC message into a buffer (including size header).
   * Useful for constructing bundles with duplicate addresses (which MapOSC's map forbids).
   */
  static size_t serializeMessage(char *buf, size_t remaining_size, const char *address,
                                 const OSCAtomVector &atoms);

  static uint64_t hostToNet64(uint64_t val);

  void setTimetag(uint64_t tt)
  {
    m_timetag = tt;
  }

  [[nodiscard]] uint64_t getTimetag() const
  {
    return m_timetag;
  }

private:
  
void inputMessage(long len, char *ptr);

  std::unordered_map<std::string, OSCAtomVector> address_lookup;
  uint64_t m_timetag = 1; // Default to Immediate (1)
};

// --- Unified Template Implementation ---
template <typename T> T OSCAtom::get() const
{
  if constexpr (std::is_same_v<T, std::string>)
  {
    switch (type)
    {
    case 's':
      return str_val;
    case 'f':
      return std::to_string(m_val.f_val);
    case 'd':
      return std::to_string(m_val.d_val);
    case 'i':
      return std::to_string(m_val.i_val);
    case 'h':
      return std::to_string(m_val.l_val);
    case 'b':
      return std::to_string(m_val.b_val);
    case 'T':
      return std::string("True");
    case 'F':
      return std::string("False");
    case 'N':
      return std::string("Nil");
    case OSC_TIMETAG_TYPETAG:
      return std::to_string(m_val.t_val);
    case OSC_BUNDLE_TYPETAG:
      return std::string("#bundle");
    default:
      return std::string("unhandled type");
    }
  }
  else if constexpr (std::is_same_v<T, MapOSC>)
  {
    if (type == OSC_BUNDLE_TYPETAG)
      return *map_val;

    return newMap();
  }
  else
  {
    switch (type)
    {
    case 'f':
      return static_cast<T>(m_val.f_val);
    case 'd':
      return static_cast<T>(m_val.d_val);
    case 'i':
      return static_cast<T>(m_val.i_val);
    case 'h':
      return static_cast<T>(m_val.l_val);
    case OSC_TIMETAG_TYPETAG:
      return static_cast<T>(m_val.t_val);
    case 'c':
      return static_cast<T>(m_val.c_val);
    case 'b':
      return static_cast<T>(m_val.b_val);
    case 'T': // OSC True
      return static_cast<T>(1);
    case 'F': // OSC False
      return static_cast<T>(0);
    case 'N': // OSC Nil
      return static_cast<T>(0);
    case 's':
    case OSC_BUNDLE_TYPETAG:
    default:
      return static_cast<T>(0);
    }
  }
}
