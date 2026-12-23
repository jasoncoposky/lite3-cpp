#include "utils/hash.hpp"
#ifdef LITE3CPP_USE_TELOS
#include "morphe_telos_shim.hpp"
#endif

namespace lite3cpp {

namespace detail {

uint32_t djb2_hash_runtime(std::string_view key) noexcept {
#ifdef LITE3CPP_USE_TELOS
  return telos_shim::djb2_hash(key);
#else
  return legacy::djb2_hash(key);
#endif
}

} // namespace detail

namespace {

using namespace lite3cpp::literals;

static_assert(utils::djb2_hash("") == 5381u);
static_assert(""_hk.hash == 5381u);
static_assert("objPath"_hk.hash == utils::djb2_hash("objPath"));
static_assert(utils::djb2_hash("\x80") ==
              ((5381u << 5) + 5381u) +
                  static_cast<uint32_t>(static_cast<int>('\x80')));

} // namespace
} // namespace lite3cpp
