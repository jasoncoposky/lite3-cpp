#include "iterator.hpp"
#include "buffer.hpp"
#include "buffer_view.hpp"
#include "exception.hpp"
#include "lite3_legacy_oracle.hpp"
#include "lite3_telos_shim.hpp"
#include "observability.hpp"
#include <chrono>
#include <cstring>

namespace lite3cpp {

namespace {
#if defined(__GNUC__) || defined(__clang__)
[[noreturn]] __attribute__((noinline, cold))
#else
[[noreturn]]
#endif
void throw_iter_error(const char *msg) {
  throw lite3cpp::exception(msg);
}
} // namespace

Iterator::Iterator(const Buffer *buffer, size_t /*ofs*/, size_t node_offset,
                   uint32_t initial_buffer_generation)
    : m_buffer(buffer),
      m_initial_data(buffer ? buffer->data() : nullptr),
      m_initial_bound_size(buffer ? buffer->bound_size() : 0),
      m_initial_buffer_generation(initial_buffer_generation),
      m_initial_node_generation(0),
      m_depth(-1),
      m_is_array(false) {
#ifdef LITE3CPP_USE_TELOS
  if (!m_buffer || m_initial_data == nullptr ||
      m_initial_bound_size < sizeof(PackedNodeLayout) ||
      node_offset > m_initial_bound_size - sizeof(PackedNodeLayout)) {
    m_buffer = nullptr;
    return;
  }
  uint8_t stack_buf[telos_shim::kIterStackBytes]{};
  const auto step = telos_shim::iter_init(m_initial_data, m_initial_bound_size,
                                          node_offset, stack_buf);
  if (!step.ok) [[unlikely]] {
    m_buffer = nullptr;
    return;
  }
  if (step.status == -4) [[unlikely]] {
    throw_iter_error("Corrupt B-tree: max height exceeded");
  }
  if (step.status != 1) {
    m_buffer = nullptr;
    return;
  }
  m_initial_node_generation = step.node_gen;
  m_is_array = step.is_array;
  m_depth = step.new_depth;
  if (m_depth >= 0) {
    for (int d = 0; d <= m_depth && d <= static_cast<int>(config::tree_height_max); ++d) {
      telos_shim::iter_unpack_frame(stack_buf, d, m_stack[d].offset,
                                    m_stack[d].key_index);
    }
  } else {
    telos_shim::iter_unpack_frame(stack_buf, 0, m_stack[0].offset,
                                  m_stack[0].key_index);
  }
  m_current_value.key =
      m_is_array ? std::string_view{}
                 : std::string_view(reinterpret_cast<const char *>(
                                        m_initial_data + step.key_ofs),
                                    step.key_len);
  m_current_value.value_offset = step.val_ofs;
  m_current_value.value_type = static_cast<Type>(step.val_type);
#else
  if (m_buffer && m_buffer->bound_size() >= sizeof(PackedNodeLayout) &&
      node_offset <= m_buffer->bound_size() - sizeof(PackedNodeLayout)) {
    NodeView start_node(reinterpret_cast<const PackedNodeLayout *>(
        m_buffer->data() + node_offset));
    if (start_node.type() != Type::Object &&
        start_node.type() != Type::Array) {
      m_buffer = nullptr;
      return;
    }
    m_initial_node_generation = start_node.generation();
    m_is_array = (start_node.type() == Type::Array);
    m_depth = 0;
    m_stack[m_depth] = {node_offset, 0};
    find_first();
    if (m_depth >= 0 && m_buffer != nullptr) {
      find_next();
    }
  } else {
    m_buffer = nullptr;
  }
#endif
}

Iterator &Iterator::operator++() {
  if (m_buffer) [[likely]] {
    if (is_modified()) [[unlikely]] {
      throw_iter_error(
          "Iterator invalidated: Buffer modified during iteration.");
    }
    find_next();
  }
  return *this;
}

bool Iterator::equals_non_end(const Iterator &other) const {
  if (is_modified() || other.is_modified()) {
    return false;
  }
  if (m_depth != other.m_depth) {
    return false;
  }
  if (m_depth < 0) {
    return m_current_value.value_offset == other.m_current_value.value_offset;
  }
  return m_stack[m_depth].offset == other.m_stack[other.m_depth].offset &&
         m_stack[m_depth].key_index == other.m_stack[other.m_depth].key_index;
}

void Iterator::find_first() {
#ifdef LITE3CPP_USE_TELOS
  // Initial leftmost descent is performed inside lite3_telos_iter_init.
  return;
#else
  if (!m_buffer) [[unlikely]]
    return;
  const uint8_t *const base = m_initial_data;
  const size_t max_node_ofs = m_initial_bound_size - sizeof(PackedNodeLayout);

  if (m_depth < 0 || m_stack[m_depth].offset > max_node_ofs) [[unlikely]] {
    m_buffer = nullptr;
    return;
  }

  const auto *packed =
      reinterpret_cast<const PackedNodeLayout *>(base + m_stack[m_depth].offset);

  while (packed->child_ofs[0] != 0) {
    if (m_depth >= static_cast<int>(config::tree_height_max)) [[unlikely]] {
      throw lite3cpp::exception("Corrupt B-tree: max height exceeded");
    }
    const size_t child_ofs = packed->child_ofs[0];
    if (child_ofs > max_node_ofs) [[unlikely]] {
      m_buffer = nullptr;
      return;
    }
    m_depth++;
    m_stack[m_depth] = {child_ofs, 0};
    packed = reinterpret_cast<const PackedNodeLayout *>(base + child_ofs);
  }
#endif
}

void Iterator::find_next() {
  lite3cpp::log_if_enabled(lite3cpp::LogLevel::Debug,
                           "Iterator::find_next called.", "IteratorNext",
                           std::chrono::microseconds(0), 0);

#ifdef LITE3CPP_USE_TELOS
  if (m_depth < 0 || m_initial_data == nullptr) {
    m_buffer = nullptr;
    return;
  }
  uint8_t stack_buf[telos_shim::kIterStackBytes]{};
  for (int d = 0; d <= m_depth && d <= static_cast<int>(config::tree_height_max); ++d) {
    telos_shim::iter_pack_frame(stack_buf, d, m_stack[d].offset,
                                m_stack[d].key_index);
  }
  const auto step = telos_shim::iter_next(
      m_initial_data, m_initial_bound_size, m_is_array, m_depth, stack_buf);
  if (!step.ok) [[unlikely]] {
    m_buffer = nullptr;
    return;
  }
  if (step.status == -4) [[unlikely]] {
    throw_iter_error("Corrupt B-tree: max height exceeded");
  }
  if (step.status != 1) {
    m_buffer = nullptr;
    return;
  }
  m_depth = step.new_depth;
  if (m_depth >= 0) {
    for (int d = 0; d <= m_depth && d <= static_cast<int>(config::tree_height_max); ++d) {
      telos_shim::iter_unpack_frame(stack_buf, d, m_stack[d].offset,
                                    m_stack[d].key_index);
    }
  }
  m_current_value.key =
      m_is_array ? std::string_view{}
                 : std::string_view(reinterpret_cast<const char *>(
                                        m_initial_data + step.key_ofs),
                                    step.key_len);
  m_current_value.value_offset = step.val_ofs;
  m_current_value.value_type = static_cast<Type>(step.val_type);
#else
  const uint8_t *const base = m_initial_data;
  const size_t bound = m_initial_bound_size;
  const size_t max_node_ofs = bound - sizeof(PackedNodeLayout);

  while (m_depth >= 0) {
    const size_t cur_ofs = m_stack[m_depth].offset;
    if (cur_ofs > max_node_ofs) [[unlikely]] {
      m_buffer = nullptr;
      return;
    }

    const auto *packed =
        reinterpret_cast<const PackedNodeLayout *>(base + cur_ofs);
    const int kc = static_cast<int>((packed->size_kc & NODE_KEY_COUNT_MASK) >>
                                    NODE_KEY_COUNT_SHIFT);
    const int kidx = m_stack[m_depth].key_index;

    if (kidx >= kc) {
      m_depth--;
      continue;
    }

    const size_t kv_offset = packed->kv_ofs[kidx];

    if (m_is_array) {
      m_current_value.key = {};
      m_current_value.value_offset = kv_offset;
    } else {
      uint32_t key_size = 0;
      size_t tag_size = 0;
      if (!decode_key_tag(base, bound, kv_offset, key_size, tag_size)) [[unlikely]] {
        m_buffer = nullptr;
        return;
      }
      m_current_value.key = std::string_view(
          reinterpret_cast<const char *>(base + kv_offset + tag_size),
          key_size - 1);
      m_current_value.value_offset = kv_offset + tag_size + key_size;
    }

    if (m_current_value.value_offset >= bound) [[unlikely]] {
      m_buffer = nullptr;
      return;
    }
    m_current_value.value_type =
        static_cast<Type>(base[m_current_value.value_offset]);

    const int next_idx = kidx + 1;
    m_stack[m_depth].key_index = next_idx;
    size_t child_ofs = packed->child_ofs[next_idx];
    if (child_ofs != 0) [[unlikely]] {
      while (true) {
        if (m_depth >= static_cast<int>(config::tree_height_max)) [[unlikely]] {
          throw_iter_error("Corrupt B-tree: max height exceeded");
        }
        if (child_ofs > max_node_ofs) [[unlikely]] {
          m_buffer = nullptr;
          return;
        }
        m_depth++;
        m_stack[m_depth] = {child_ofs, 0};
        const auto *child_packed =
            reinterpret_cast<const PackedNodeLayout *>(base + child_ofs);
        child_ofs = child_packed->child_ofs[0];
        if (child_ofs == 0) {
          break;
        }
      }
    } else if (next_idx >= kc) {
      // Pop exhausted leaf/internal nodes eagerly to avoid re-reading on next step
      m_depth--;
    }
    if (m_current_value.value_type == Type::Invalid) [[unlikely]] {
      continue;
    }
    return;
  }

  m_buffer = nullptr;
#endif
}

ViewIterator::ViewIterator(const uint8_t *base, size_t bound,
                           size_t node_offset) noexcept
    : m_base(base), m_bound(bound) {
#ifdef LITE3CPP_USE_TELOS
  if (m_base == nullptr || m_bound < sizeof(PackedNodeLayout) ||
      node_offset > m_bound - sizeof(PackedNodeLayout)) {
    m_base = nullptr;
    return;
  }
  uint8_t stack_buf[telos_shim::kIterStackBytes]{};
  const auto step =
      telos_shim::iter_init(m_base, m_bound, node_offset, stack_buf);
  if (!step.ok || step.status != 1) {
    m_base = nullptr;
    return;
  }
  m_is_array = step.is_array;
  m_depth = step.new_depth;
  if (m_depth >= 0) {
    for (int d = 0; d <= m_depth && d <= static_cast<int>(config::tree_height_max); ++d) {
      telos_shim::iter_unpack_frame(stack_buf, d, m_stack[d].offset,
                                    m_stack[d].key_index);
    }
  } else {
    telos_shim::iter_unpack_frame(stack_buf, 0, m_stack[0].offset,
                                  m_stack[0].key_index);
  }
  m_current_value.key =
      m_is_array ? std::string_view{}
                 : std::string_view(
                       reinterpret_cast<const char *>(m_base + step.key_ofs),
                       step.key_len);
  m_current_value.value_offset = step.val_ofs;
  m_current_value.value_type = static_cast<Type>(step.val_type);
#else
  if (m_base == nullptr || m_bound < sizeof(PackedNodeLayout) ||
      node_offset > m_bound - sizeof(PackedNodeLayout)) {
    m_base = nullptr;
    return;
  }
  NodeView start_node(
      reinterpret_cast<const PackedNodeLayout *>(m_base + node_offset));
  if (start_node.type() != Type::Object && start_node.type() != Type::Array) {
    m_base = nullptr;
    return;
  }
  m_is_array = (start_node.type() == Type::Array);
  m_depth = 0;
  m_stack[0] = {node_offset, 0};
  find_first();
  if (m_depth >= 0 && m_base != nullptr) {
    find_next();
  }
#endif
}

ViewIterator &ViewIterator::operator++() noexcept {
  if (m_base != nullptr) [[likely]] {
    find_next();
  }
  return *this;
}

void ViewIterator::find_first() noexcept {
#ifdef LITE3CPP_USE_TELOS
  // Initial leftmost descent is performed inside lite3_telos_iter_init.
  return;
#else
  if (m_base == nullptr) [[unlikely]]
    return;
  const size_t max_node_ofs = m_bound - sizeof(PackedNodeLayout);

  if (m_depth < 0 || m_stack[m_depth].offset > max_node_ofs) [[unlikely]] {
    m_base = nullptr;
    return;
  }

  const auto *packed = reinterpret_cast<const PackedNodeLayout *>(
      m_base + m_stack[m_depth].offset);

  while (packed->child_ofs[0] != 0) {
    if (m_depth >= static_cast<int>(config::tree_height_max)) [[unlikely]] {
      m_base = nullptr;
      return;
    }
    const size_t child_ofs = packed->child_ofs[0];
    if (child_ofs > max_node_ofs) [[unlikely]] {
      m_base = nullptr;
      return;
    }
    m_depth++;
    m_stack[m_depth] = {child_ofs, 0};
    packed = reinterpret_cast<const PackedNodeLayout *>(m_base + child_ofs);
  }
#endif
}

void ViewIterator::find_next() noexcept {
#ifdef LITE3CPP_USE_TELOS
  if (m_depth < 0 || m_base == nullptr) {
    m_base = nullptr;
    return;
  }
  uint8_t stack_buf[telos_shim::kIterStackBytes]{};
  for (int d = 0; d <= m_depth && d <= static_cast<int>(config::tree_height_max); ++d) {
    telos_shim::iter_pack_frame(stack_buf, d, m_stack[d].offset,
                                m_stack[d].key_index);
  }
  const auto step = telos_shim::iter_next(m_base, m_bound, m_is_array, m_depth,
                                          stack_buf);
  if (!step.ok || step.status != 1) {
    m_base = nullptr;
    return;
  }
  m_depth = step.new_depth;
  if (m_depth >= 0) {
    for (int d = 0; d <= m_depth && d <= static_cast<int>(config::tree_height_max); ++d) {
      telos_shim::iter_unpack_frame(stack_buf, d, m_stack[d].offset,
                                    m_stack[d].key_index);
    }
  }
  m_current_value.key =
      m_is_array ? std::string_view{}
                 : std::string_view(
                       reinterpret_cast<const char *>(m_base + step.key_ofs),
                       step.key_len);
  m_current_value.value_offset = step.val_ofs;
  m_current_value.value_type = static_cast<Type>(step.val_type);
#else
  const uint8_t *const base = m_base;
  const size_t bound = m_bound;
  const size_t max_node_ofs = bound - sizeof(PackedNodeLayout);

  while (m_depth >= 0) {
    const size_t cur_ofs = m_stack[m_depth].offset;
    if (cur_ofs > max_node_ofs) [[unlikely]] {
      m_base = nullptr;
      return;
    }

    const auto *packed =
        reinterpret_cast<const PackedNodeLayout *>(base + cur_ofs);
    const int kc = static_cast<int>((packed->size_kc & NODE_KEY_COUNT_MASK) >>
                                    NODE_KEY_COUNT_SHIFT);
    if (kc > static_cast<int>(config::node_key_count_max)) [[unlikely]] {
      m_base = nullptr;
      return;
    }
    const int kidx = m_stack[m_depth].key_index;

    if (kidx >= kc) {
      m_depth--;
      continue;
    }

    const size_t kv_offset = packed->kv_ofs[kidx];

    if (m_is_array) {
      m_current_value.key = {};
      m_current_value.value_offset = kv_offset;
    } else {
      uint32_t key_size = 0;
      size_t tag_size = 0;
      if (!decode_key_tag(base, bound, kv_offset, key_size, tag_size))
          [[unlikely]] {
        m_base = nullptr;
        return;
      }
      m_current_value.key = std::string_view(
          reinterpret_cast<const char *>(base + kv_offset + tag_size),
          key_size - 1);
      m_current_value.value_offset = kv_offset + tag_size + key_size;
    }

    if (m_current_value.value_offset >= bound) [[unlikely]] {
      m_base = nullptr;
      return;
    }
    m_current_value.value_type =
        static_cast<Type>(base[m_current_value.value_offset]);

    const int next_idx = kidx + 1;
    m_stack[m_depth].key_index = next_idx;
    size_t child_ofs = packed->child_ofs[next_idx];
    if (child_ofs != 0) [[unlikely]] {
      while (true) {
        if (m_depth >= static_cast<int>(config::tree_height_max)) [[unlikely]] {
          m_base = nullptr;
          return;
        }
        if (child_ofs > max_node_ofs) [[unlikely]] {
          m_base = nullptr;
          return;
        }
        m_depth++;
        m_stack[m_depth] = {child_ofs, 0};
        const auto *child_packed =
            reinterpret_cast<const PackedNodeLayout *>(base + child_ofs);
        child_ofs = child_packed->child_ofs[0];
        if (child_ofs == 0) {
          break;
        }
      }
    } else if (next_idx >= kc) {
      m_depth--;
    }

    if (m_current_value.value_type == Type::Invalid) [[unlikely]] {
      continue;
    }
    return;
  }

  m_base = nullptr;
#endif
}

namespace legacy {

bool collect_entries_legacy(const uint8_t *base, size_t bound,
                            size_t node_offset,
                            std::vector<LegacyIterEntry> &out,
                            bool *max_height_exceeded) noexcept {
  out.clear();
  if (max_height_exceeded != nullptr) {
    *max_height_exceeded = false;
  }
  if (base == nullptr || bound < sizeof(PackedNodeLayout) ||
      node_offset > bound - sizeof(PackedNodeLayout)) {
    return true;
  }
  const size_t max_node_ofs = bound - sizeof(PackedNodeLayout);
  NodeView start_node(
      reinterpret_cast<const PackedNodeLayout *>(base + node_offset));
  if (start_node.type() != Type::Object && start_node.type() != Type::Array) {
    return true;
  }
  const bool is_array = (start_node.type() == Type::Array);
  struct Frame {
    size_t offset = 0;
    int key_index = 0;
  };
  Frame stack[config::tree_height_max + 1]{};
  int depth = 0;
  stack[0] = {node_offset, 0};

  // Initial leftmost descent
  {
    const auto *packed =
        reinterpret_cast<const PackedNodeLayout *>(base + node_offset);
    while (packed->child_ofs[0] != 0) {
      if (depth >= static_cast<int>(config::tree_height_max)) {
        if (max_height_exceeded != nullptr) {
          *max_height_exceeded = true;
        }
        return false;
      }
      const size_t child_ofs = packed->child_ofs[0];
      if (child_ofs > max_node_ofs) {
        return false;
      }
      depth++;
      stack[depth] = {child_ofs, 0};
      packed = reinterpret_cast<const PackedNodeLayout *>(base + child_ofs);
    }
  }

  const size_t max_steps =
      (bound < 390000000u) ? (bound * 11u + 16u) : 47244640272ull;
  size_t steps = 0;

  while (depth >= 0) {
    if (++steps > max_steps) {
      return false;
    }
    const size_t cur_ofs = stack[depth].offset;
    if (cur_ofs > max_node_ofs) {
      return false;
    }
    const auto *packed =
        reinterpret_cast<const PackedNodeLayout *>(base + cur_ofs);
    const int kc = static_cast<int>((packed->size_kc & NODE_KEY_COUNT_MASK) >>
                                    NODE_KEY_COUNT_SHIFT);
    if (kc > static_cast<int>(config::node_key_count_max)) {
      return false;
    }
    const int kidx = stack[depth].key_index;
    if (kidx >= kc) {
      depth--;
      continue;
    }

    const size_t kv_offset = packed->kv_ofs[kidx];
    LegacyIterEntry entry{};
    if (is_array) {
      entry.key = {};
      entry.value_offset = kv_offset;
    } else {
      uint32_t key_size = 0;
      size_t tag_size = 0;
      if (!legacy::decode_key_tag(base, bound, kv_offset, key_size, tag_size)) {
        return false;
      }
      entry.key = std::string_view(
          reinterpret_cast<const char *>(base + kv_offset + tag_size),
          key_size - 1);
      entry.value_offset = kv_offset + tag_size + key_size;
    }
    if (entry.value_offset >= bound) {
      return false;
    }
    entry.value_type = static_cast<Type>(base[entry.value_offset]);

    const int next_idx = kidx + 1;
    stack[depth].key_index = next_idx;
    size_t child_ofs = packed->child_ofs[next_idx];
    if (child_ofs != 0) {
      while (true) {
        if (depth >= static_cast<int>(config::tree_height_max)) {
          if (max_height_exceeded != nullptr) {
            *max_height_exceeded = true;
          }
          return false;
        }
        if (child_ofs > max_node_ofs) {
          return false;
        }
        depth++;
        stack[depth] = {child_ofs, 0};
        const auto *child_packed =
            reinterpret_cast<const PackedNodeLayout *>(base + child_ofs);
        child_ofs = child_packed->child_ofs[0];
        if (child_ofs == 0) {
          break;
        }
      }
    } else if (next_idx >= kc) {
      depth--;
    }

    if (entry.value_type != Type::Invalid) {
      try {
        out.push_back(entry);
      } catch (...) {
        return false;
      }
    }
  }
  return true;
}

} // namespace legacy

} // namespace lite3cpp
