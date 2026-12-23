#ifndef LITE3CPP_PACKED_NODE_LAYOUT_HPP
#define LITE3CPP_PACKED_NODE_LAYOUT_HPP

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include "config.hpp"

#ifdef LITE3CPP_USE_TELOS
#include "lite3_telos_shim.hpp"
#endif

namespace lite3cpp {

#pragma pack(push, 1)
    struct PackedNodeLayout {
        uint32_t gen_type;
        uint32_t hashes[config::node_key_count];
        uint32_t size_kc;
        union {
            uint32_t kv_ofs[config::node_key_count];
            uint32_t kv_offsets[config::node_key_count];
        };
        union {
            uint32_t child_ofs[config::node_key_count + 1];
            uint32_t child_offsets[config::node_key_count + 1];
        };
    };
#pragma pack(pop)

    static_assert(sizeof(PackedNodeLayout) == config::node_size,
                  "PackedNodeLayout size mismatch");

    namespace legacy {

    constexpr size_t key_tag_byte_count(size_t klen_with_null) noexcept {
        if (klen_with_null < (1u << 6)) return 1;
        if (klen_with_null < (1u << 14)) return 2;
        if (klen_with_null < (1u << 22)) return 3;
        return 4;
    }

    inline size_t encode_key_tag(uint8_t* dst, size_t key_len) noexcept {
        const uint32_t klen = static_cast<uint32_t>(key_len + 1);
        if (klen < (1u << 6)) [[likely]] {
            dst[0] = static_cast<uint8_t>(klen << 2);
            return 1;
        }
        const size_t tb = key_tag_byte_count(klen);
        const uint32_t raw = (klen << 2) | static_cast<uint32_t>(tb - 1);
        for (size_t b = 0; b < tb; ++b) {
            dst[b] = static_cast<uint8_t>((raw >> (b * 8)) & 0xFFu);
        }
        return tb;
    }

    inline bool decode_key_tag(const uint8_t* base, size_t bound, size_t vo,
                               uint32_t& klen_with_null, size_t& tag_bytes) noexcept {
        if (base == nullptr || vo >= bound) [[unlikely]] return false;
        const uint8_t first = base[vo];
        const size_t tb = static_cast<size_t>(first & 0x03u) + 1u;
        uint32_t klen;
        if (tb == 1) [[likely]] {
            klen = static_cast<uint32_t>(first >> 2);
        } else {
            if (vo + tb > bound) [[unlikely]] return false;
            uint32_t raw = first;
            for (size_t b = 1; b < tb; ++b) {
                raw |= static_cast<uint32_t>(base[vo + b]) << (b * 8);
            }
            klen = raw >> 2;
        }
        if (klen == 0 || vo + tb + klen > bound) [[unlikely]] return false;
        klen_with_null = klen;
        tag_bytes = tb;
        return true;
    }

    } // namespace legacy

    constexpr size_t key_tag_byte_count(size_t klen_with_null) noexcept {
#ifdef LITE3CPP_USE_TELOS
        if (!std::is_constant_evaluated()) {
            return telos_shim::key_tag_byte_count(klen_with_null);
        }
#endif
        return legacy::key_tag_byte_count(klen_with_null);
    }

    inline size_t encode_key_tag(uint8_t* dst, size_t key_len) noexcept {
#ifdef LITE3CPP_USE_TELOS
        if (dst == nullptr || key_len > 0x3FFFFFFEu) [[unlikely]] {
            return 0u;
        }
        const size_t cap = legacy::key_tag_byte_count(key_len + 1u);
        const auto res = telos_shim::encode_key_tag(dst, cap, key_len);
        return (res.tag == 0) ? static_cast<size_t>(res.payload.ok) : 0u;
#else
        return legacy::encode_key_tag(dst, key_len);
#endif
    }

    inline bool decode_key_tag(const uint8_t* base, size_t bound, size_t vo,
                               uint32_t& klen_with_null, size_t& tag_bytes) noexcept {
#ifdef LITE3CPP_USE_TELOS
        return telos_shim::decode_key_tag(base, bound, vo, klen_with_null, tag_bytes);
#else
        return legacy::decode_key_tag(base, bound, vo, klen_with_null, tag_bytes);
#endif
    }

} // namespace lite3cpp

#endif // LITE3CPP_PACKED_NODE_LAYOUT_HPP
