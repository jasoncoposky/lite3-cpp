#ifndef LITE3CPP_TELOS_SHIM_HPP
#define LITE3CPP_TELOS_SHIM_HPP

#ifdef LITE3CPP_USE_TELOS

#include "lite3_telos.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

namespace lite3cpp::telos_shim {

inline constexpr size_t kMaxSliceLen =
    static_cast<size_t>(std::numeric_limits<int64_t>::max());

template <typename ResT>
inline ResT make_err_result(int32_t err_code) noexcept {
    ResT r{};
    r.tag = 1;
    r.payload.err = err_code;
    return r;
}

inline telos_slice_u8 make_slice(const uint8_t* ptr, size_t len) noexcept {
    return telos_slice_u8{ptr, static_cast<int64_t>(len)};
}

inline telos_slice_u8 make_slice(std::string_view sv) noexcept {
    return telos_slice_u8{
        reinterpret_cast<const uint8_t*>(sv.data()),
        static_cast<int64_t>(sv.size()),
    };
}

inline telos_slice_u8 make_slice(std::span<const std::byte> sp) noexcept {
    return telos_slice_u8{
        reinterpret_cast<const uint8_t*>(sp.data()),
        static_cast<int64_t>(sp.size()),
    };
}

inline telos_mut_slice_u8 make_mut_slice(uint8_t* ptr, size_t len) noexcept {
    return telos_mut_slice_u8{ptr, static_cast<int64_t>(len)};
}

inline telos_mut_slice_u8 make_mut_slice(char* ptr, size_t len) noexcept {
    return telos_mut_slice_u8{
        reinterpret_cast<uint8_t*>(ptr),
        static_cast<int64_t>(len),
    };
}

inline telos_mut_slice_u8 make_mut_slice(std::byte* ptr, size_t len) noexcept {
    return telos_mut_slice_u8{
        reinterpret_cast<uint8_t*>(ptr),
        static_cast<int64_t>(len),
    };
}

inline uint32_t djb2_hash(std::string_view key) noexcept {
    if (key.empty()) {
        return ::lite3_telos_djb2_hash(telos_slice_u8{nullptr, 0});
    }
    if (key.data() == nullptr || key.size() > kMaxSliceLen) [[unlikely]] {
        return 5381u;
    }
    return ::lite3_telos_djb2_hash(make_slice(key));
}

inline telos_result_i64_i32 hex_encode(std::span<const std::byte> src,
                                       char* dst,
                                       size_t dst_len) noexcept {
    if (src.size() > kMaxSliceLen || dst_len > kMaxSliceLen ||
        (src.data() == nullptr && !src.empty()) ||
        (dst == nullptr && dst_len > 0)) [[unlikely]] {
        return make_err_result<telos_result_i64_i32>(-3);
    }
    return ::lite3_telos_hex_encode(make_slice(src), make_mut_slice(dst, dst_len));
}

inline telos_result_i64_i32 hex_decode(std::string_view src,
                                       std::byte* dst,
                                       size_t dst_len) noexcept {
    if (src.size() > kMaxSliceLen || dst_len > kMaxSliceLen ||
        (src.data() == nullptr && !src.empty()) ||
        (dst == nullptr && dst_len > 0)) [[unlikely]] {
        return make_err_result<telos_result_i64_i32>(-3);
    }
    return ::lite3_telos_hex_decode(make_slice(src), make_mut_slice(dst, dst_len));
}

inline size_t key_tag_byte_count(size_t klen_with_null) noexcept {
    return static_cast<size_t>(
        ::lite3_telos_key_tag_byte_count(static_cast<uint64_t>(klen_with_null)));
}

inline telos_result_u64_i32 encode_key_tag(uint8_t* dst,
                                           size_t dst_cap,
                                           size_t key_len) noexcept {
    if (dst_cap > kMaxSliceLen || (dst == nullptr && dst_cap > 0)) [[unlikely]] {
        return make_err_result<telos_result_u64_i32>(-3);
    }
    return ::lite3_telos_encode_key_tag(
        make_mut_slice(dst, dst_cap), static_cast<uint64_t>(key_len));
}

inline bool decode_key_tag(const uint8_t* base,
                           size_t bound,
                           size_t vo,
                           uint32_t& klen_with_null,
                           size_t& tag_bytes) noexcept {
    if (base == nullptr || bound > kMaxSliceLen || vo > kMaxSliceLen) [[unlikely]] {
        return false;
    }
    const auto res =
        ::lite3_telos_decode_key_tag(make_slice(base, bound), static_cast<int64_t>(vo));
    if (res.tag != 0) [[unlikely]] {
        return false;
    }
    klen_with_null = res.payload.ok.klen_with_null;
    tag_bytes = static_cast<size_t>(res.payload.ok.tag_bytes);
    return true;
}

// ============================================================================
// Wave 2: Verified 96-byte PackedNodeLayout & B-tree Read / Value Decoders
// ============================================================================

struct LookupHit {
    size_t val_ofs = 0;
    uint8_t val_type = 8; // Type::Invalid
    int32_t err = -1;
    bool ok = false;
};

inline LookupHit find_key(const uint8_t* base,
                          size_t bound,
                          size_t root_ofs,
                          std::string_view key,
                          uint32_t key_hash) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        root_ofs > kMaxSliceLen || key.size() > kMaxSliceLen ||
        (key.data() == nullptr && !key.empty())) [[unlikely]] {
        return LookupHit{0, 8, -1, false};
    }
    const auto res = ::lite3_telos_find_key(
        make_slice(base, bound),
        static_cast<int64_t>(root_ofs),
        make_slice(key),
        key_hash);
    if (res.tag != 0) {
        return LookupHit{0, 8, res.payload.err, false};
    }
    return LookupHit{
        static_cast<size_t>(res.payload.ok.val_ofs),
        res.payload.ok.val_type,
        0,
        true,
    };
}

