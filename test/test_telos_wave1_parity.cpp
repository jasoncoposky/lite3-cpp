#include <gtest/gtest.h>

#include "morphe/morphe.hpp"
#include "packed_node_layout.hpp"
#include "utils/hash.hpp"
#include "utils/hex.hpp"
#ifdef LITE3CPP_USE_TELOS
#include "morphe_telos_shim.hpp"
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace lite3cpp;
using namespace lite3cpp::literals;

// Verify compile-time constexpr & consteval evaluation still works under both ON and OFF.
static_assert(utils::djb2_hash("") == 5381u);
static_assert(utils::djb2_hash("\x80") == legacy::djb2_hash("\x80"));
static_assert("objPath"_hk.hash == legacy::djb2_hash("objPath"));
static_assert(key_tag_byte_count(63) == 1);
static_assert(key_tag_byte_count(64) == 2);
static_assert(key_tag_byte_count(16383) == 2);
static_assert(key_tag_byte_count(16384) == 3);
static_assert(key_tag_byte_count(4194303) == 3);
static_assert(key_tag_byte_count(4194304) == 4);

TEST(TelosWave1ParityTest, Djb2HashRuntimeParityAndEdgeCases) {
    // Empty and nullptr empty string_view
    EXPECT_EQ(utils::djb2_hash(""), legacy::djb2_hash(""));
    EXPECT_EQ(utils::djb2_hash(""), 5381u);
    const std::string_view null_empty(nullptr, 0);
    EXPECT_EQ(utils::djb2_hash(null_empty), legacy::djb2_hash(null_empty));
    EXPECT_EQ(utils::djb2_hash(null_empty), 5381u);

    // ASCII & UTF-8 keys
    const std::array<std::string_view, 6> samples = {
        "a",
        "objPath",
        "hello world",
        "caf\xC3\xA9",
        "\xF0\x9F\x9A\x80",
        "very_long_key_with_mixed_ASCII_1234567890_and_utf8_\xE2\x9C\x93",
    };
    for (std::string_view s : samples) {
        EXPECT_EQ(utils::djb2_hash(s), legacy::djb2_hash(s)) << "key=" << s;
    }

    // Every single byte 0x00..0xFF individually (explicitly checking high-bit 0x80..0xFF)
    for (int b = 0; b < 256; ++b) {
        char ch = static_cast<char>(static_cast<unsigned char>(b));
        std::string_view sv(&ch, 1);
        EXPECT_EQ(utils::djb2_hash(sv), legacy::djb2_hash(sv)) << "byte=" << b;
    }

    // All 256 bytes concatenated + long 512-byte wrapping key
    std::string all_bytes;
    all_bytes.reserve(256);
    for (int b = 0; b < 256; ++b) {
        all_bytes.push_back(static_cast<char>(static_cast<unsigned char>(b)));
    }
    EXPECT_EQ(utils::djb2_hash(all_bytes), legacy::djb2_hash(all_bytes));

    std::string long_key = all_bytes + all_bytes;
    EXPECT_EQ(utils::djb2_hash(long_key), legacy::djb2_hash(long_key));

#ifdef LITE3CPP_USE_TELOS
    // Direct shim soundness guard: non-empty null pointer must not dereference.
    const std::string_view bad_null(nullptr, 5);
    EXPECT_EQ(telos_shim::djb2_hash(bad_null), 5381u);
#endif
}

