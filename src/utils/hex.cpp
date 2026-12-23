#include "utils/hex.hpp"
#ifdef LITE3CPP_USE_TELOS
#include "morphe_telos_shim.hpp"
#endif
#include <array>
#include <cstring>
#include <limits>

namespace lite3cpp::legacy {

namespace {
constexpr std::array<char, 512> make_hex_pairs() noexcept {
  constexpr char digits[] = "0123456789abcdef";
  std::array<char, 512> lut{};
  for (size_t i = 0; i < 256; ++i) {
    lut[i * 2] = digits[(i >> 4) & 0x0Fu];
    lut[i * 2 + 1] = digits[i & 0x0Fu];
  }
  return lut;
}
constexpr std::array<char, 512> kHexPairs = make_hex_pairs();

unsigned char hex_char_to_int(char c) {
  if (c >= '0' && c <= '9') return static_cast<unsigned char>(c - '0');
  if (c >= 'a' && c <= 'f') return static_cast<unsigned char>(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return static_cast<unsigned char>(c - 'A' + 10);
  throw std::runtime_error("Invalid hex character");
}
} // namespace

std::vector<std::byte> hex_decode(std::string_view hex_string) {
  if (hex_string.length() % 2 != 0) {
    throw std::runtime_error("Hex string length must be even.");
  }

  std::vector<std::byte> bytes;
  bytes.reserve(hex_string.length() / 2);

  for (size_t i = 0; i < hex_string.length(); i += 2) {
    unsigned char high_nibble = hex_char_to_int(hex_string[i]);
    unsigned char low_nibble = hex_char_to_int(hex_string[i + 1]);
    bytes.push_back(static_cast<std::byte>((high_nibble << 4) | low_nibble));
  }
  return bytes;
}

std::string hex_encode(std::span<const std::byte> data) {
  if (data.size() > (std::string{}.max_size() / 2)) {
    throw std::length_error("hex_encode size overflow");
  }
  std::string out(data.size() * 2, '\0');
  char *dst = out.data();
  for (size_t i = 0; i < data.size(); ++i) {
    const auto idx =
        static_cast<size_t>(std::to_integer<unsigned char>(data[i])) * 2;
    std::memcpy(dst + i * 2, &kHexPairs[idx], 2);
  }
  return out;
}

} // namespace lite3cpp::legacy

namespace lite3cpp::utils {

std::vector<std::byte> hex_decode(std::string_view hex_string) {
#ifdef LITE3CPP_USE_TELOS
  if (hex_string.size() > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
    throw std::length_error("hex_decode size overflow");
  }
  if (hex_string.length() % 2 != 0) {
    throw std::runtime_error("Hex string length must be even.");
  }
  std::vector<std::byte> bytes(hex_string.length() / 2);
  const auto res = telos_shim::hex_decode(hex_string, bytes.data(), bytes.size());
  if (res.tag != 0) {
    if (res.payload.err == -1) {
      throw std::runtime_error("Hex string length must be even.");
    }
    if (res.payload.err == -2) {
      throw std::runtime_error("Invalid hex character");
    }
    throw std::runtime_error("Hex decode output buffer too small");
  }
  return bytes;
#else
  return legacy::hex_decode(hex_string);
#endif
}

std::string hex_encode(std::span<const std::byte> data) {
#ifdef LITE3CPP_USE_TELOS
  if (data.size() > (std::string{}.max_size() / 2) ||
      data.size() > static_cast<size_t>(std::numeric_limits<int64_t>::max() / 2)) {
    throw std::length_error("hex_encode size overflow");
  }
  std::string out(data.size() * 2, '\0');
  const auto res = telos_shim::hex_encode(data, out.data(), out.size());
  if (res.tag != 0) {
    throw std::length_error("hex_encode size overflow");
  }
  return out;
#else
  return legacy::hex_encode(data);
#endif
}

} // namespace lite3cpp::utils