inline LookupHit find_key_by_name(const uint8_t* base,
                                  size_t bound,
                                  size_t root_ofs,
                                  std::string_view key) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        root_ofs > kMaxSliceLen || key.size() > kMaxSliceLen ||
        (key.data() == nullptr && !key.empty())) [[unlikely]] {
        return LookupHit{0, 8, -1, false};
    }
    const auto res = ::lite3_telos_find_key_by_name(
        make_slice(base, bound),
        static_cast<int64_t>(root_ofs),
        make_slice(key));
    if (res.tag != 0) {
        return LookupHit{0, 8, res.payload.err, false};
    }
    return LookupHit{
        static_cast<size_t>(res.payload.ok.val_ofs),
        res.payload.ok.val_type,
        0,
        true,
    };
}

inline LookupHit find_arr(const uint8_t* base,
                          size_t bound,
                          size_t root_ofs,
                          uint32_t index) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        root_ofs > kMaxSliceLen) [[unlikely]] {
        return LookupHit{0, 8, -1, false};
    }
    const auto res = ::lite3_telos_find_arr(
        make_slice(base, bound),
        static_cast<int64_t>(root_ofs),
        index);
    if (res.tag != 0) {
        return LookupHit{0, 8, res.payload.err, false};
    }
    return LookupHit{
        static_cast<size_t>(res.payload.ok.val_ofs),
        res.payload.ok.val_type,
        0,
        true,
    };
}

inline std::optional<bool> read_bool(const uint8_t* base,
                                     size_t bound,
                                     size_t val_ofs) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        val_ofs > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_read_bool(
        make_slice(base, bound), static_cast<int64_t>(val_ofs));
    if (res.tag != 0) {
        return std::nullopt;
    }
    return res.payload.ok;
}

inline std::optional<int64_t> read_i64(const uint8_t* base,
                                       size_t bound,
                                       size_t val_ofs) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        val_ofs > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_read_i64(
        make_slice(base, bound), static_cast<int64_t>(val_ofs));
    if (res.tag != 0) {
        return std::nullopt;
    }
    return res.payload.ok;
}

inline std::optional<uint64_t> read_f64_bits(const uint8_t* base,
                                             size_t bound,
                                             size_t val_ofs) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        val_ofs > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_read_f64_bits(
        make_slice(base, bound), static_cast<int64_t>(val_ofs));
    if (res.tag != 0) {
        return std::nullopt;
    }
    return res.payload.ok;
}

