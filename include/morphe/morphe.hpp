#pragma once

// Morphe (formerly lite3-cpp) — Zero-copy, Telos-verified B-tree binary format umbrella header.
// Preserves 100% backward compatibility with ::lite3cpp::*.

#include "buffer.hpp"
#include "buffer_view.hpp"
#include "document.hpp"
#include "iterator.hpp"
#include "json.hpp"
#include "utils/hash.hpp"
#include "utils/hex.hpp"

namespace morphe {

using namespace ::lite3cpp;
namespace json = ::lite3cpp::lite3_json;
namespace utils = ::lite3cpp::utils;
namespace literals = ::lite3cpp::literals;

} // namespace morphe
