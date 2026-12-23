#include "node.hpp"
#ifdef LITE3CPP_USE_TELOS
#include "morphe_telos_shim.hpp"
#endif

namespace lite3cpp {

namespace detail {

size_t key_tag_byte_count_runtime(size_t klen_with_null) noexcept {
#ifdef LITE3CPP_USE_TELOS
    return telos_shim::key_tag_byte_count(klen_with_null);
#else
    return legacy::key_tag_byte_count(klen_with_null);
#endif
}

} // namespace detail

size_t encode_key_tag(uint8_t* dst, size_t key_len) noexcept {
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

bool decode_key_tag(const uint8_t* base, size_t bound, size_t vo,
                    uint32_t& klen_with_null, size_t& tag_bytes) noexcept {
#ifdef LITE3CPP_USE_TELOS
    return telos_shim::decode_key_tag(base, bound, vo, klen_with_null, tag_bytes);
#else
    return legacy::decode_key_tag(base, bound, vo, klen_with_null, tag_bytes);
#endif
}

} // namespace lite3cpp