inline std::optional<double> read_f64(const uint8_t* base,
                                      size_t bound,
                                      size_t val_ofs) noexcept {
    const auto bits = read_f64_bits(base, bound, val_ofs);
    if (!bits.has_value()) {
        return std::nullopt;
    }
    return std::bit_cast<double>(*bits);
}

inline std::optional<std::string_view> read_str(const uint8_t* base,
                                                size_t bound,
                                                size_t val_ofs) noexcept {
    if (base == nullptr || bound > kMaxSliceLen || val_ofs > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_read_str_span(
        make_slice(base, bound), static_cast<int64_t>(val_ofs));
    if (res.tag != 0) {
        return std::nullopt;
    }
    return std::string_view(
        reinterpret_cast<const char*>(base + static_cast<size_t>(res.payload.ok.ofs)),
        static_cast<size_t>(res.payload.ok.len));
}

inline std::optional<std::span<const std::byte>> read_bytes(const uint8_t* base,
                                                            size_t bound,
                                                            size_t val_ofs) noexcept {
    if (base == nullptr || bound > kMaxSliceLen || val_ofs > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_read_bytes_span(
        make_slice(base, bound), static_cast<int64_t>(val_ofs));
    if (res.tag != 0) {
        return std::nullopt;
    }
    return std::span<const std::byte>{
        reinterpret_cast<const std::byte*>(base + static_cast<size_t>(res.payload.ok.ofs)),
        static_cast<size_t>(res.payload.ok.len)};
}

inline std::optional<uint32_t> arr_size(const uint8_t* base,
                                        size_t bound,
                                        size_t root_ofs) noexcept {
    if ((base == nullptr && bound > 0) || bound > kMaxSliceLen ||
        root_ofs > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_arr_size(
        make_slice(base, bound), static_cast<int64_t>(root_ofs));
    if (res.tag != 0) {
        return std::nullopt;
    }
    return res.payload.ok;
}

// ============================================================================
// Wave 3: Verified Writers, B-tree Splits, Array Append & Erase
// ============================================================================

struct WriteResult {
    int32_t status = -1;
    size_t new_used_size = 0;
    size_t val_ofs = 0;
    size_t needed_bytes = 0;
    int64_t resume_parent_ofs = -1;
    int64_t resume_i_in_parent = 0;
    int32_t resume_depth = 0;
    int32_t err = 0;
    bool ok = false;
};

struct EraseResult {
    bool erased = false;
    int32_t err = 0;
    bool ok = false;
};

inline std::optional<size_t> init_structure(uint8_t* base,
                                            size_t cap,
                                            uint8_t node_type) noexcept {
    if ((base == nullptr && cap > 0) || cap > kMaxSliceLen) [[unlikely]] {
        return std::nullopt;
    }
    const auto res = ::lite3_telos_init_structure(
        make_mut_slice(base, cap), node_type);
    if (res.tag != 0) {
        return std::nullopt;
    }
    return static_cast<size_t>(res.payload.ok);
}

inline WriteResult set_entry(uint8_t* base,
                             size_t cap,
                             size_t used_size,
                             size_t root_ofs,
                             std::string_view key,
                             uint32_t key_hash,
                             uint8_t val_type,
                             const uint8_t* val_ptr,
                             size_t val_len,
                             size_t align_bytes,
                             bool has_payload,
                             bool is_append,
                             bool bump_gen,
                             size_t start_node_ofs,
                             int64_t start_parent_ofs,
                             int64_t start_i_in_parent,
                             int32_t start_depth) noexcept {
    if ((base == nullptr && cap > 0) || cap > kMaxSliceLen ||
        used_size > kMaxSliceLen || root_ofs > kMaxSliceLen ||
        start_node_ofs > kMaxSliceLen ||
        key.size() > kMaxSliceLen || (!is_append && key.data() == nullptr && !key.empty()) ||
        val_len > kMaxSliceLen || align_bytes > kMaxSliceLen ||
        (has_payload && val_ptr == nullptr && val_len > 0)) [[unlikely]] {
        return WriteResult{-1, used_size, 0, 0, -1, 0, 0, -9, false};
    }
    const telos_slice_u8 key_slice =
        (!is_append && !key.empty()) ? make_slice(key) : telos_slice_u8{nullptr, 0};
    const telos_slice_u8 val_slice =
        (has_payload && val_len > 0) ? make_slice(val_ptr, val_len) : telos_slice_u8{nullptr, 0};
    const auto res = ::lite3_telos_set_entry(
        make_mut_slice(base, cap),
        static_cast<int64_t>(used_size),
        static_cast<int64_t>(root_ofs),
        key_slice,
        key_hash,
        val_type,
        val_slice,
        static_cast<int64_t>(val_len),
        static_cast<int64_t>(align_bytes),
        has_payload,
        is_append,
        bump_gen,
        static_cast<int64_t>(start_node_ofs),
        start_parent_ofs,
        start_i_in_parent,
        start_depth);
    if (res.tag != 0) {
        return WriteResult{-1, used_size, 0, 0, -1, 0, 0, res.payload.err, false};
    }
    return WriteResult{
        res.payload.ok.status,
        static_cast<size_t>(res.payload.ok.new_used_size),
        static_cast<size_t>(res.payload.ok.val_ofs),
        static_cast<size_t>(res.payload.ok.needed_bytes),
        res.payload.ok.resume_parent_ofs,
        res.payload.ok.resume_i_in_parent,
        res.payload.ok.resume_depth,
        0,
        true,
    };
}

inline WriteResult arr_append_entry(uint8_t* base,
                                    size_t cap,
                                    size_t used_size,
                                    size_t root_ofs,
                                    uint8_t val_type,
                                    const uint8_t* val_ptr,
                                    size_t val_len,
                                    bool has_payload) noexcept {
    if ((base == nullptr && cap > 0) || cap > kMaxSliceLen ||
        used_size > kMaxSliceLen || root_ofs > kMaxSliceLen ||
        val_len > kMaxSliceLen ||
        (has_payload && val_ptr == nullptr && val_len > 0)) [[unlikely]] {
        return WriteResult{-1, used_size, 0, 0, -1, 0, 0, -9, false};
    }
    const telos_slice_u8 val_slice =
        (has_payload && val_len > 0) ? make_slice(val_ptr, val_len) : telos_slice_u8{nullptr, 0};
    const auto res = ::lite3_telos_arr_append_entry(
        make_mut_slice(base, cap),
        static_cast<int64_t>(used_size),
        static_cast<int64_t>(root_ofs),
        val_type,
        val_slice,
        static_cast<int64_t>(val_len),
        has_payload);
    if (res.tag != 0) {
        return WriteResult{-1, used_size, 0, 0, -1, 0, 0, res.payload.err, false};
    }
    return WriteResult{
        res.payload.ok.status,
        static_cast<size_t>(res.payload.ok.new_used_size),
        static_cast<size_t>(res.payload.ok.val_ofs),
        static_cast<size_t>(res.payload.ok.needed_bytes),
        res.payload.ok.resume_parent_ofs,
        res.payload.ok.resume_i_in_parent,
        res.payload.ok.resume_depth,
        0,
        true,
    };
}

inline EraseResult erase_key(uint8_t* base,
                             size_t cap,
                             size_t used_size,
                             size_t root_ofs,
                             std::string_view key,
                             uint32_t key_hash) noexcept {
    if ((base == nullptr && cap > 0) || cap > kMaxSliceLen ||
        used_size > kMaxSliceLen || root_ofs > kMaxSliceLen ||
        key.size() > kMaxSliceLen || (key.data() == nullptr && !key.empty())) [[unlikely]] {
        return EraseResult{false, -2, false};
    }
    const telos_slice_u8 key_slice =
        !key.empty() ? make_slice(key) : telos_slice_u8{nullptr, 0};
    const auto res = ::lite3_telos_erase_key(
        make_mut_slice(base, cap),
        static_cast<int64_t>(used_size),
        static_cast<int64_t>(root_ofs),
        key_slice,
        key_hash);
    if (res.tag != 0) {
        return EraseResult{false, res.payload.err, false};
    }
    return EraseResult{res.payload.ok, 0, true};
}

} // namespace lite3cpp::telos_shim

#endif // LITE3CPP_USE_TELOS

#endif // LITE3CPP_TELOS_SHIM_HPP
