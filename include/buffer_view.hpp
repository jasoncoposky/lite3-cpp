#ifndef LITE3CPP_BUFFER_VIEW_HPP
#define LITE3CPP_BUFFER_VIEW_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

#include "config.hpp"
#include "node.hpp"
#include "utils/hash.hpp"

namespace lite3cpp {

// Immutable, noexcept, bounds-checked B-tree iterator for BufferView.
class ViewIterator {
public:
  struct value_type {
    std::string_view key;
    size_t value_offset;
    Type value_type;
  };

  constexpr ViewIterator() noexcept = default;
  ViewIterator(const uint8_t *base, size_t bound, size_t node_offset) noexcept;

  ViewIterator &operator++() noexcept;

  const value_type &operator*() const noexcept { return m_current_value; }
  const value_type *operator->() const noexcept { return &m_current_value; }
  std::string_view key() const noexcept { return m_current_value.key; }

  bool operator==(const ViewIterator &other) const noexcept {
    if (m_base != other.m_base)
      return false;
    if (!m_base)
      return true;
    if (m_depth != other.m_depth)
      return false;
    if (m_depth < 0)
      return m_current_value.value_offset == other.m_current_value.value_offset;
    return m_stack[m_depth].offset == other.m_stack[other.m_depth].offset &&
           m_stack[m_depth].key_index == other.m_stack[other.m_depth].key_index;
  }
  bool operator!=(const ViewIterator &other) const noexcept {
    return !(*this == other);
  }

private:
  struct Frame {
    size_t offset = 0;
    int key_index = 0;
  };

  const uint8_t *m_base = nullptr;
  size_t m_bound = 0;
  Frame m_stack[config::tree_height_max + 1]{};
  int m_depth = -1;
  bool m_is_array = false;
  value_type m_current_value{};

  void find_first() noexcept;
  void find_next() noexcept;
};

// Lightweight, non-owning, trivially-copyable/destructible read-only view
// over a raw Lite3 byte buffer. Ideal for zero-overhead cold-wrap lookups.
struct ViewValue {
  Type type = Type::Invalid;
  union {
    bool b;
    int64_t i64;
    double f64;
    size_t node_ofs;
  } scalar{};
  std::string_view str{};
  std::span<const std::byte> bytes{};

  constexpr bool valid() const noexcept { return type != Type::Invalid; }
};

class BufferView {
public:
  constexpr BufferView() noexcept = default;
  constexpr BufferView(const uint8_t *ptr, size_t len) noexcept
      : m_data((ptr != nullptr && len > 0) ? ptr : nullptr),
        m_size((ptr != nullptr && len > 0) ? len : 0) {}
  constexpr explicit BufferView(std::span<const std::byte> bytes) noexcept
      : m_data((bytes.data() != nullptr && !bytes.empty())
                   ? reinterpret_cast<const uint8_t *>(bytes.data())
                   : nullptr),
        m_size((bytes.data() != nullptr && !bytes.empty()) ? bytes.size() : 0) {
  }

  constexpr const uint8_t *data() const noexcept { return m_data; }
  constexpr size_t size() const noexcept { return m_size; }
  constexpr bool empty() const noexcept { return m_size == 0; }

  bool get_bool(size_t ofs, const HashedKey &key) const;
  int64_t get_i64(size_t ofs, const HashedKey &key) const;
  double get_f64(size_t ofs, const HashedKey &key) const;
  std::string_view get_str(size_t ofs, const HashedKey &key) const;
  std::span<const std::byte> get_bytes(size_t ofs, const HashedKey &key) const;
  size_t get_obj(size_t ofs, const HashedKey &key) const;
  size_t get_arr(size_t ofs, const HashedKey &key) const;

  std::optional<bool> try_get_bool(size_t ofs,
                                   const HashedKey &key) const noexcept;
  std::optional<int64_t> try_get_i64(size_t ofs,
                                     const HashedKey &key) const noexcept;
  std::optional<double> try_get_f64(size_t ofs,
                                    const HashedKey &key) const noexcept;
  std::optional<std::string_view>
  try_get_str(size_t ofs, const HashedKey &key) const noexcept;
  std::optional<std::span<const std::byte>>
  try_get_bytes(size_t ofs, const HashedKey &key) const noexcept;
  std::optional<size_t> try_get_obj(size_t ofs,
                                    const HashedKey &key) const noexcept;
  std::optional<size_t> try_get_arr(size_t ofs,
                                    const HashedKey &key) const noexcept;

  bool arr_get_bool(size_t ofs, uint32_t index) const;
  int64_t arr_get_i64(size_t ofs, uint32_t index) const;
  double arr_get_f64(size_t ofs, uint32_t index) const;
  std::string_view arr_get_str(size_t ofs, uint32_t index) const;
  std::span<const std::byte> arr_get_bytes(size_t ofs, uint32_t index) const;
  size_t arr_get_obj(size_t ofs, uint32_t index) const;
  size_t arr_get_arr(size_t ofs, uint32_t index) const;

  std::optional<bool> arr_try_get_bool(size_t ofs,
                                       uint32_t index) const noexcept;
  std::optional<int64_t> arr_try_get_i64(size_t ofs,
                                         uint32_t index) const noexcept;
  std::optional<double> arr_try_get_f64(size_t ofs,
                                        uint32_t index) const noexcept;
  std::optional<std::string_view>
  arr_try_get_str(size_t ofs, uint32_t index) const noexcept;
  std::optional<std::span<const std::byte>>
  arr_try_get_bytes(size_t ofs, uint32_t index) const noexcept;
  std::optional<size_t> arr_try_get_obj(size_t ofs,
                                        uint32_t index) const noexcept;
  std::optional<size_t> arr_try_get_arr(size_t ofs,
                                        uint32_t index) const noexcept;

  Type get_type(size_t ofs, const HashedKey &key) const;
  Type get_type_noexcept(size_t ofs, const HashedKey &key) const noexcept;
  ViewValue try_get_value(size_t ofs, const HashedKey &key) const noexcept;
  Type arr_get_type(size_t ofs, uint32_t index) const;

  ViewIterator begin(size_t ofs = 0) const noexcept;
  ViewIterator end(size_t ofs = 0) const noexcept;
  uint32_t arr_size(size_t ofs = 0) const noexcept;

private:
  const uint8_t *m_data = nullptr;
  size_t m_size = 0;
};

static_assert(std::is_trivially_copyable_v<BufferView>,
              "BufferView must be trivially copyable");
static_assert(std::is_trivially_destructible_v<BufferView>,
              "BufferView must be trivially destructible");

} // namespace lite3cpp

#endif // LITE3CPP_BUFFER_VIEW_HPP