TEST(TelosWave1ParityTest, HexEncodeDecodeParityAndEdgeCases) {
    // Empty input
    EXPECT_EQ(utils::hex_encode({}), legacy::hex_encode({}));
    EXPECT_TRUE(utils::hex_encode({}).empty());
    EXPECT_EQ(utils::hex_decode(""), legacy::hex_decode(""));
    EXPECT_TRUE(utils::hex_decode("").empty());

    // All 256 byte values round-trip & parity
    std::vector<std::byte> all_bytes(256);
    for (size_t i = 0; i < 256; ++i) {
        all_bytes[i] = static_cast<std::byte>(i);
    }
    const std::string enc = utils::hex_encode(all_bytes);
    const std::string enc_legacy = legacy::hex_encode(all_bytes);
    EXPECT_EQ(enc, enc_legacy);
    EXPECT_EQ(enc.size(), 512u);

    const auto dec = utils::hex_decode(enc);
    const auto dec_legacy = legacy::hex_decode(enc);
    EXPECT_EQ(dec, dec_legacy);
    EXPECT_EQ(dec, all_bytes);

    // Uppercase, lowercase, and mixed-case hex decoding parity
    const std::string_view mixed = "0123456789abcdefABCDEFdeadBEEF00ff";
    EXPECT_EQ(utils::hex_decode(mixed), legacy::hex_decode(mixed));

    // Odd-length inputs: exact exception type and message parity
    for (std::string_view odd : {"a", "0", "abc", "deadbee"}) {
        try {
            (void)utils::hex_decode(odd);
            FAIL() << "Expected std::runtime_error for odd input: " << odd;
        } catch (const std::runtime_error& e) {
            EXPECT_STREQ(e.what(), "Hex string length must be even.");
        }
        EXPECT_THROW((void)legacy::hex_decode(odd), std::runtime_error);
    }

    // Invalid boundary chars in both high and low nibble positions
    const std::array<char, 8> bad_chars = {'\x00', '/', ':', '@', 'G', '`', 'g', '\x7F'};
    for (char bad : bad_chars) {
        std::string hi_bad;
        hi_bad.push_back(bad);
        hi_bad.push_back('0');
        try {
            (void)utils::hex_decode(hi_bad);
            FAIL() << "Expected std::runtime_error for high nibble char: " << static_cast<int>(bad);
        } catch (const std::runtime_error& e) {
            EXPECT_STREQ(e.what(), "Invalid hex character");
        }
        EXPECT_THROW((void)legacy::hex_decode(hi_bad), std::runtime_error);

        std::string lo_bad;
        lo_bad.push_back('0');
        lo_bad.push_back(bad);
        try {
            (void)utils::hex_decode(lo_bad);
            FAIL() << "Expected std::runtime_error for low nibble char: " << static_cast<int>(bad);
        } catch (const std::runtime_error& e) {
            EXPECT_STREQ(e.what(), "Invalid hex character");
        }
        EXPECT_THROW((void)legacy::hex_decode(lo_bad), std::runtime_error);
    }

    // High-bit 0xFF char in hex_decode
    {
        std::string ff_bad;
        ff_bad.push_back(static_cast<char>(0xFFu));
        ff_bad.push_back('a');
        try {
            (void)utils::hex_decode(ff_bad);
            FAIL() << "Expected std::runtime_error for 0xFF char";
        } catch (const std::runtime_error& e) {
            EXPECT_STREQ(e.what(), "Invalid hex character");
        }
        EXPECT_THROW((void)legacy::hex_decode(ff_bad), std::runtime_error);
    }

#ifdef LITE3CPP_USE_TELOS
    // Direct telos_shim error code & null/negative-length guard tests
    std::array<char, 4> enc_buf{};
    std::array<std::byte, 4> dec_buf{};

    // Odd length -> Err(-1)
    auto r_odd = telos_shim::hex_decode("abc", dec_buf.data(), dec_buf.size());
    EXPECT_NE(r_odd.tag, 0);
    EXPECT_EQ(r_odd.payload.err, -1);

    // Invalid char -> Err(-2)
    auto r_inv = telos_shim::hex_decode("0g", dec_buf.data(), dec_buf.size());
    EXPECT_NE(r_inv.tag, 0);
    EXPECT_EQ(r_inv.payload.err, -2);

    // Output buffer too small -> Err(-3)
    auto r_small_dec = telos_shim::hex_decode("deadbeef", dec_buf.data(), 3);
    EXPECT_NE(r_small_dec.tag, 0);
    EXPECT_EQ(r_small_dec.payload.err, -3);

    std::array<std::byte, 3> three_bytes = {
        std::byte{0x01}, std::byte{0x02}, std::byte{0x03}};
    auto r_small_enc = telos_shim::hex_encode(three_bytes, enc_buf.data(), 4);
    EXPECT_NE(r_small_enc.tag, 0);
    EXPECT_EQ(r_small_enc.payload.err, -3);

    // Null non-empty pointer guards -> Err(-3)
    auto r_null_enc_dst = telos_shim::hex_encode(three_bytes, nullptr, 6);
    EXPECT_NE(r_null_enc_dst.tag, 0);
    EXPECT_EQ(r_null_enc_dst.payload.err, -3);

    auto r_null_dec_dst = telos_shim::hex_decode("abcd", nullptr, 2);
    EXPECT_NE(r_null_dec_dst.tag, 0);
    EXPECT_EQ(r_null_dec_dst.payload.err, -3);

    auto r_null_dec_src = telos_shim::hex_decode(std::string_view(nullptr, 2), dec_buf.data(), 2);
    EXPECT_NE(r_null_dec_src.tag, 0);
    EXPECT_EQ(r_null_dec_src.payload.err, -3);

    // Empty null-pointer calls succeed with Ok(0)
    auto r_empty_enc = telos_shim::hex_encode({}, nullptr, 0);
    EXPECT_EQ(r_empty_enc.tag, 0);
    EXPECT_EQ(r_empty_enc.payload.ok, 0);

    auto r_empty_dec = telos_shim::hex_decode(std::string_view(nullptr, 0), nullptr, 0);
    EXPECT_EQ(r_empty_dec.tag, 0);
    EXPECT_EQ(r_empty_dec.payload.ok, 0);
#endif
}

TEST(TelosWave1ParityTest, KeyTagVarintBoundariesAndEdgeCases) {
    // key_tag_byte_count parity at every varint threshold
    const std::array<size_t, 16> count_inputs = {
        0u, 1u, 62u, 63u, 64u, 65u,
        16382u, 16383u, 16384u, 16385u,
        4194302u, 4194303u, 4194304u, 4194305u,
        0x3FFFFFFFu, 0xFFFFFFFFu,
    };
    for (size_t klen : count_inputs) {
        EXPECT_EQ(key_tag_byte_count(klen), legacy::key_tag_byte_count(klen))
            << "klen=" << klen;
    }

    // encode_key_tag parity across all 1/2/3/4-byte varint boundaries including max 30-bit value
    const std::array<size_t, 16> encode_lens = {
        0u, 1u, 61u, 62u, 63u, 64u,
        16381u, 16382u, 16383u, 16384u,
        4194301u, 4194302u, 4194303u, 4194304u,
        0x3FFFFFFDu, 0x3FFFFFFEu,
    };
    for (size_t key_len : encode_lens) {
        std::array<uint8_t, 8> actual_buf{};
        std::array<uint8_t, 8> legacy_buf{};
        actual_buf.fill(0xAAu);
        legacy_buf.fill(0xAAu);

        const size_t tb_actual = encode_key_tag(actual_buf.data(), key_len);
        const size_t tb_legacy = legacy::encode_key_tag(legacy_buf.data(), key_len);
        EXPECT_EQ(tb_actual, tb_legacy) << "key_len=" << key_len;
        EXPECT_EQ(actual_buf, legacy_buf) << "key_len=" << key_len;
    }

    // Round-trip decode_key_tag parity for 1, 2, 3, and 4-byte tags at vo=0 and vo=5
    const std::array<size_t, 6> roundtrip_lens = {0u, 62u, 63u, 16382u, 16383u, 65536u};
    for (size_t key_len : roundtrip_lens) {
        std::array<uint8_t, 4> tag{};
        const size_t tb = encode_key_tag(tag.data(), key_len);
        ASSERT_GE(tb, 1u);
        ASSERT_LE(tb, 4u);

        const size_t klen_with_null = key_len + 1u;
        for (size_t vo : {size_t{0}, size_t{5}}) {
            std::vector<uint8_t> buf(vo + tb + klen_with_null, 0x55u);
            std::memcpy(buf.data() + vo, tag.data(), tb);

            uint32_t k_act = 0, k_leg = 0;
            size_t tb_act = 0, tb_leg = 0;
            EXPECT_TRUE(decode_key_tag(buf.data(), buf.size(), vo, k_act, tb_act));
            EXPECT_TRUE(legacy::decode_key_tag(buf.data(), buf.size(), vo, k_leg, tb_leg));
            EXPECT_EQ(k_act, k_leg);
            EXPECT_EQ(tb_act, tb_leg);
            EXPECT_EQ(k_act, static_cast<uint32_t>(klen_with_null));
            EXPECT_EQ(tb_act, tb);

            // Truncated payload by 1 byte -> must fail identically
            EXPECT_FALSE(decode_key_tag(buf.data(), buf.size() - 1u, vo, k_act, tb_act));
            EXPECT_FALSE(legacy::decode_key_tag(buf.data(), buf.size() - 1u, vo, k_leg, tb_leg));

            // Truncated varint header (when tb > 1) -> must fail identically
            if (tb > 1u) {
                EXPECT_FALSE(decode_key_tag(buf.data(), vo + tb - 1u, vo, k_act, tb_act));
                EXPECT_FALSE(legacy::decode_key_tag(buf.data(), vo + tb - 1u, vo, k_leg, tb_leg));
            }
        }
    }

    // Malformed klen == 0 tags for all 4 tag widths
    const std::array<std::vector<uint8_t>, 4> zero_klen_tags = {{
        {0x00u, 0x00u},
        {0x01u, 0x00u, 0x00u},
        {0x02u, 0x00u, 0x00u, 0x00u},
        {0x03u, 0x00u, 0x00u, 0x00u, 0x00u},
    }};
    for (const auto& bad : zero_klen_tags) {
        uint32_t k_act = 99, k_leg = 99;
        size_t tb_act = 99, tb_leg = 99;
        EXPECT_FALSE(decode_key_tag(bad.data(), bad.size(), 0, k_act, tb_act));
        EXPECT_FALSE(legacy::decode_key_tag(bad.data(), bad.size(), 0, k_leg, tb_leg));
    }

    // Out-of-bounds vo and nullptr base guards
    {
        std::array<uint8_t, 4> small = {0x04u, 'a', '\0', 0x00u};
        uint32_t k = 0;
        size_t tb = 0;
        EXPECT_FALSE(decode_key_tag(small.data(), small.size(), small.size(), k, tb));
        EXPECT_FALSE(legacy::decode_key_tag(small.data(), small.size(), small.size(), k, tb));
        EXPECT_FALSE(decode_key_tag(small.data(), small.size(), small.size() + 10u, k, tb));
        EXPECT_FALSE(legacy::decode_key_tag(small.data(), small.size(), small.size() + 10u, k, tb));
        EXPECT_FALSE(decode_key_tag(nullptr, 10, 0, k, tb));
        EXPECT_FALSE(legacy::decode_key_tag(nullptr, 10, 0, k, tb));
        EXPECT_FALSE(decode_key_tag(nullptr, 0, 0, k, tb));
        EXPECT_FALSE(legacy::decode_key_tag(nullptr, 0, 0, k, tb));
    }

#ifdef LITE3CPP_USE_TELOS
    // Direct telos_shim::encode_key_tag boundary, overflow rejection & buffer guards
    std::array<uint8_t, 4> dst{};

    // Max valid 30-bit key_len = 0x3FFFFFFE -> Ok(4)
    auto r_max = telos_shim::encode_key_tag(dst.data(), dst.size(), 0x3FFFFFFEu);
    EXPECT_EQ(r_max.tag, 0);
    EXPECT_EQ(r_max.payload.ok, 4u);
    EXPECT_EQ(dst[0], 0xFFu);
    EXPECT_EQ(dst[1], 0xFFu);
    EXPECT_EQ(dst[2], 0xFFu);
    EXPECT_EQ(dst[3], 0xFFu);

    // Overflowing key_len = 0x3FFFFFFF -> Err(-1)
    auto r_over1 = telos_shim::encode_key_tag(dst.data(), dst.size(), 0x3FFFFFFFu);
    EXPECT_NE(r_over1.tag, 0);
    EXPECT_EQ(r_over1.payload.err, -1);

    // UINT64_MAX -> Err(-1) (no u64 wraparound!)
    auto r_over_max = telos_shim::encode_key_tag(
        dst.data(), dst.size(), std::numeric_limits<size_t>::max());
    EXPECT_NE(r_over_max.tag, 0);
    EXPECT_EQ(r_over_max.payload.err, -1);

    // Wrapper rejects nullptr / oversized key_len cleanly with 0
    EXPECT_EQ(encode_key_tag(nullptr, 5u), 0u);
    EXPECT_EQ(encode_key_tag(dst.data(), 0x3FFFFFFFu), 0u);

    // Insufficient dst_cap -> Err(-3)
    auto r_cap0 = telos_shim::encode_key_tag(dst.data(), 0, 5u);
    EXPECT_NE(r_cap0.tag, 0);
    EXPECT_EQ(r_cap0.payload.err, -3);

    auto r_cap1 = telos_shim::encode_key_tag(dst.data(), 1, 63u);
    EXPECT_NE(r_cap1.tag, 0);
    EXPECT_EQ(r_cap1.payload.err, -3);

    auto r_cap2 = telos_shim::encode_key_tag(dst.data(), 2, 16383u);
    EXPECT_NE(r_cap2.tag, 0);
    EXPECT_EQ(r_cap2.payload.err, -3);

    auto r_cap3 = telos_shim::encode_key_tag(dst.data(), 3, 4194303u);
    EXPECT_NE(r_cap3.tag, 0);
    EXPECT_EQ(r_cap3.payload.err, -3);

    // Null non-empty dst guard -> Err(-3)
    auto r_null_dst = telos_shim::encode_key_tag(nullptr, 4, 5u);
    EXPECT_NE(r_null_dst.tag, 0);
    EXPECT_EQ(r_null_dst.payload.err, -3);
#endif
}

TEST(TelosWave1ParityTest, MorpheNamespaceAliasApi) {
    using namespace morphe::literals;

    constexpr morphe::HashedKey k_count = "count"_hk;
    constexpr morphe::HashedKey k_label = morphe::literals::operator""_hk("label", 5);
    static_assert(k_count.hash == morphe::utils::djb2_hash("count"));
    static_assert(k_label.hash == morphe::utils::djb2_hash("label"));
    EXPECT_EQ(morphe::utils::djb2_hash("count"), lite3cpp::utils::djb2_hash("count"));

    const std::array<std::byte, 2> raw = {std::byte{0xde}, std::byte{0xad}};
    EXPECT_EQ(morphe::utils::hex_encode(raw), "dead");

    morphe::Buffer buf;
    buf.init_object();
    buf.set_i64(0, k_count, 42);
    buf.set_str(0, k_label, "morphe");

    const morphe::BufferView view = buf.view();
    ASSERT_FALSE(view.empty());
    EXPECT_EQ(view.try_get_i64(0, k_count), 42);
    EXPECT_EQ(view.try_get_str(0, k_label), std::string_view("morphe"));

    morphe::Document doc;
    auto root = doc.root_obj();
    root["count"] = static_cast<int64_t>(42);
    root["label"] = "morphe";

    const std::string json_str = morphe::json::to_json_string(doc.buffer());
    EXPECT_NE(json_str.find("\"count\":42"), std::string::npos);
    EXPECT_NE(json_str.find("\"label\":\"morphe\""), std::string::npos);
}

} // namespace
