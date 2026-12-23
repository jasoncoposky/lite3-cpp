#include <gtest/gtest.h>

#include "buffer.hpp"
#include "buffer_view.hpp"
#include "exception.hpp"
#include "json.hpp"
#include "lite3_legacy_oracle.hpp"
#include "lite3_telos_shim.hpp"
#include "node.hpp"
#include "packed_node_layout.hpp"
#include "utils/hash.hpp"
#include "utils/hex.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

using namespace lite3cpp;
using namespace lite3cpp::literals;

template <typename T>
void expect_opt_eq(const std::optional<T>& a,
                   const std::optional<T>& b,
                   const std::string& ctx) {
    ASSERT_EQ(a.has_value(), b.has_value()) << ctx;
    if (a.has_value()) {
        EXPECT_EQ(*a, *b) << ctx;
    }
}

void expect_opt_f64_bit_exact(const std::optional<double>& a,
                              const std::optional<double>& b,
                              const std::string& ctx) {
    ASSERT_EQ(a.has_value(), b.has_value()) << ctx;
    if (a.has_value()) {
        const double va = *a;
        const double vb = *b;
        EXPECT_EQ(std::memcmp(&va, &vb, sizeof(double)), 0)
            << ctx << " bits_a=0x" << std::hex << std::bit_cast<uint64_t>(va)
            << " bits_b=0x" << std::bit_cast<uint64_t>(vb);
    }
}

void expect_opt_bytes_eq(const std::optional<std::span<const std::byte>>& a,
                         const std::optional<std::span<const std::byte>>& b,
                         const std::string& ctx) {
    ASSERT_EQ(a.has_value(), b.has_value()) << ctx;
    if (a.has_value()) {
        ASSERT_EQ(a->size(), b->size()) << ctx;
        if (!a->empty()) {
            EXPECT_EQ(std::memcmp(a->data(), b->data(), a->size()), 0) << ctx;
        }
    }
}

void expect_view_value_eq(const ViewValue& a,
                          const ViewValue& b,
                          const std::string& ctx) {
    ASSERT_EQ(a.type, b.type) << ctx;
    switch (a.type) {
        case Type::Null:
        case Type::Invalid:
            break;
        case Type::Bool:
            EXPECT_EQ(a.scalar.b, b.scalar.b) << ctx;
            break;
        case Type::Int64:
            EXPECT_EQ(a.scalar.i64, b.scalar.i64) << ctx;
            break;
        case Type::Float64:
            EXPECT_EQ(std::memcmp(&a.scalar.f64, &b.scalar.f64, sizeof(double)), 0) << ctx;
            break;
        case Type::String:
            EXPECT_EQ(a.str, b.str) << ctx;
            break;
        case Type::Bytes:
            ASSERT_EQ(a.bytes.size(), b.bytes.size()) << ctx;
            if (!a.bytes.empty()) {
                EXPECT_EQ(std::memcmp(a.bytes.data(), b.bytes.data(), a.bytes.size()), 0) << ctx;
            }
            break;
        case Type::Object:
        case Type::Array:
            EXPECT_EQ(a.scalar.node_ofs, b.scalar.node_ofs) << ctx;
            break;
        default:
            FAIL() << "Unexpected Type in ViewValue: " << static_cast<int>(a.type);
    }
}

void compare_object_key_all_ops(const BufferView& telos_view,
                                const legacy::BufferViewLegacy& leg_view,
                                size_t ofs,
                                const HashedKey& hk,
                                const std::string& ctx) {
    EXPECT_EQ(telos_view.get_type_noexcept(ofs, hk), leg_view.get_type_noexcept(ofs, hk)) << ctx;
    expect_view_value_eq(telos_view.try_get_value(ofs, hk), leg_view.try_get_value(ofs, hk), ctx);
    expect_opt_eq(telos_view.try_get_bool(ofs, hk), leg_view.try_get_bool(ofs, hk), ctx + " bool");
    expect_opt_eq(telos_view.try_get_i64(ofs, hk), leg_view.try_get_i64(ofs, hk), ctx + " i64");
    expect_opt_f64_bit_exact(telos_view.try_get_f64(ofs, hk), leg_view.try_get_f64(ofs, hk), ctx + " f64");
    expect_opt_eq(telos_view.try_get_str(ofs, hk), leg_view.try_get_str(ofs, hk), ctx + " str");
    expect_opt_bytes_eq(telos_view.try_get_bytes(ofs, hk), leg_view.try_get_bytes(ofs, hk), ctx + " bytes");
    expect_opt_eq(telos_view.try_get_obj(ofs, hk), leg_view.try_get_obj(ofs, hk), ctx + " obj");
    expect_opt_eq(telos_view.try_get_arr(ofs, hk), leg_view.try_get_arr(ofs, hk), ctx + " arr");
}

void compare_array_index_all_ops(const BufferView& telos_view,
                                 const legacy::BufferViewLegacy& leg_view,
                                 size_t ofs,
                                 uint32_t idx,
                                 const std::string& ctx) {
    expect_opt_eq(telos_view.arr_try_get_bool(ofs, idx), leg_view.arr_try_get_bool(ofs, idx), ctx + " bool");
    expect_opt_eq(telos_view.arr_try_get_i64(ofs, idx), leg_view.arr_try_get_i64(ofs, idx), ctx + " i64");
    expect_opt_f64_bit_exact(telos_view.arr_try_get_f64(ofs, idx), leg_view.arr_try_get_f64(ofs, idx), ctx + " f64");
    expect_opt_eq(telos_view.arr_try_get_str(ofs, idx), leg_view.arr_try_get_str(ofs, idx), ctx + " str");
    expect_opt_bytes_eq(telos_view.arr_try_get_bytes(ofs, idx), leg_view.arr_try_get_bytes(ofs, idx), ctx + " bytes");
    expect_opt_eq(telos_view.arr_try_get_obj(ofs, idx), leg_view.arr_try_get_obj(ofs, idx), ctx + " obj");
    expect_opt_eq(telos_view.arr_try_get_arr(ofs, idx), leg_view.arr_try_get_arr(ofs, idx), ctx + " arr");
}

template <typename FnTelos, typename FnLegacy>
void expect_exception_parity(FnTelos&& fn_telos,
                             FnLegacy&& fn_legacy,
                             const std::string& ctx,
                             bool require_throw = true) {
    bool threw_t = false;
    bool threw_l = false;
    std::string msg_t;
    std::string msg_l;
    try {
        (void)fn_telos();
    } catch (const lite3cpp::exception& e) {
        threw_t = true;
        msg_t = e.what();
    }
    try {
        (void)fn_legacy();
    } catch (const lite3cpp::exception& e) {
        threw_l = true;
        msg_l = e.what();
    }
    EXPECT_EQ(threw_t, threw_l) << ctx << " (telos=" << msg_t << ", legacy=" << msg_l << ")";
    if (require_throw) {
        EXPECT_TRUE(threw_t) << ctx << " expected exception";
    }
    if (threw_t && threw_l) {
        EXPECT_EQ(msg_t, msg_l) << ctx;
    }
}

// ============================================================================
// Wave 1 Differential Oracle
// ============================================================================

TEST(TelosDifferentialOracle, Wave1Djb2HashBitExact) {
    EXPECT_EQ(utils::djb2_hash(""), legacy::djb2_hash(""));
    EXPECT_EQ(telos_shim::djb2_hash(""), legacy::djb2_hash(""));

    const std::array<std::string_view, 5> samples = {
        "a",
        "objPath",
        "caf\xC3\xA9",
        "\xF0\x9F\x9A\x80",
        "key_with_ascii_0123456789_and_utf8_\xE2\x9C\x93",
    };
    for (std::string_view s : samples) {
        EXPECT_EQ(utils::djb2_hash(s), legacy::djb2_hash(s)) << s;
        EXPECT_EQ(telos_shim::djb2_hash(s), legacy::djb2_hash(s)) << s;
    }

    // Every single byte 0x00..0xFF including high-bit signed-char 0x80..0xFF
    std::string all_256;
    all_256.reserve(256);
    for (int b = 0; b < 256; ++b) {
        const char ch = static_cast<char>(static_cast<unsigned char>(b));
        all_256.push_back(ch);
        const std::string_view sv(&ch, 1);
        EXPECT_EQ(utils::djb2_hash(sv), legacy::djb2_hash(sv)) << "byte=" << b;
        EXPECT_EQ(telos_shim::djb2_hash(sv), legacy::djb2_hash(sv)) << "byte=" << b;
    }
    EXPECT_EQ(utils::djb2_hash(all_256), legacy::djb2_hash(all_256));

    // High-bit only 128-byte sequence (0x80..0xFF)
    const std::string_view high_bits(all_256.data() + 128, 128);
    EXPECT_EQ(utils::djb2_hash(high_bits), legacy::djb2_hash(high_bits));
}

TEST(TelosDifferentialOracle, Wave1HexEncodeDecodeBitExact) {
    EXPECT_EQ(utils::hex_encode({}), legacy::hex_encode({}));
    EXPECT_EQ(utils::hex_decode(""), legacy::hex_decode(""));

    std::vector<std::byte> all_bytes(256);
    for (size_t i = 0; i < 256; ++i) {
        all_bytes[i] = static_cast<std::byte>(i);
    }
    const std::string enc_t = utils::hex_encode(all_bytes);
    const std::string enc_l = legacy::hex_encode(all_bytes);
    EXPECT_EQ(enc_t, enc_l);
    EXPECT_EQ(utils::hex_decode(enc_t), legacy::hex_decode(enc_l));
    EXPECT_EQ(utils::hex_decode(enc_t), all_bytes);

    const std::string_view mixed = "0123456789abcdefABCDEFdeadBEEF";
    EXPECT_EQ(utils::hex_decode(mixed), legacy::hex_decode(mixed));

    for (std::string_view bad : {"a", "abc", "0g", "g0", "0/", "0:", "0@", "0G", "0`", "0\xFF"}) {
        EXPECT_THROW((void)utils::hex_decode(bad), std::runtime_error);
        EXPECT_THROW((void)legacy::hex_decode(bad), std::runtime_error);
    }
}

TEST(TelosDifferentialOracle, Wave1KeyTagBoundariesBitExact) {
    const std::array<size_t, 12> boundaries = {
        0u, 1u, 62u, 63u, 64u,
        16382u, 16383u, 16384u,
        4194302u, 4194303u, 4194304u,
        0x3FFFFFFEu,
    };
    for (size_t klen : boundaries) {
        EXPECT_EQ(key_tag_byte_count(klen), legacy::key_tag_byte_count(klen)) << klen;

        std::array<uint8_t, 8> bt{}, bl{};
        bt.fill(0x5Au);
        bl.fill(0x5Au);
        const size_t tbt = encode_key_tag(bt.data(), klen);
        const size_t tbl = legacy::encode_key_tag(bl.data(), klen);
        EXPECT_EQ(tbt, tbl) << klen;
        EXPECT_EQ(bt, bl) << klen;
    }

    // Round-trip + truncation checks for 1/2/3/4-byte tags
    for (size_t klen : {size_t{0}, size_t{62}, size_t{63}, size_t{16382}, size_t{16383}, size_t{70000}}) {
        std::array<uint8_t, 4> tag{};
        const size_t tb = encode_key_tag(tag.data(), klen);
        std::vector<uint8_t> wire(tb + klen + 1u, 0x33u);
        std::memcpy(wire.data(), tag.data(), tb);

        uint32_t kt = 0, kl = 0;
        size_t tbt = 0, tbl = 0;
        EXPECT_TRUE(decode_key_tag(wire.data(), wire.size(), 0, kt, tbt));
        EXPECT_TRUE(legacy::decode_key_tag(wire.data(), wire.size(), 0, kl, tbl));
        EXPECT_EQ(kt, kl);
        EXPECT_EQ(tbt, tbl);

        // Truncated by 1 byte
        EXPECT_FALSE(decode_key_tag(wire.data(), wire.size() - 1u, 0, kt, tbt));
        EXPECT_FALSE(legacy::decode_key_tag(wire.data(), wire.size() - 1u, 0, kl, tbl));
    }

    // Zero-length buffer and klen==0 rejection
    uint32_t k = 0;
    size_t tb = 0;
    std::array<uint8_t, 4> zero_tag = {0x00u, 0x00u, 0x00u, 0x00u};
    EXPECT_FALSE(decode_key_tag(zero_tag.data(), 0, 0, k, tb));
    EXPECT_FALSE(legacy::decode_key_tag(zero_tag.data(), 0, 0, k, tb));
    EXPECT_FALSE(decode_key_tag(zero_tag.data(), zero_tag.size(), 0, k, tb));
    EXPECT_FALSE(legacy::decode_key_tag(zero_tag.data(), zero_tag.size(), 0, k, tb));
}

// ============================================================================
// Wave 2 Differential Oracle: All Value Types (Bit-Exact Float64, Embedded NUL)
// ============================================================================

TEST(TelosDifferentialOracle, Wave2AllValueTypesAndBitExactFloat64) {
    Buffer buf(4096);
    buf.init_object();

    const double pos_zero = 0.0;
    const double neg_zero = -0.0;
    const double pi = 3.141592653589793;
    const double pos_inf = std::numeric_limits<double>::infinity();
    const double neg_inf = -std::numeric_limits<double>::infinity();
    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double custom_nan = std::bit_cast<double>(0x7FF8000012345678ULL);

    const std::string long_str(128, 'X');
    const std::string utf8_str = "caf\xC3\xA9_\xF0\x9F\x9A\x80_\xE2\x9C\x93";
    const std::string nul_str("abc\0def\0ghi", 11);

    std::vector<std::byte> all_256(256);
    for (size_t i = 0; i < 256; ++i) {
        all_256[i] = static_cast<std::byte>(i);
    }

    buf.set_null(0, "k_null");
    buf.set_bool(0, "k_true", true);
    buf.set_bool(0, "k_false", false);
    buf.set_i64(0, "k_i0", 0);
    buf.set_i64(0, "k_im1", -1);
    buf.set_i64(0, "k_imin", std::numeric_limits<int64_t>::min());
    buf.set_i64(0, "k_imax", std::numeric_limits<int64_t>::max());
    buf.set_f64(0, "k_f_pzero", pos_zero);
    buf.set_f64(0, "k_f_nzero", neg_zero);
    buf.set_f64(0, "k_f_pi", pi);
    buf.set_f64(0, "k_f_pinf", pos_inf);
    buf.set_f64(0, "k_f_ninf", neg_inf);
    buf.set_f64(0, "k_f_qnan", qnan);
    buf.set_f64(0, "k_f_cnan", custom_nan);
    buf.set_str(0, "k_str_empty", "");
    buf.set_str(0, "k_str_ascii", "hello world");
    buf.set_str(0, "k_str_utf8", utf8_str);
    buf.set_str(0, "k_str_long", long_str);
    buf.set_str(0, "k_str_nul", nul_str);
    buf.set_bytes(0, "k_bytes_empty", {});
    buf.set_bytes(0, "k_bytes_256", all_256);

    const size_t nested_obj = buf.set_obj(0, "k_obj");
    buf.set_i64(nested_obj, "inner_i", -999999999999LL);
    const size_t nested_arr = buf.set_arr(0, "k_arr");
    buf.arr_append_null(nested_arr);
    buf.arr_append_bool(nested_arr, true);
    buf.arr_append_bool(nested_arr, false);
    buf.arr_append_i64(nested_arr, std::numeric_limits<int64_t>::min());
    buf.arr_append_f64(nested_arr, neg_zero);
    buf.arr_append_f64(nested_arr, custom_nan);
    buf.arr_append_str(nested_arr, nul_str);
    buf.arr_append_bytes(nested_arr, all_256);
    const size_t arr_elem_obj = buf.arr_append_obj(nested_arr);
    buf.set_i64(arr_elem_obj, "in_arr_obj", 314);
    const size_t arr_elem_arr = buf.arr_append_arr(nested_arr);
    buf.arr_append_i64(arr_elem_arr, 2718);

    // Special object keys: present empty key "", embedded-NUL keys, and >=63-byte 2-byte varint key
    const std::string nul_key_b("a\0b", 3);
    const std::string nul_key_c("a\0c", 3);
    const std::string long_key_80(80, 'k');
    buf.set_str(0, "", "empty_key_val");
    buf.set_i64(0, nul_key_b, 111);
    buf.set_i64(0, nul_key_c, 222);
    buf.set_str(0, long_key_80, "long_varint_key_val");

    const BufferView tv(buf.data(), buf.size());
    const legacy::BufferViewLegacy lv(buf.data(), buf.size());

    const std::vector<std::string_view> keys = {
        "k_null", "k_true", "k_false", "k_i0", "k_im1", "k_imin", "k_imax",
        "k_f_pzero", "k_f_nzero", "k_f_pi", "k_f_pinf", "k_f_ninf", "k_f_qnan", "k_f_cnan",
        "k_str_empty", "k_str_ascii", "k_str_utf8", "k_str_long", "k_str_nul",
        "k_bytes_empty", "k_bytes_256", "k_obj", "k_arr",
        "", nul_key_b, nul_key_c, long_key_80,
        "missing_key",
    };
    for (std::string_view k : keys) {
        HashedKey hk(k);
        compare_object_key_all_ops(tv, lv, 0, hk, "root:" + std::string(k));
        EXPECT_EQ(tv.get_type(0, hk), lv.get_type(0, hk));

        // Verify find_key_by_name (multi-module lite3_hash + lite3_btree_read composition)
        const auto h1 = telos_shim::find_key(buf.data(), buf.size(), 0, hk.key, hk.hash);
        const auto h2 = telos_shim::find_key_by_name(buf.data(), buf.size(), 0, hk.key);
        EXPECT_EQ(h1.ok, h2.ok) << k;
        if (h1.ok) {
            EXPECT_EQ(h1.val_ofs, h2.val_ofs) << k;
            EXPECT_EQ(h1.val_type, h2.val_type) << k;
        }
    }

    // Verify special key values directly
    EXPECT_EQ(tv.try_get_str(0, ""), std::optional<std::string_view>{"empty_key_val"});
    EXPECT_EQ(tv.try_get_i64(0, HashedKey(nul_key_b)), std::optional<int64_t>{111});
    EXPECT_EQ(tv.try_get_i64(0, HashedKey(nul_key_c)), std::optional<int64_t>{222});
    EXPECT_EQ(tv.try_get_str(0, HashedKey(long_key_80)), std::optional<std::string_view>{"long_varint_key_val"});

    // Explicitly verify -0.0 sign bit and custom NaN payload bit-exactness
    auto f_pz = tv.try_get_f64(0, "k_f_pzero");
    auto f_nz = tv.try_get_f64(0, "k_f_nzero");
    ASSERT_TRUE(f_pz.has_value() && f_nz.has_value());
    EXPECT_EQ(std::bit_cast<uint64_t>(*f_pz), 0x0000000000000000ULL);
    EXPECT_EQ(std::bit_cast<uint64_t>(*f_nz), 0x8000000000000000ULL);

    auto f_cnan = tv.try_get_f64(0, "k_f_cnan");
    ASSERT_TRUE(f_cnan.has_value());
    EXPECT_EQ(std::bit_cast<uint64_t>(*f_cnan), 0x7FF8000012345678ULL);

    // Embedded NUL string round-trip
    auto s_nul = tv.try_get_str(0, "k_str_nul");
    ASSERT_TRUE(s_nul.has_value());
    EXPECT_EQ(s_nul->size(), 11u);
    EXPECT_EQ(*s_nul, nul_str);

    // Happy-path throwing getters parity (object + all 7 arr_get_* with bit-exact f64 & content-equal bytes)
    EXPECT_EQ(tv.get_bool(0, "k_true"), lv.get_bool(0, "k_true"));
    EXPECT_EQ(tv.get_bool(0, "k_false"), lv.get_bool(0, "k_false"));
    EXPECT_EQ(tv.get_i64(0, "k_imin"), lv.get_i64(0, "k_imin"));
    EXPECT_EQ(tv.get_i64(0, "missing_key"), lv.get_i64(0, "missing_key"));
    EXPECT_EQ(tv.get_i64(0, "missing_key"), 0);
    for (std::string_view fk : {"k_f_pzero", "k_f_nzero", "k_f_pi", "k_f_pinf", "k_f_ninf", "k_f_qnan", "k_f_cnan"}) {
        const double vt = tv.get_f64(0, HashedKey(fk));
        const double vl = lv.get_f64(0, HashedKey(fk));
        EXPECT_EQ(std::memcmp(&vt, &vl, sizeof(double)), 0) << "get_f64:" << fk;
    }
    EXPECT_EQ(tv.get_str(0, "k_str_utf8"), lv.get_str(0, "k_str_utf8"));
    EXPECT_EQ(tv.get_str(0, "missing_key"), lv.get_str(0, "missing_key"));
    EXPECT_EQ(tv.get_str(0, "missing_key"), "");
    {
        const auto bt = tv.get_bytes(0, "k_bytes_256");
        const auto bl = lv.get_bytes(0, "k_bytes_256");
        ASSERT_EQ(bt.size(), bl.size());
        ASSERT_EQ(bt.size(), 256u);
        EXPECT_EQ(std::memcmp(bt.data(), bl.data(), bt.size()), 0);
        EXPECT_TRUE(tv.get_bytes(0, "missing_key").empty());
        EXPECT_TRUE(lv.get_bytes(0, "missing_key").empty());
    }
    EXPECT_EQ(tv.get_obj(0, "k_obj"), lv.get_obj(0, "k_obj"));
    EXPECT_EQ(tv.get_arr(0, "k_arr"), lv.get_arr(0, "k_arr"));

    // All 7 arr_get_* happy-path parity
    EXPECT_EQ(tv.arr_get_bool(nested_arr, 1), lv.arr_get_bool(nested_arr, 1));
    EXPECT_EQ(tv.arr_get_bool(nested_arr, 2), lv.arr_get_bool(nested_arr, 2));
    EXPECT_EQ(tv.arr_get_i64(nested_arr, 3), lv.arr_get_i64(nested_arr, 3));
    {
        const double f4_t = tv.arr_get_f64(nested_arr, 4);
        const double f4_l = lv.arr_get_f64(nested_arr, 4);
        EXPECT_EQ(std::memcmp(&f4_t, &f4_l, sizeof(double)), 0);
        EXPECT_EQ(std::bit_cast<uint64_t>(f4_t), 0x8000000000000000ULL);
        const double f5_t = tv.arr_get_f64(nested_arr, 5);
        const double f5_l = lv.arr_get_f64(nested_arr, 5);
        EXPECT_EQ(std::memcmp(&f5_t, &f5_l, sizeof(double)), 0);
        EXPECT_EQ(std::bit_cast<uint64_t>(f5_t), 0x7FF8000012345678ULL);
    }
    EXPECT_EQ(tv.arr_get_str(nested_arr, 6), lv.arr_get_str(nested_arr, 6));
    {
        const auto bt = tv.arr_get_bytes(nested_arr, 7);
        const auto bl = lv.arr_get_bytes(nested_arr, 7);
        ASSERT_EQ(bt.size(), bl.size());
        ASSERT_EQ(bt.size(), 256u);
        EXPECT_EQ(std::memcmp(bt.data(), bl.data(), bt.size()), 0);
    }
    EXPECT_EQ(tv.arr_get_obj(nested_arr, 8), lv.arr_get_obj(nested_arr, 8));
    EXPECT_EQ(tv.arr_get_arr(nested_arr, 9), lv.arr_get_arr(nested_arr, 9));

    // Array elements + OOB parity
    EXPECT_EQ(tv.arr_size(nested_arr), lv.arr_size(nested_arr));
    EXPECT_EQ(tv.arr_size(nested_arr), 10u);
    EXPECT_EQ(tv.arr_size(0), lv.arr_size(0));
    EXPECT_EQ(tv.arr_size(0), 0u);
    for (uint32_t i = 0; i <= 11u; ++i) {
        EXPECT_EQ(tv.arr_get_type(nested_arr, i), lv.arr_get_type(nested_arr, i));
        compare_array_index_all_ops(tv, lv, nested_arr, i, "arr[" + std::to_string(i) + "]");
    }
    compare_array_index_all_ops(tv, lv, nested_arr, std::numeric_limits<uint32_t>::max(), "arr[UINT32_MAX]");
}

// ============================================================================
// Wave 2 Differential Oracle: Throwing Getters & Exact Exception Message Parity
// ============================================================================

TEST(TelosDifferentialOracle, Wave2ThrowingGettersAndExceptionMessageParity) {
    Buffer buf(4096);
    buf.init_object();
    buf.set_bool(0, "b", true);
    buf.set_i64(0, "i", 42);
    buf.set_f64(0, "f", 1.5);
    buf.set_str(0, "s", "hello");
    const std::array<std::byte, 4> bytes = {
        std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    buf.set_bytes(0, "bin", bytes);
    const size_t obj_ofs = buf.set_obj(0, "o");
    buf.set_i64(obj_ofs, "x", 1);
    const size_t arr_ofs = buf.set_arr(0, "a");
    buf.arr_append_bool(arr_ofs, true);
    buf.arr_append_i64(arr_ofs, 7);
    buf.arr_append_f64(arr_ofs, 2.5);
    buf.arr_append_str(arr_ofs, "elem");
    buf.arr_append_bytes(arr_ofs, bytes);
    (void)buf.arr_append_obj(arr_ofs);
    (void)buf.arr_append_arr(arr_ofs);

    const BufferView tv(buf.data(), buf.size());
    const legacy::BufferViewLegacy lv(buf.data(), buf.size());

    // 1. Missing keys: throwing methods throw identical exception::what(); non-throwing defaults match
    expect_exception_parity([&] { return tv.get_bool(0, "nope"); },
                            [&] { return lv.get_bool(0, "nope"); }, "missing get_bool");
    expect_exception_parity([&] { return tv.get_f64(0, "nope"); },
                            [&] { return lv.get_f64(0, "nope"); }, "missing get_f64");
    expect_exception_parity([&] { return tv.get_obj(0, "nope"); },
                            [&] { return lv.get_obj(0, "nope"); }, "missing get_obj");
    expect_exception_parity([&] { return tv.get_arr(0, "nope"); },
                            [&] { return lv.get_arr(0, "nope"); }, "missing get_arr");
    EXPECT_EQ(tv.get_i64(0, "nope"), 0);
    EXPECT_EQ(lv.get_i64(0, "nope"), 0);
    EXPECT_EQ(tv.get_str(0, "nope"), "");
    EXPECT_EQ(lv.get_str(0, "nope"), "");
    EXPECT_TRUE(tv.get_bytes(0, "nope").empty());
    EXPECT_TRUE(lv.get_bytes(0, "nope").empty());

    // 2. Type mismatches on object getters
    expect_exception_parity([&] { return tv.get_bool(0, "i"); },
                            [&] { return lv.get_bool(0, "i"); }, "mismatch get_bool");
    expect_exception_parity([&] { return tv.get_i64(0, "s"); },
                            [&] { return lv.get_i64(0, "s"); }, "mismatch get_i64");
    expect_exception_parity([&] { return tv.get_f64(0, "i"); },
                            [&] { return lv.get_f64(0, "i"); }, "mismatch get_f64");
    expect_exception_parity([&] { return tv.get_obj(0, "a"); },
                            [&] { return lv.get_obj(0, "a"); }, "mismatch get_obj");
    expect_exception_parity([&] { return tv.get_arr(0, "o"); },
                            [&] { return lv.get_arr(0, "o"); }, "mismatch get_arr");
    EXPECT_EQ(tv.get_str(0, "i"), "");
    EXPECT_EQ(lv.get_str(0, "i"), "");
    EXPECT_TRUE(tv.get_bytes(0, "s").empty());
    EXPECT_TRUE(lv.get_bytes(0, "s").empty());

    // 3. Type mismatches & OOB indices on all 7 arr_get_*
    expect_exception_parity([&] { return tv.arr_get_bool(arr_ofs, 1); },
                            [&] { return lv.arr_get_bool(arr_ofs, 1); }, "mismatch arr_get_bool");
    expect_exception_parity([&] { return tv.arr_get_i64(arr_ofs, 0); },
                            [&] { return lv.arr_get_i64(arr_ofs, 0); }, "mismatch arr_get_i64");
    expect_exception_parity([&] { return tv.arr_get_f64(arr_ofs, 1); },
                            [&] { return lv.arr_get_f64(arr_ofs, 1); }, "mismatch arr_get_f64");
    expect_exception_parity([&] { return tv.arr_get_str(arr_ofs, 1); },
                            [&] { return lv.arr_get_str(arr_ofs, 1); }, "mismatch arr_get_str");
    expect_exception_parity([&] { return tv.arr_get_bytes(arr_ofs, 3); },
                            [&] { return lv.arr_get_bytes(arr_ofs, 3); }, "mismatch arr_get_bytes");
    expect_exception_parity([&] { return tv.arr_get_obj(arr_ofs, 6); },
                            [&] { return lv.arr_get_obj(arr_ofs, 6); }, "mismatch arr_get_obj");
    expect_exception_parity([&] { return tv.arr_get_arr(arr_ofs, 5); },
                            [&] { return lv.arr_get_arr(arr_ofs, 5); }, "mismatch arr_get_arr");

    for (uint32_t oob_idx : {7u, std::numeric_limits<uint32_t>::max()}) {
        expect_exception_parity([&] { return tv.arr_get_bool(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_bool(arr_ofs, oob_idx); }, "oob arr_get_bool");
        expect_exception_parity([&] { return tv.arr_get_i64(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_i64(arr_ofs, oob_idx); }, "oob arr_get_i64");
        expect_exception_parity([&] { return tv.arr_get_f64(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_f64(arr_ofs, oob_idx); }, "oob arr_get_f64");
        expect_exception_parity([&] { return tv.arr_get_str(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_str(arr_ofs, oob_idx); }, "oob arr_get_str");
        expect_exception_parity([&] { return tv.arr_get_bytes(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_bytes(arr_ofs, oob_idx); }, "oob arr_get_bytes");
        expect_exception_parity([&] { return tv.arr_get_obj(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_obj(arr_ofs, oob_idx); }, "oob arr_get_obj");
        expect_exception_parity([&] { return tv.arr_get_arr(arr_ofs, oob_idx); },
                                [&] { return lv.arr_get_arr(arr_ofs, oob_idx); }, "oob arr_get_arr");
    }

    // 4. Truncated/corrupt payloads for every value type (exact exception::what() parity)
    auto make_truncated_obj = [](auto setter) {
        Buffer b(512);
        b.init_object();
        setter(b);
        return b;
    };
    {
        auto b = make_truncated_obj([](Buffer& x) { x.set_bool(0, "k", true); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.get_bool(0, "k"); },
                                [&] { return ll.get_bool(0, "k"); }, "trunc obj bool");
    }
    {
        auto b = make_truncated_obj([](Buffer& x) { x.set_i64(0, "k", 123); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.get_i64(0, "k"); },
                                [&] { return ll.get_i64(0, "k"); }, "trunc obj i64");
    }
    {
        auto b = make_truncated_obj([](Buffer& x) { x.set_f64(0, "k", 3.5); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.get_f64(0, "k"); },
                                [&] { return ll.get_f64(0, "k"); }, "trunc obj f64");
    }
    {
        auto b = make_truncated_obj([](Buffer& x) { x.set_str(0, "k", "abcdef"); });
        // Trim payload (past NUL + 2 chars so sz > rem - 4)
        const BufferView tt(b.data(), b.size() - 3);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 3);
        expect_exception_parity([&] { return tt.get_str(0, "k"); },
                                [&] { return ll.get_str(0, "k"); }, "trunc obj str");
    }
    {
        auto b = make_truncated_obj([&](Buffer& x) { x.set_bytes(0, "k", bytes); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.get_bytes(0, "k"); },
                                [&] { return ll.get_bytes(0, "k"); }, "trunc obj bytes");
    }
    {
        auto b = make_truncated_obj([](Buffer& x) { (void)x.set_obj(0, "k"); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.get_obj(0, "k"); },
                                [&] { return ll.get_obj(0, "k"); }, "trunc obj nested obj");
    }
    {
        auto b = make_truncated_obj([](Buffer& x) { (void)x.set_arr(0, "k"); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.get_arr(0, "k"); },
                                [&] { return ll.get_arr(0, "k"); }, "trunc obj nested arr");
    }

    auto make_truncated_arr = [](auto appender) {
        Buffer b(512);
        b.init_array();
        appender(b);
        return b;
    };
    {
        auto b = make_truncated_arr([](Buffer& x) { x.arr_append_bool(0, true); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.arr_get_bool(0, 0); },
                                [&] { return ll.arr_get_bool(0, 0); }, "trunc arr bool");
    }
    {
        auto b = make_truncated_arr([](Buffer& x) { x.arr_append_i64(0, 123); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.arr_get_i64(0, 0); },
                                [&] { return ll.arr_get_i64(0, 0); }, "trunc arr i64");
    }
    {
        auto b = make_truncated_arr([](Buffer& x) { x.arr_append_f64(0, 3.5); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.arr_get_f64(0, 0); },
                                [&] { return ll.arr_get_f64(0, 0); }, "trunc arr f64");
    }
    {
        auto b = make_truncated_arr([](Buffer& x) { x.arr_append_str(0, "abcdef"); });
        const BufferView tt(b.data(), b.size() - 3);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 3);
        expect_exception_parity([&] { return tt.arr_get_str(0, 0); },
                                [&] { return ll.arr_get_str(0, 0); }, "trunc arr str");
    }
    {
        auto b = make_truncated_arr([&](Buffer& x) { x.arr_append_bytes(0, bytes); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.arr_get_bytes(0, 0); },
                                [&] { return ll.arr_get_bytes(0, 0); }, "trunc arr bytes");
    }
    {
        auto b = make_truncated_arr([](Buffer& x) { (void)x.arr_append_obj(0); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.arr_get_obj(0, 0); },
                                [&] { return ll.arr_get_obj(0, 0); }, "trunc arr nested obj");
    }
    {
        auto b = make_truncated_arr([](Buffer& x) { (void)x.arr_append_arr(0); });
        const BufferView tt(b.data(), b.size() - 1);
        const legacy::BufferViewLegacy ll(b.data(), b.size() - 1);
        expect_exception_parity([&] { return tt.arr_get_arr(0, 0); },
                                [&] { return ll.arr_get_arr(0, 0); }, "trunc arr nested arr");
    }
}

// ============================================================================
// Wave 2 Differential Oracle: Multi-Level B-Tree Splits (260+ Keys & 140+ Array)
// ============================================================================

TEST(TelosDifferentialOracle, Wave2MultiLevelSplitObjectAndNestedArray) {
    Buffer buf(32768);
    buf.init_object();

    constexpr int kNumKeys = 260;
    std::vector<std::string> keys;
    keys.reserve(kNumKeys);
    for (int i = 0; i < kNumKeys; ++i) {
        std::string k = "split_key_" + std::to_string(i) + "_suffix_" + std::to_string((i * 37) % 97);
        keys.push_back(k);
        switch (i % 5) {
            case 0: buf.set_i64(0, k, static_cast<int64_t>(i) * -1000003LL); break;
            case 1: buf.set_f64(0, k, static_cast<double>(i) * 0.125 - 50.0); break;
            case 2: buf.set_str(0, k, "payload_" + std::to_string(i)); break;
            case 3: buf.set_bool(0, k, (i % 2) == 0); break;
            case 4: buf.set_null(0, k); break;
        }
    }

    // Erase every 17th key to verify tombstone handling across split levels
    for (int i = 0; i < kNumKeys; i += 17) {
        ASSERT_TRUE(buf.erase(0, keys[static_cast<size_t>(i)]));
    }

    // Deeply nested object chain + multi-level split array (140 elements)
    size_t cur_obj = buf.set_obj(0, "deep_root");
    for (int lvl = 0; lvl < 4; ++lvl) {
        buf.set_i64(cur_obj, "level", lvl);
        cur_obj = buf.set_obj(cur_obj, "child");
    }
    const size_t big_arr = buf.set_arr(cur_obj, "big_array");
    constexpr uint32_t kNumArr = 140;
    for (uint32_t i = 0; i < kNumArr; ++i) {
        if (i % 3 == 0) {
            buf.arr_append_i64(big_arr, static_cast<int64_t>(i) * 777LL);
        } else if (i % 3 == 1) {
            buf.arr_append_str(big_arr, "elem_" + std::to_string(i));
        } else {
            const size_t elem_obj = buf.arr_append_obj(big_arr);
            buf.set_i64(elem_obj, "idx", static_cast<int64_t>(i));
        }
    }

    const BufferView tv(buf.data(), buf.size());
    const legacy::BufferViewLegacy lv(buf.data(), buf.size());

    for (int i = 0; i < kNumKeys; ++i) {
        const HashedKey hk(keys[static_cast<size_t>(i)]);
        compare_object_key_all_ops(tv, lv, 0, hk, "split:" + keys[static_cast<size_t>(i)]);
    }
    for (int i = 0; i < 30; ++i) {
        const std::string missing = "absent_key_" + std::to_string(i);
        compare_object_key_all_ops(tv, lv, 0, HashedKey(missing), "missing:" + missing);
    }

    // Walk nested object chain identically
    size_t t_ofs = 0;
    size_t l_ofs = 0;
    auto t_dr = tv.try_get_obj(t_ofs, "deep_root");
    auto l_dr = lv.try_get_obj(l_ofs, "deep_root");
    ASSERT_TRUE(t_dr.has_value() && l_dr.has_value());
    EXPECT_EQ(*t_dr, *l_dr);
    t_ofs = *t_dr;
    l_ofs = *l_dr;
    for (int lvl = 0; lvl < 4; ++lvl) {
        expect_opt_eq(tv.try_get_i64(t_ofs, "level"), lv.try_get_i64(l_ofs, "level"), "lvl");
        auto tc = tv.try_get_obj(t_ofs, "child");
        auto lc = lv.try_get_obj(l_ofs, "child");
        ASSERT_TRUE(tc.has_value() && lc.has_value());
        EXPECT_EQ(*tc, *lc);
        t_ofs = *tc;
        l_ofs = *lc;
    }

    auto t_arr = tv.try_get_arr(t_ofs, "big_array");
    auto l_arr = lv.try_get_arr(l_ofs, "big_array");
    ASSERT_TRUE(t_arr.has_value() && l_arr.has_value());
    EXPECT_EQ(*t_arr, *l_arr);
    EXPECT_EQ(tv.arr_size(*t_arr), lv.arr_size(*l_arr));
    EXPECT_EQ(tv.arr_size(*t_arr), kNumArr);

    for (uint32_t i = 0; i < kNumArr; ++i) {
        compare_array_index_all_ops(tv, lv, *t_arr, i, "big_arr[" + std::to_string(i) + "]");
        if (i % 3 == 2) {
            auto eo = tv.arr_try_get_obj(*t_arr, i);
            ASSERT_TRUE(eo.has_value());
            expect_opt_eq(tv.try_get_i64(*eo, "idx"), lv.try_get_i64(*eo, "idx"), "elem_obj.idx");
        }
    }
    compare_array_index_all_ops(tv, lv, *t_arr, kNumArr, "big_arr[size]");
    compare_array_index_all_ops(tv, lv, *t_arr, std::numeric_limits<uint32_t>::max(), "big_arr[UINT32_MAX]");
}

// ============================================================================
// Wave 2 Differential Oracle: Real DJB2 Hash Collisions & Collisions Across Splits
// ============================================================================

TEST(TelosDifferentialOracle, Wave2RealDjb2CollisionsAndSplitCollisions) {
    // 1. Real DJB2 collision pair: "stylist" and "subgenera" (both hash identically under DJB2!)
    // Verify dynamically; also craft a colliding pair programmatically via birthday search if needed.
    std::string col_a = "stylist";
    std::string col_b = "subgenera";
    if (legacy::djb2_hash(col_a) != legacy::djb2_hash(col_b)) {
        // Fallback deterministic birthday search for a genuine 32-bit DJB2 collision
        std::unordered_map<uint32_t, std::string> seen;
        bool found = false;
        for (uint32_t n = 0; n < 200000 && !found; ++n) {
            std::string cand = "c" + std::to_string(n);
            const uint32_t h = legacy::djb2_hash(cand);
            auto it = seen.find(h);
            if (it != seen.end()) {
                col_a = it->second;
                col_b = cand;
                found = true;
            } else {
                seen.emplace(h, std::move(cand));
            }
        }
        ASSERT_TRUE(found);
    }
    const uint32_t real_col_hash = legacy::djb2_hash(col_a);
    ASSERT_EQ(real_col_hash, legacy::djb2_hash(col_b));
    ASSERT_EQ(utils::djb2_hash(col_a), real_col_hash);
    ASSERT_EQ(utils::djb2_hash(col_b), real_col_hash);
    ASSERT_NE(col_a, col_b);

    Buffer buf(4096);
    buf.init_object();
    buf.set_str(0, col_a, "val_a");
    buf.set_str(0, col_b, "val_b");

    // 2. Also insert 12 forced same-hash keys so collisions span multiple B-tree splits!
    constexpr uint32_t kForcedHash = 0x12345678u;
    for (int i = 0; i < 12; ++i) {
        std::string k = "col_" + std::string(1, static_cast<char>('b' + i * 2));
        buf.set_i64(0, HashedKey(k, kForcedHash), 100 + i);
    }

    const BufferView tv(buf.data(), buf.size());
    const legacy::BufferViewLegacy lv(buf.data(), buf.size());

    // Real DJB2 collision pair
    compare_object_key_all_ops(tv, lv, 0, HashedKey(col_a), "real_col_a");
    compare_object_key_all_ops(tv, lv, 0, HashedKey(col_b), "real_col_b");
    EXPECT_EQ(tv.try_get_str(0, HashedKey(col_a)), std::optional<std::string_view>{"val_a"});
    EXPECT_EQ(tv.try_get_str(0, HashedKey(col_b)), std::optional<std::string_view>{"val_b"});

    // Missing key sharing exact real_col_hash (lexicographically before, between, after)
    for (std::string_view absent : {"aaa_absent", "stzzzz", "zzz_absent"}) {
        const HashedKey hk(absent, real_col_hash);
        compare_object_key_all_ops(tv, lv, 0, hk, "real_col_absent");
        EXPECT_EQ(tv.get_type_noexcept(0, hk), Type::Invalid);
    }

    // All 12 split-spanning colliding keys + missing interleaved keys
    for (int i = 0; i < 12; ++i) {
        std::string present = "col_" + std::string(1, static_cast<char>('b' + i * 2));
        const HashedKey hk_present(present, kForcedHash);
        compare_object_key_all_ops(tv, lv, 0, hk_present, "split_col_present:" + present);
        EXPECT_EQ(tv.try_get_i64(0, hk_present), std::optional<int64_t>{100 + i});

        std::string absent = "col_" + std::string(1, static_cast<char>('a' + i * 2));
        const HashedKey hk_absent(absent, kForcedHash);
        compare_object_key_all_ops(tv, lv, 0, hk_absent, "split_col_absent:" + absent);
        EXPECT_EQ(tv.get_type_noexcept(0, hk_absent), Type::Invalid);
    }
    compare_object_key_all_ops(tv, lv, 0, HashedKey("col_~", kForcedHash), "split_col_after_all");
}

// ============================================================================
// Wave 2 Adversarial Truncation Sweep (EVERY prefix length 0 .. buf.size())
// ============================================================================

TEST(TelosDifferentialOracle, Wave2AdversarialTruncationSweepEveryPrefix) {
    // 1. Complex split Object buffer
    Buffer obj_buf(4096);
    obj_buf.init_object();
    for (int i = 0; i < 18; ++i) {
        std::string k = "k_" + std::to_string(i);
        if (i % 3 == 0) obj_buf.set_i64(0, k, i * 11);
        else if (i % 3 == 1) obj_buf.set_str(0, k, "value_str_" + std::to_string(i));
        else obj_buf.set_f64(0, k, i * 1.5);
    }
    const size_t sub = obj_buf.set_obj(0, "nested");
    obj_buf.set_bool(sub, "flag", true);
    const std::array<std::byte, 6> blob = {
        std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}, std::byte{6}};
    obj_buf.set_bytes(0, "bin", blob);

    const std::array<std::string_view, 7> probe_keys = {
        "k_0", "k_1", "k_2", "k_17", "nested", "bin", "missing"
    };

    for (size_t prefix = 0; prefix <= obj_buf.size(); ++prefix) {
        const BufferView tv(obj_buf.data(), prefix);
        const legacy::BufferViewLegacy lv(obj_buf.data(), prefix);
        EXPECT_EQ(tv.arr_size(0), lv.arr_size(0)) << "prefix=" << prefix;
        for (std::string_view k : probe_keys) {
            compare_object_key_all_ops(tv, lv, 0, HashedKey(k),
                                       "obj_trunc prefix=" + std::to_string(prefix) + " key=" + std::string(k));
        }
    }

    // 2. Complex split Array buffer
    Buffer arr_buf(4096);
    arr_buf.init_array();
    for (uint32_t i = 0; i < 18; ++i) {
        if (i % 2 == 0) arr_buf.arr_append_i64(0, static_cast<int64_t>(i) * 13);
        else arr_buf.arr_append_str(0, "item_" + std::to_string(i));
    }

    for (size_t prefix = 0; prefix <= arr_buf.size(); ++prefix) {
        const BufferView tv(arr_buf.data(), prefix);
        const legacy::BufferViewLegacy lv(arr_buf.data(), prefix);
        EXPECT_EQ(tv.arr_size(0), lv.arr_size(0)) << "arr_prefix=" << prefix;
        for (uint32_t idx : {0u, 1u, 7u, 17u, 18u}) {
            compare_array_index_all_ops(tv, lv, 0, idx,
                                        "arr_trunc prefix=" + std::to_string(prefix) + " idx=" + std::to_string(idx));
        }
    }
}

// ============================================================================
// Wave 2 Adversarial Corruption Tests
// ============================================================================

TEST(TelosDifferentialOracle, Wave2AdversarialCorruptionSafeRejection) {
    // Note on intentional corruption-hardening deviations vs. legacy lookup_noexcept_t
    // on malformed wire buffers (all valid lite3-cpp buffers satisfy both invariants):
    //   1) Telos rejects non-zero reserved bits 3..5 in size_kc (kc_raw = size_kc & 0x3F > 7 -> Err(-2)),
    //      whereas legacy masks size_kc & 0x07.
    //   2) Telos validates node_type on every descended internal child node (depth > 0 -> Err(-2)),
    //      whereas legacy only validates entry root node_type.

    // 1. Mutated key_count > 7 (bits 3..5 of size_kc set, e.g., 0x0F = 15)
    {
        Buffer buf(512);
        buf.init_object();
        buf.set_i64(0, "a", 42);
        std::vector<uint8_t> raw(buf.data(), buf.data() + buf.size());
        auto* root = reinterpret_cast<PackedNodeLayout*>(raw.data());
        root->size_kc |= 0x0Fu; // raw 6-bit key_count == 15 > 7!

        const auto hit = telos_shim::find_key(raw.data(), raw.size(), 0, "a", utils::djb2_hash("a"));
        EXPECT_FALSE(hit.ok);
        EXPECT_EQ(hit.err, -2);

        const BufferView tv(raw.data(), raw.size());
        EXPECT_EQ(tv.get_type_noexcept(0, "a"), Type::Invalid);
        EXPECT_FALSE(tv.try_get_i64(0, "a").has_value());
    }
    {
        Buffer buf(512);
        buf.init_array();
        buf.arr_append_i64(0, 99);
        std::vector<uint8_t> raw(buf.data(), buf.data() + buf.size());
        auto* root = reinterpret_cast<PackedNodeLayout*>(raw.data());
        root->size_kc |= 0x08u; // raw 6-bit key_count == 9 > 7!

        const auto hit = telos_shim::find_arr(raw.data(), raw.size(), 0, 0);
        EXPECT_FALSE(hit.ok);
        EXPECT_EQ(hit.err, -2);
    }

    // 1b. Corrupted internal child node with wrong node_type (depth > 0 -> Err(-2))
    for (Type root_ty : {Type::Object, Type::Array}) {
        std::vector<uint8_t> bad_child(2 * config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(bad_child.data()));
        n0.set_gen_type(1, root_ty);
        n0.set_key_count(0);
        n0.set_child_offset(0, static_cast<uint32_t>(config::node_size));

        MutableNodeView n1(reinterpret_cast<PackedNodeLayout*>(bad_child.data() + config::node_size));
        n1.set_gen_type(1, (root_ty == Type::Object) ? Type::Array : Type::Object); // wrong child type!
        n1.set_key_count(0);

        const BufferView tv(bad_child.data(), bad_child.size());
        if (root_ty == Type::Object) {
            const auto hit = telos_shim::find_key(bad_child.data(), bad_child.size(), 0, "k", utils::djb2_hash("k"));
            EXPECT_FALSE(hit.ok);
            EXPECT_EQ(hit.err, -2);
            EXPECT_EQ(tv.get_type_noexcept(0, "k"), Type::Invalid);
        } else {
            const auto hit = telos_shim::find_arr(bad_child.data(), bad_child.size(), 0, 0);
            EXPECT_FALSE(hit.ok);
            EXPECT_EQ(hit.err, -2);
            EXPECT_FALSE(tv.arr_try_get_i64(0, 0).has_value());
        }
    }

    // 2. Cyclic child_ofs pointing back to root_ofs (proves depth < 10 termination & Err(-4))
    for (Type root_ty : {Type::Object, Type::Array}) {
        std::vector<uint8_t> cyclic(2 * config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(cyclic.data()));
        n0.set_gen_type(1, root_ty);
        n0.set_key_count(0);
        n0.set_child_offset(0, static_cast<uint32_t>(config::node_size));

        MutableNodeView n1(reinterpret_cast<PackedNodeLayout*>(cyclic.data() + config::node_size));
        n1.set_gen_type(1, root_ty);
        n1.set_key_count(0);
        n1.set_child_offset(0, static_cast<uint32_t>(config::node_size)); // self-cycle!

        const BufferView tv(cyclic.data(), cyclic.size());
        const legacy::BufferViewLegacy lv(cyclic.data(), cyclic.size());

        if (root_ty == Type::Object) {
            const auto hit = telos_shim::find_key(cyclic.data(), cyclic.size(), 0, "loop", utils::djb2_hash("loop"));
            EXPECT_FALSE(hit.ok);
            EXPECT_EQ(hit.err, -4);
            EXPECT_EQ(tv.get_type_noexcept(0, "loop"), Type::Invalid);
            EXPECT_EQ(lv.get_type_noexcept(0, "loop"), Type::Invalid);
            EXPECT_THROW((void)tv.get_type(0, "loop"), lite3cpp::exception);
            EXPECT_THROW((void)lv.get_type(0, "loop"), lite3cpp::exception);
            EXPECT_THROW((void)tv.get_i64(0, "loop"), lite3cpp::exception);
            EXPECT_THROW((void)lv.get_i64(0, "loop"), lite3cpp::exception);
        } else {
            const auto hit = telos_shim::find_arr(cyclic.data(), cyclic.size(), 0, 0);
            EXPECT_FALSE(hit.ok);
            EXPECT_EQ(hit.err, -4);
            EXPECT_FALSE(tv.arr_try_get_i64(0, 0).has_value());
            EXPECT_FALSE(lv.arr_try_get_i64(0, 0).has_value());
            EXPECT_THROW((void)tv.arr_get_type(0, 0), lite3cpp::exception);
            EXPECT_THROW((void)lv.arr_get_type(0, 0), lite3cpp::exception);
            EXPECT_THROW((void)tv.arr_get_i64(0, 0), lite3cpp::exception);
            EXPECT_THROW((void)lv.arr_get_i64(0, 0), lite3cpp::exception);
        }
    }

    // 3. OOB kv_ofs & OOB child_ofs
    {
        std::vector<uint8_t> oob(config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(oob.data()));
        n0.set_gen_type(1, Type::Object);
        n0.set_key_count(1);
        n0.set_hash(0, utils::djb2_hash("boom"));
        n0.set_kv_offset(0, 0xFFFFFFFFu);
        n0.set_child_offset(0, 0xFFFF0000u);
        n0.set_child_offset(1, 0xFFFF0000u);

        const BufferView tv(oob.data(), oob.size());
        const legacy::BufferViewLegacy lv(oob.data(), oob.size());
        compare_object_key_all_ops(tv, lv, 0, "boom", "oob_kv");
        compare_object_key_all_ops(tv, lv, 0, "other", "oob_child");
        EXPECT_FALSE(telos_shim::find_key(oob.data(), oob.size(), 0, "boom", utils::djb2_hash("boom")).ok);
        EXPECT_FALSE(telos_shim::find_key(oob.data(), oob.size(), 0, "other", utils::djb2_hash("other")).ok);
    }

    // 4. Wrong val_type tag & truncated string/bytes length prefix
    {
        // Construct raw value payloads at ofs=0 to test every decoder directly
        std::array<uint8_t, 16> bad_tag{};
        bad_tag[0] = 0xFFu; // invalid type tag
        EXPECT_FALSE(telos_shim::read_bool(bad_tag.data(), bad_tag.size(), 0).has_value());
        EXPECT_FALSE(telos_shim::read_i64(bad_tag.data(), bad_tag.size(), 0).has_value());
        EXPECT_FALSE(telos_shim::read_f64(bad_tag.data(), bad_tag.size(), 0).has_value());
        EXPECT_FALSE(telos_shim::read_str(bad_tag.data(), bad_tag.size(), 0).has_value());
        EXPECT_FALSE(telos_shim::read_bytes(bad_tag.data(), bad_tag.size(), 0).has_value());

        // String tag with length 0x7FFFFFFF > remaining buffer
        std::array<uint8_t, 16> trunc_str{};
        trunc_str[0] = static_cast<uint8_t>(Type::String);
        uint32_t huge = 0x7FFFFFFFu;
        std::memcpy(trunc_str.data() + 1, &huge, 4);
        EXPECT_FALSE(telos_shim::read_str(trunc_str.data(), trunc_str.size(), 0).has_value());
        EXPECT_FALSE(telos_shim::read_bytes(trunc_str.data(), trunc_str.size(), 0).has_value());

        // Bytes tag with length 12 when only 11 payload bytes remain
        std::array<uint8_t, 16> trunc_bytes{};
        trunc_bytes[0] = static_cast<uint8_t>(Type::Bytes);
        uint32_t twelve = 12u;
        std::memcpy(trunc_bytes.data() + 1, &twelve, 4);
        EXPECT_FALSE(telos_shim::read_bytes(trunc_bytes.data(), trunc_bytes.size(), 0).has_value());
        uint32_t eleven = 11u;
        std::memcpy(trunc_bytes.data() + 1, &eleven, 4);
        auto ok_bytes = telos_shim::read_bytes(trunc_bytes.data(), trunc_bytes.size(), 0);
        ASSERT_TRUE(ok_bytes.has_value());
        EXPECT_EQ(ok_bytes->size(), 11u);
    }

    // 5. Shim null-pointer & kMaxSliceLen guards
    {
        EXPECT_FALSE(telos_shim::find_key(nullptr, 128, 0, "a", 1u).ok);
        EXPECT_FALSE(telos_shim::find_key_by_name(nullptr, 128, 0, "a").ok);
        EXPECT_FALSE(telos_shim::find_arr(nullptr, 128, 0, 0u).ok);
        EXPECT_FALSE(telos_shim::read_bool(nullptr, 16, 0).has_value());
        EXPECT_FALSE(telos_shim::read_i64(nullptr, 16, 0).has_value());
        EXPECT_FALSE(telos_shim::read_f64(nullptr, 16, 0).has_value());
        EXPECT_FALSE(telos_shim::read_str(nullptr, 16, 0).has_value());
        EXPECT_FALSE(telos_shim::read_bytes(nullptr, 16, 0).has_value());
        EXPECT_FALSE(telos_shim::arr_size(nullptr, 128, 0).has_value());

        const uint8_t dummy = 0;
        const size_t over_max = telos_shim::kMaxSliceLen + 1u;
        EXPECT_FALSE(telos_shim::find_key(&dummy, over_max, 0, "a", 1u).ok);
        EXPECT_FALSE(telos_shim::find_arr(&dummy, over_max, 0, 0u).ok);
        EXPECT_FALSE(telos_shim::read_i64(&dummy, over_max, 0).has_value());
        EXPECT_FALSE(telos_shim::arr_size(&dummy, over_max, 0).has_value());
    }
}

// ============================================================================
// Wave 3 Differential Oracle: Verified Telos Writers vs Pure Legacy C++ Writer
// ============================================================================

void expect_wire_bit_exact(const Buffer& telos_buf,
                           const legacy::BufferLegacy& leg_buf,
                           const std::string& ctx) {
    ASSERT_EQ(telos_buf.size(), leg_buf.size()) << ctx << " size mismatch";
    if (telos_buf.size() > 0) {
        const int cmp = std::memcmp(telos_buf.data(), leg_buf.data(), telos_buf.size());
        if (cmp != 0) {
            for (size_t i = 0; i < telos_buf.size(); ++i) {
                if (telos_buf.data()[i] != leg_buf.data()[i]) {
                    FAIL() << ctx << " wire byte mismatch at offset " << i
                           << " (telos=0x" << std::hex << static_cast<int>(telos_buf.data()[i])
                           << ", legacy=0x" << static_cast<int>(leg_buf.data()[i]) << std::dec
                           << ", total_size=" << telos_buf.size() << ")";
                }
            }
        }
    }
}

TEST(TelosDifferentialOracle, Wave3ObjectAllTypesOverwritesAlignedAndSelfAliasing) {
    Buffer tb;
    legacy::BufferLegacy lb;
    tb.init_object();
    lb.init_object();
    expect_wire_bit_exact(tb, lb, "init_object");

    const double neg_zero = -0.0;
    const double custom_nan = std::bit_cast<double>(0x7FF8000012345678ULL);
    const std::string nul_str("abc\0def\0xyz", 11);
    std::vector<std::byte> blob(64);
    for (size_t i = 0; i < blob.size(); ++i) {
        blob[i] = static_cast<std::byte>(i * 3u + 1u);
    }

    auto apply_initial = [&](auto& b) {
        b.set_null(0, "k_null");
        b.set_bool(0, "k_bool", true);
        b.set_i64(0, "k_i64", -1234567890123LL);
        b.set_f64(0, "k_f64", 3.141592653589793);
        b.set_f64(0, "k_nzero", neg_zero);
        b.set_f64(0, "k_cnan", custom_nan);
        b.set_str(0, "k_str", "hello");
        b.set_str(0, "k_str_nul", nul_str);
        b.set_str(0, "k_str3", "abc"); // total len = 1 + 4 + 3 + 1 = 9B (matches i64/f64!)
        b.set_bytes(0, "k_bytes", blob);
        b.set_bytes(0, "k_bytes4", std::span<const std::byte>(blob.data(), 4)); // total = 9B

        auto u_sp = b.set_bytes_uninitialized(0, "k_uninit", 13);
        for (size_t i = 0; i < u_sp.size(); ++i) {
            u_sp[i] = static_cast<std::byte>(0xA0u + i);
        }

        for (size_t align : {size_t{1}, size_t{2}, size_t{4}, size_t{8}, size_t{16}}) {
            const std::string ak = "k_aligned_" + std::to_string(align);
            auto a_sp = b.set_bytes_aligned_uninitialized(0, ak, 17, align);
            EXPECT_EQ(reinterpret_cast<std::uintptr_t>(a_sp.data()) % align, 0u)
                << "alignment=" << align;
            for (size_t i = 0; i < a_sp.size(); ++i) {
                a_sp[i] = static_cast<std::byte>((align + i) & 0xFFu);
            }
        }

        const size_t sub_obj = b.set_obj(0, "k_nested_obj");
        b.set_i64(sub_obj, "x", 77);
        b.set_str(sub_obj, "y", "nested");
        const size_t sub_arr = b.set_arr(0, "k_nested_arr");
        b.arr_append_i64(sub_arr, 11);
        b.arr_append_str(sub_arr, "twenty_two");
    };

    apply_initial(tb);
    apply_initial(lb);
    expect_wire_bit_exact(tb, lb, "after initial all-types writes");

    // In-place overwrites (must NOT grow buffer size!)
    const size_t size_before_ip = tb.size();
    auto apply_inplace = [&](auto& b) {
        b.set_null(0, "k_null");
        b.set_bool(0, "k_bool", false);
        b.set_i64(0, "k_i64", 9876543210LL);
        b.set_f64(0, "k_f64", -2.718281828);
        b.set_str(0, "k_str", "world"); // exact same 5B length
        // Cross-type same-size in-place overwrites:
        b.set_f64(0, "k_i64", 42.5);     // Int64(9B) -> Float64(9B)
        b.set_i64(0, "k_str3", 555555LL); // String(3B, total 9B) -> Int64(9B)
        b.set_f64(0, "k_bytes4", -9.25);  // Bytes(4B, total 9B) -> Float64(9B)
    };
    apply_inplace(tb);
    apply_inplace(lb);
    EXPECT_EQ(tb.size(), size_before_ip);
    EXPECT_EQ(lb.size(), size_before_ip);
    expect_wire_bit_exact(tb, lb, "after in-place overwrites");

    // Append-fallback overwrites (size change & alignment change)
    auto apply_fallback = [&](auto& b) {
        b.set_str(0, "k_str", "much_longer_replacement_string_1234567890");
        b.set_bytes(0, "k_bytes", std::span<const std::byte>(blob.data(), 10));
        b.set_str(0, "k_bool", "bool_turned_string");
        auto re_aligned = b.set_bytes_aligned_uninitialized(0, "k_uninit", 13, 16);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(re_aligned.data()) % 16u, 0u);
        for (size_t i = 0; i < re_aligned.size(); ++i) {
            re_aligned[i] = static_cast<std::byte>(0x55u ^ i);
        }
    };
    apply_fallback(tb);
    apply_fallback(lb);
    expect_wire_bit_exact(tb, lb, "after append-fallback overwrites");

    // Self-aliasing writes: copy string/bytes/key already stored inside the same buffer!
    {
        const std::string_view t_existing_str = tb.get_str(0, "k_str");
        const std::string_view l_existing_str = lb.view().get_str(0, "k_str");
        ASSERT_EQ(t_existing_str, l_existing_str);
        // Self-aliasing value (append new key)
        tb.set_str(0, "k_self_val", t_existing_str);
        lb.set_str(0, "k_self_val", l_existing_str);
        // Self-aliasing key AND value (using string inside buffer as both key and value!)
        const std::string_view t_nested_s = tb.get_str(tb.get_obj(0, "k_nested_obj"), "y");
        const std::string_view l_nested_s = lb.view().get_str(lb.view().get_obj(0, "k_nested_obj"), "y");
        tb.set_str(0, t_nested_s, tb.get_str(0, "k_self_val"));
        lb.set_str(0, l_nested_s, lb.view().get_str(0, "k_self_val"));
        // Self-aliasing bytes
        const auto t_b = tb.get_bytes(0, "k_bytes");
        const auto l_b = lb.view().get_bytes(0, "k_bytes");
        tb.set_bytes(0, "k_self_bytes", t_b);
        lb.set_bytes(0, "k_self_bytes", l_b);
        // Self-aliasing in-place overwrite (same key, value pointing to itself!)
        tb.set_str(0, "k_self_val", tb.get_str(0, "k_self_val"));
        lb.set_str(0, "k_self_val", lb.view().get_str(0, "k_self_val"));
    }
    expect_wire_bit_exact(tb, lb, "after self-aliasing writes");

    const BufferView tv(tb.data(), tb.size());
    const legacy::BufferViewLegacy lv = lb.view();
    for (std::string_view k : {
             "k_null", "k_bool", "k_i64", "k_f64", "k_nzero", "k_cnan",
             "k_str", "k_str_nul", "k_str3", "k_bytes", "k_bytes4", "k_uninit",
             "k_aligned_1", "k_aligned_2", "k_aligned_4", "k_aligned_8", "k_aligned_16",
             "k_nested_obj", "k_nested_arr", "k_self_val", "nested", "k_self_bytes"}) {
        compare_object_key_all_ops(tv, lv, 0, HashedKey(k), "w3_obj:" + std::string(k));
    }
}

TEST(TelosDifferentialOracle, Wave3LargeSplitObjectCollisionsEraseReinsertAndCompact) {
    // Default-constructed (0 initial capacity) to heavily stress status==1 grow retries & status==2 splits!
    Buffer tb;
    legacy::BufferLegacy lb;
    tb.init_object();
    lb.init_object();

    constexpr int kNumKeys = 320;
    std::vector<std::string> keys;
    keys.reserve(kNumKeys);
    for (int i = 0; i < kNumKeys; ++i) {
        std::string k = "w3_key_" + std::to_string(i) + "_m_" + std::to_string((i * 53) % 101);
        keys.push_back(k);
        auto insert_one = [&](auto& b) {
            switch (i % 5) {
                case 0: b.set_i64(0, k, static_cast<int64_t>(i) * 1000003LL - 7777LL); break;
                case 1: b.set_f64(0, k, static_cast<double>(i) * 0.25 - 12.5); break;
                case 2: b.set_str(0, k, "val_str_" + std::to_string(i) + "_end"); break;
                case 3: b.set_bool(0, k, (i % 2) == 0); break;
                case 4: b.set_null(0, k); break;
            }
        };
        insert_one(tb);
        insert_one(lb);
    }

    // 20 forced same-hash keys spanning multiple splits + updates of existing colliding keys
    constexpr uint32_t kColHash = 0xCAFEBABEu;
    std::vector<std::string> col_keys;
    for (int i = 0; i < 20; ++i) {
        std::string ck = "collision_key_" + std::string(1, static_cast<char>('A' + i));
        col_keys.push_back(ck);
        const HashedKey hk(ck, kColHash);
        tb.set_i64(0, hk, 1000 + i);
        lb.set_i64(0, hk, 1000 + i);
    }
    // Overwrite colliding keys (including promoted medians!)
    for (int i = 0; i < 20; i += 2) {
        const HashedKey hk(col_keys[static_cast<size_t>(i)], kColHash);
        tb.set_str(0, hk, "updated_col_" + std::to_string(i));
        lb.set_str(0, hk, "updated_col_" + std::to_string(i));
    }

    expect_wire_bit_exact(tb, lb, "after 320 split keys + 20 colliding keys");

    // Erase every 5th regular key + half of colliding keys; verify double-erase returns false
    for (int i = 0; i < kNumKeys; i += 5) {
        const HashedKey hk(keys[static_cast<size_t>(i)]);
        EXPECT_TRUE(tb.erase(0, hk));
        EXPECT_TRUE(lb.erase(0, hk));
        EXPECT_FALSE(tb.erase(0, hk));
        EXPECT_FALSE(lb.erase(0, hk));
    }
    for (int i = 1; i < 20; i += 2) {
        const HashedKey hk(col_keys[static_cast<size_t>(i)], kColHash);
        EXPECT_TRUE(tb.erase(0, hk));
        EXPECT_TRUE(lb.erase(0, hk));
    }
    EXPECT_FALSE(tb.erase(0, "definitely_missing_key"));
    EXPECT_FALSE(lb.erase(0, "definitely_missing_key"));

    expect_wire_bit_exact(tb, lb, "after erases");

    // Verify from_view() does NOT materialize when erasing a missing key, and DOES materialize on hit
    {
        Buffer view_buf = Buffer::from_view(tb.data(), tb.size());
        EXPECT_TRUE(view_buf.is_view());
        EXPECT_FALSE(view_buf.erase(0, "definitely_missing_key"));
        EXPECT_TRUE(view_buf.is_view());
        EXPECT_TRUE(view_buf.erase(0, keys[1]));
        EXPECT_FALSE(view_buf.is_view());
        EXPECT_EQ(view_buf.get_type_noexcept(0, keys[1]), Type::Invalid);
    }

    // Re-insert half of the erased keys (must append over Type::Invalid tombstones!)
    for (int i = 0; i < kNumKeys; i += 10) {
        const HashedKey hk(keys[static_cast<size_t>(i)]);
        tb.set_str(0, hk, "reinserted_" + std::to_string(i));
        lb.set_str(0, hk, "reinserted_" + std::to_string(i));
    }

    expect_wire_bit_exact(tb, lb, "after re-inserts over tombstones");

    // Lookup + JSON serialization parity
    const BufferView tv(tb.data(), tb.size());
    const legacy::BufferViewLegacy lv = lb.view();
    for (int i = 0; i < kNumKeys; ++i) {
        compare_object_key_all_ops(tv, lv, 0, HashedKey(keys[static_cast<size_t>(i)]),
                                   "split320:" + keys[static_cast<size_t>(i)]);
    }
    for (int i = 0; i < 20; ++i) {
        const HashedKey hk(col_keys[static_cast<size_t>(i)], kColHash);
        compare_object_key_all_ops(tv, lv, 0, hk, "col20:" + col_keys[static_cast<size_t>(i)]);
    }

    const Buffer leg_as_buf(lb.data(), lb.size());
    const std::string json_telos = lite3_json::to_json_string(tb);
    const std::string json_legacy = lite3_json::to_json_string(leg_as_buf);
    EXPECT_EQ(json_telos, json_legacy);

    // Compact must preserve exact JSON semantics and shrink size (tombstones reclaimed)
    const size_t size_before_compact = tb.size();
    tb.compact();
    EXPECT_LT(tb.size(), size_before_compact);
    EXPECT_EQ(lite3_json::to_json_string(tb), json_legacy);
}

TEST(TelosDifferentialOracle, Wave3LargeSplitArrayAppendAndNestedContainers) {
    Buffer tb;
    legacy::BufferLegacy lb;
    tb.init_array();
    lb.init_array();
    expect_wire_bit_exact(tb, lb, "init_array");

    constexpr uint32_t kNumElems = 220;
    const std::array<std::byte, 5> sample_bytes = {
        std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}, std::byte{0x42}};

    for (uint32_t i = 0; i < kNumElems; ++i) {
        auto append_one = [&](auto& b) {
            switch (i % 9) {
                case 0: b.arr_append_null(0); break;
                case 1: b.arr_append_bool(0, (i & 1u) != 0); break;
                case 2: b.arr_append_i64(0, static_cast<int64_t>(i) * -99991LL); break;
                case 3: b.arr_append_f64(0, static_cast<double>(i) * 0.125 - 10.0); break;
                case 4: b.arr_append_str(0, "arr_str_" + std::to_string(i)); break;
                case 5: b.arr_append_bytes(0, sample_bytes); break;
                case 6: {
                    auto sp = b.arr_append_bytes_uninitialized(0, 7);
                    for (size_t j = 0; j < sp.size(); ++j) {
                        sp[j] = static_cast<std::byte>((i + j) & 0xFFu);
                    }
                    break;
                }
                case 7: {
                    const size_t obj_ofs = b.arr_append_obj(0);
                    for (int k = 0; k < 10; ++k) { // triggers nested object split!
                        b.set_i64(obj_ofs, "f_" + std::to_string(k), static_cast<int64_t>(i * 10 + k));
                    }
                    break;
                }
                case 8: {
                    const size_t sub_arr = b.arr_append_arr(0);
                    for (int k = 0; k < 10; ++k) { // triggers nested array split!
                        b.arr_append_i64(sub_arr, static_cast<int64_t>(i * 100 + k));
                    }
                    break;
                }
            }
        };
        append_one(tb);
        append_one(lb);
    }

    // Self-aliasing array append (appending string already stored in element 4!)
    tb.arr_append_str(0, tb.arr_get_str(0, 4));
    lb.arr_append_str(0, lb.view().arr_get_str(0, 4));

    expect_wire_bit_exact(tb, lb, "after 221 split array appends + nested splits + self-alias");

    const BufferView tv(tb.data(), tb.size());
    const legacy::BufferViewLegacy lv = lb.view();
    ASSERT_EQ(tv.arr_size(0), lv.arr_size(0));
    ASSERT_EQ(tv.arr_size(0), kNumElems + 1u);

    for (uint32_t i = 0; i <= kNumElems + 1u; ++i) {
        compare_array_index_all_ops(tv, lv, 0, i, "w3_arr[" + std::to_string(i) + "]");
    }

    const Buffer leg_as_buf(lb.data(), lb.size());
    EXPECT_EQ(lite3_json::to_json_string(tb), lite3_json::to_json_string(leg_as_buf));
}

TEST(TelosDifferentialOracle, Wave3ErrorAndExceptionParity) {
    // 1. Invalid alignment parity
    {
        Buffer tb;
        legacy::BufferLegacy lb;
        tb.init_object();
        lb.init_object();
        for (size_t bad_align : {size_t{0}, size_t{3}, size_t{5}, size_t{12}, size_t{32}}) {
            expect_exception_parity(
                [&] { return tb.set_bytes_aligned_uninitialized(0, "k", 8, bad_align).size(); },
                [&] { return lb.set_bytes_aligned_uninitialized(0, "k", 8, bad_align).size(); },
                "bad_align=" + std::to_string(bad_align));
        }
    }

    // 2. Invalid offset parity (uninitialized buffer & out-of-bounds offset)
    {
        Buffer tb_empty;
        legacy::BufferLegacy lb_empty;
        expect_exception_parity(
            [&] { tb_empty.set_i64(0, "k", 1); return 0; },
            [&] { lb_empty.set_i64(0, "k", 1); return 0; },
            "empty set_i64");
        expect_exception_parity(
            [&] { tb_empty.arr_append_i64(0, 1); return 0; },
            [&] { lb_empty.arr_append_i64(0, 1); return 0; },
            "empty arr_append_i64");
        expect_exception_parity(
            [&] { return tb_empty.erase(0, "k"); },
            [&] { return lb_empty.erase(0, "k"); },
            "empty erase");

        Buffer tb;
        legacy::BufferLegacy lb;
        tb.init_object();
        lb.init_object();
        for (size_t bad_ofs : {size_t{1}, size_t{96}, std::numeric_limits<size_t>::max()}) {
            expect_exception_parity(
                [&] { tb.set_i64(bad_ofs, "k", 1); return 0; },
                [&] { lb.set_i64(bad_ofs, "k", 1); return 0; },
                "bad_ofs set_i64=" + std::to_string(bad_ofs));
            expect_exception_parity(
                [&] { return tb.erase(bad_ofs, "k"); },
                [&] { return lb.erase(bad_ofs, "k"); },
                "bad_ofs erase=" + std::to_string(bad_ofs));
        }
    }

    // 3. Non-array arr_append_* parity
    {
        Buffer tb;
        legacy::BufferLegacy lb;
        tb.init_object();
        lb.init_object();
        expect_exception_parity(
            [&] { tb.arr_append_i64(0, 42); return 0; },
            [&] { lb.arr_append_i64(0, 42); return 0; },
            "non-array arr_append_i64");
        expect_exception_parity(
            [&] { tb.arr_append_str(0, "x"); return 0; },
            [&] { lb.arr_append_str(0, "x"); return 0; },
            "non-array arr_append_str");
        expect_exception_parity(
            [&] { return tb.arr_append_obj(0); },
            [&] { return lb.arr_append_obj(0); },
            "non-array arr_append_obj");
        expect_exception_parity(
            [&] { return tb.arr_append_arr(0); },
            [&] { return lb.arr_append_arr(0); },
            "non-array arr_append_arr");
    }

    // 4. Corrupt cyclic B-tree on erase, set, and arr_append
    {
        std::vector<uint8_t> cyclic_obj(2 * config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(cyclic_obj.data()));
        n0.set_gen_type(1, Type::Object);
        n0.set_child_offset(0, static_cast<uint32_t>(config::node_size));
        MutableNodeView n1(reinterpret_cast<PackedNodeLayout*>(cyclic_obj.data() + config::node_size));
        n1.set_gen_type(1, Type::Object);
        n1.set_child_offset(0, static_cast<uint32_t>(config::node_size));

        Buffer tb_e(cyclic_obj);
        legacy::BufferLegacy lb_e(cyclic_obj);
        expect_exception_parity(
            [&] { return tb_e.erase(0, "loop"); },
            [&] { return lb_e.erase(0, "loop"); },
            "cyclic erase");

        Buffer tb_s(cyclic_obj);
        legacy::BufferLegacy lb_s(cyclic_obj);
        expect_exception_parity(
            [&] { tb_s.set_i64(0, "loop", 1); return 0; },
            [&] { lb_s.set_i64(0, "loop", 1); return 0; },
            "cyclic set_i64");

        std::vector<uint8_t> cyclic_arr(2 * config::node_size, 0);
        MutableNodeView a0(reinterpret_cast<PackedNodeLayout*>(cyclic_arr.data()));
        a0.set_gen_type(1, Type::Array);
        a0.set_child_offset(0, static_cast<uint32_t>(config::node_size));
        MutableNodeView a1(reinterpret_cast<PackedNodeLayout*>(cyclic_arr.data() + config::node_size));
        a1.set_gen_type(1, Type::Array);
        a1.set_child_offset(0, static_cast<uint32_t>(config::node_size));

        Buffer tb_a(cyclic_arr);
        legacy::BufferLegacy lb_a(cyclic_arr);
        expect_exception_parity(
            [&] { tb_a.arr_append_i64(0, 1); return 0; },
            [&] { lb_a.arr_append_i64(0, 1); return 0; },
            "cyclic arr_append_i64");
    }

    // 5. Corrupt OOB child offset on set & arr_append
    {
        std::vector<uint8_t> oob_obj(config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(oob_obj.data()));
        n0.set_gen_type(1, Type::Object);
        n0.set_child_offset(0, 0xFFFF0000u);
        Buffer tb(oob_obj);
        legacy::BufferLegacy lb(oob_obj);
        expect_exception_parity(
            [&] { tb.set_i64(0, "x", 1); return 0; },
            [&] { lb.set_i64(0, "x", 1); return 0; },
            "oob child set_i64");

        std::vector<uint8_t> oob_arr(config::node_size, 0);
        MutableNodeView a0(reinterpret_cast<PackedNodeLayout*>(oob_arr.data()));
        a0.set_gen_type(1, Type::Array);
        a0.set_child_offset(0, 0xFFFF0000u);
        Buffer tba(oob_arr);
        legacy::BufferLegacy lba(oob_arr);
        expect_exception_parity(
            [&] { tba.arr_append_i64(0, 1); return 0; },
            [&] { lba.arr_append_i64(0, 1); return 0; },
            "oob child arr_append_i64");
    }

    // 6. Wave 3 shim null-pointer & kMaxSliceLen guards
    {
        uint8_t dummy = 0;
        const size_t over_max = telos_shim::kMaxSliceLen + 1u;
        EXPECT_FALSE(telos_shim::init_structure(nullptr, 128, 6).has_value());
        EXPECT_FALSE(telos_shim::init_structure(&dummy, over_max, 6).has_value());
        EXPECT_FALSE(telos_shim::set_entry(nullptr, 128, 96, 0, "k", 1u, 0, nullptr, 0, 1, false, false, true, 0, -1, 0, 0).ok);
        EXPECT_FALSE(telos_shim::set_entry(&dummy, over_max, 96, 0, "k", 1u, 0, nullptr, 0, 1, false, false, true, 0, -1, 0, 0).ok);
        EXPECT_FALSE(telos_shim::arr_append_entry(nullptr, 128, 96, 0, 0, nullptr, 0, false).ok);
        EXPECT_FALSE(telos_shim::arr_append_entry(&dummy, over_max, 96, 0, 0, nullptr, 0, false).ok);
        EXPECT_FALSE(telos_shim::erase_key(nullptr, 128, 96, 0, "k", 1u).ok);
        EXPECT_FALSE(telos_shim::erase_key(&dummy, over_max, 96, 0, "k", 1u).ok);
    }
}

TEST(TelosDifferentialOracle, Wave3EdgeCasesDepthViewsCollisionsAndCorruptionParity) {
    // 1. Non-cyclic 13-node linear chain (depth 12 -> -4 max height exceeded) + depth-11 OOB child (-5 beats -4)
    {
        auto build_linear_chain = [](Type node_type, size_t num_nodes, bool oob_last_child) {
            std::vector<uint8_t> raw(num_nodes * config::node_size, 0);
            for (size_t i = 0; i < num_nodes; ++i) {
                MutableNodeView n(reinterpret_cast<PackedNodeLayout*>(raw.data() + i * config::node_size));
                n.set_gen_type(1, node_type);
                if (i + 1 < num_nodes) {
                    n.set_child_offset(0, static_cast<uint32_t>((i + 1) * config::node_size));
                } else if (oob_last_child) {
                    n.set_child_offset(0, 0xFFFF0000u);
                }
            }
            return raw;
        };

        // 13 nodes: depth 0..12 -> depth 12 exceeds config::tree_height_max + 2 (11)
        const auto chain13_obj = build_linear_chain(Type::Object, 13, false);
        {
            Buffer tb(chain13_obj);
            legacy::BufferLegacy lb(chain13_obj);
            expect_exception_parity(
                [&] { tb.set_i64(0, "deep", 1); return 0; },
                [&] { lb.set_i64(0, "deep", 1); return 0; },
                "non-cyclic 13-node object set_i64 -> -4");
        }
        const auto chain13_arr = build_linear_chain(Type::Array, 13, false);
        {
            Buffer tb(chain13_arr);
            legacy::BufferLegacy lb(chain13_arr);
            expect_exception_parity(
                [&] { tb.arr_append_i64(0, 1); return 0; },
                [&] { lb.arr_append_i64(0, 1); return 0; },
                "non-cyclic 13-node array arr_append_i64 -> -4");
        }

        // 12 nodes (depth 0..11) where depth-11 node points to an OOB child -> -5 MUST beat -4!
        const auto chain12_oob_obj = build_linear_chain(Type::Object, 12, true);
        {
            Buffer tb(chain12_oob_obj);
            legacy::BufferLegacy lb(chain12_oob_obj);
            expect_exception_parity(
                [&] { tb.set_i64(0, "deep_oob", 1); return 0; },
                [&] { lb.set_i64(0, "deep_oob", 1); return 0; },
                "depth-11 OOB child object set_i64 -> -5 beats -4");
        }
        const auto chain12_oob_arr = build_linear_chain(Type::Array, 12, true);
        {
            Buffer tb(chain12_oob_arr);
            legacy::BufferLegacy lb(chain12_oob_arr);
            expect_exception_parity(
                [&] { tb.arr_append_i64(0, 1); return 0; },
                [&] { lb.arr_append_i64(0, 1); return 0; },
                "depth-11 OOB child array arr_append_i64 -> -5 beats -4");
        }
    }

    // 2. set_bytes_aligned_uninitialized overwriting both aligned (in-place) and unaligned (append-fallback) slots + empty key
    {
        Buffer tb;
        legacy::BufferLegacy lb;
        tb.init_object();
        lb.init_object();

        // Empty key write & overwrite (guards slice_copy len == 0 / nullptr)
        tb.set_i64(0, "", 123);
        lb.set_i64(0, "", 123);
        tb.set_str(0, "", "empty_key_val");
        lb.set_str(0, "", "empty_key_val");
        expect_wire_bit_exact(tb, lb, "empty key set & overwrite");

        // (a) Initial 16B-aligned slot -> overwrite with same-size 16B-aligned uninitialized (MUST be in-place!)
        auto t_al = tb.set_bytes_aligned_uninitialized(0, "al16", 32, 16);
        auto l_al = lb.set_bytes_aligned_uninitialized(0, "al16", 32, 16);
        ASSERT_EQ(t_al.size(), 32u);
        ASSERT_EQ(l_al.size(), 32u);
        for (size_t i = 0; i < 32; ++i) {
            t_al[i] = static_cast<std::byte>(0x10 + i);
            l_al[i] = static_cast<std::byte>(0x10 + i);
        }
        const size_t sz_before_inplace = tb.size();
        auto t_al2 = tb.set_bytes_aligned_uninitialized(0, "al16", 32, 16);
        auto l_al2 = lb.set_bytes_aligned_uninitialized(0, "al16", 32, 16);
        EXPECT_EQ(tb.size(), sz_before_inplace);
        EXPECT_EQ(lb.size(), sz_before_inplace);
        EXPECT_EQ((reinterpret_cast<const uint8_t*>(t_al2.data()) - tb.data()) % 16u, 0u);
        EXPECT_EQ((reinterpret_cast<const uint8_t*>(l_al2.data()) - lb.data()) % 16u, 0u);
        for (size_t i = 0; i < 32; ++i) {
            t_al2[i] = static_cast<std::byte>(0xA0 + i);
            l_al2[i] = static_cast<std::byte>(0xA0 + i);
        }
        expect_wire_bit_exact(tb, lb, "aligned uninitialized in-place overwrite");

        // (b) Find/create an unaligned same-size bytes slot, then overwrite with 16B-aligned uninitialized (MUST append!)
        tb.set_i64(0, "pad_nudge", 1);
        lb.set_i64(0, "pad_nudge", 1);
        const std::vector<std::byte> raw32(32, std::byte{0x55});
        // Pick a key name whose payload offset is guaranteed NOT 16B aligned
        std::string unaligned_key = "u";
        for (int attempt = 0; attempt < 4; ++attempt) {
            Buffer probe_b(tb.data(), tb.size());
            probe_b.set_bytes(0, unaligned_key, raw32);
            auto sp = probe_b.get_bytes(0, unaligned_key);
            if ((reinterpret_cast<const uint8_t*>(sp.data()) - probe_b.data()) % 16u != 0u) {
                break;
            }
            unaligned_key.push_back('x');
        }
        tb.set_bytes(0, unaligned_key, raw32);
        lb.set_bytes(0, unaligned_key, raw32);
        auto sp_pre = tb.get_bytes(0, unaligned_key);
        ASSERT_NE((reinterpret_cast<const uint8_t*>(sp_pre.data()) - tb.data()) % 16u, 0u);

        const size_t sz_before_fallback = tb.size();
        auto t_fb = tb.set_bytes_aligned_uninitialized(0, unaligned_key, 32, 16);
        auto l_fb = lb.set_bytes_aligned_uninitialized(0, unaligned_key, 32, 16);
        EXPECT_GT(tb.size(), sz_before_fallback);
        EXPECT_EQ((reinterpret_cast<const uint8_t*>(t_fb.data()) - tb.data()) % 16u, 0u);
        EXPECT_EQ((reinterpret_cast<const uint8_t*>(l_fb.data()) - lb.data()) % 16u, 0u);
        for (size_t i = 0; i < 32; ++i) {
            t_fb[i] = static_cast<std::byte>(0xC0 + i);
            l_fb[i] = static_cast<std::byte>(0xC0 + i);
        }
        expect_wire_bit_exact(tb, lb, "aligned uninitialized append-fallback overwrite");
    }

    // 3. Buffer::from_view with arr_append_*, set_*, and erase (tombstoned/missing/live)
    {
        // Object view: arr_append_* fails with "Not an array" and MUST stay is_view() == true
        Buffer src_obj;
        src_obj.init_object();
        src_obj.set_i64(0, "live", 7);
        src_obj.set_i64(0, "dead", 9);
        ASSERT_TRUE(src_obj.erase(0, "dead"));

        Buffer v_obj = Buffer::from_view(src_obj.data(), src_obj.size());
        EXPECT_TRUE(v_obj.is_view());
        EXPECT_THROW(v_obj.arr_append_i64(0, 1), exception);
        EXPECT_TRUE(v_obj.is_view());

        // Erase on already-tombstoned key returns false and stays is_view() == true
        EXPECT_FALSE(v_obj.erase(0, "dead"));
        EXPECT_TRUE(v_obj.is_view());
        EXPECT_FALSE(v_obj.erase(0, "missing"));
        EXPECT_TRUE(v_obj.is_view());

        // set_* on from_view materializes and matches BufferLegacy bit-for-bit
        legacy::BufferLegacy l_obj(std::vector<uint8_t>(src_obj.data(), src_obj.data() + src_obj.size()));
        v_obj.set_str(0, "added", "from_view_set");
        l_obj.set_str(0, "added", "from_view_set");
        EXPECT_FALSE(v_obj.is_view());
        expect_wire_bit_exact(v_obj, l_obj, "from_view set_str materialization");

        // Array view: valid arr_append_* materializes and matches BufferLegacy bit-for-bit
        Buffer src_arr;
        src_arr.init_array();
        src_arr.arr_append_i64(0, 10);
        src_arr.arr_append_str(0, "twenty");

        Buffer v_arr = Buffer::from_view(src_arr.data(), src_arr.size());
        legacy::BufferLegacy l_arr(std::vector<uint8_t>(src_arr.data(), src_arr.data() + src_arr.size()));
        EXPECT_TRUE(v_arr.is_view());
        v_arr.arr_append_i64(0, 30);
        l_arr.arr_append_i64(0, 30);
        EXPECT_FALSE(v_arr.is_view());
        expect_wire_bit_exact(v_arr, l_arr, "from_view arr_append_i64 materialization");
    }

    // 4. Buffer::erase on Array root, corrupt key tag, and self-aliasing key (plus from_view non-materialization)
    {
        // (a) Erase on Array root -> false, no mutation
        Buffer t_arr;
        legacy::BufferLegacy l_arr;
        t_arr.init_array();
        l_arr.init_array();
        t_arr.arr_append_i64(0, 42);
        l_arr.arr_append_i64(0, 42);
        EXPECT_FALSE(t_arr.erase(0, "k"));
        EXPECT_FALSE(l_arr.erase(0, "k"));
        expect_wire_bit_exact(t_arr, l_arr, "erase on array root");

        Buffer v_arr = Buffer::from_view(t_arr.data(), t_arr.size());
        EXPECT_FALSE(v_arr.erase(0, "k"));
        EXPECT_TRUE(v_arr.is_view());

        // (b) Erase with corrupt key tag -> false parity (and from_view stays view)
        Buffer base_obj;
        base_obj.init_object();
        base_obj.set_i64(0, "badtag", 1);
        std::vector<uint8_t> corrupt_tag_bytes(base_obj.data(), base_obj.data() + base_obj.size());
        auto* p0 = reinterpret_cast<PackedNodeLayout*>(corrupt_tag_bytes.data());
        p0->kv_ofs[0] = static_cast<uint32_t>(corrupt_tag_bytes.size() + 64u);
        Buffer t_ct(corrupt_tag_bytes);
        legacy::BufferLegacy l_ct(corrupt_tag_bytes);
        EXPECT_FALSE(t_ct.erase(0, "badtag"));
        EXPECT_FALSE(l_ct.erase(0, "badtag"));
        Buffer v_ct = Buffer::from_view(corrupt_tag_bytes.data(), corrupt_tag_bytes.size());
        EXPECT_FALSE(v_ct.erase(0, "badtag"));
        EXPECT_TRUE(v_ct.is_view());

        // (c) Self-aliasing key on erase (key string_view lives inside the Buffer itself!)
        Buffer t_sa;
        legacy::BufferLegacy l_sa;
        t_sa.init_object();
        l_sa.init_object();
        t_sa.set_str(0, "key_holder", "victim_key");
        l_sa.set_str(0, "key_holder", "victim_key");
        t_sa.set_i64(0, "victim_key", 999);
        l_sa.set_i64(0, "victim_key", 999);
        const std::string_view t_alias_key = t_sa.get_str(0, "key_holder");
        const std::string_view l_alias_key = l_sa.view().get_str(0, "key_holder");
        EXPECT_TRUE(t_sa.erase(0, t_alias_key));
        EXPECT_TRUE(l_sa.erase(0, l_alias_key));
        EXPECT_FALSE(t_sa.erase(0, t_alias_key));
        EXPECT_FALSE(l_sa.erase(0, l_alias_key));
        expect_wire_bit_exact(t_sa, l_sa, "self-aliasing erase");
    }

    // 5. Promoted-median hash collision + status==1 capacity grow (7 colliding keys -> tight buffer -> 512B overwrite of median)
    {
        constexpr uint32_t kMedColHash = 0x5A5A1234u;
        std::vector<std::string> ckeys;
        for (int i = 0; i < 7; ++i) {
            ckeys.push_back("medcol_" + std::to_string(i));
        }
        Buffer t_build;
        legacy::BufferLegacy l_build;
        t_build.init_object();
        l_build.init_object();
        for (int i = 0; i < 7; ++i) {
            const HashedKey hk(ckeys[static_cast<size_t>(i)], kMedColHash);
            t_build.set_i64(0, hk, 100 + i);
            l_build.set_i64(0, hk, 100 + i);
        }
        expect_wire_bit_exact(t_build, l_build, "7 colliding keys before tight median overwrite");

        // Re-construct tightly (m_data.size() == m_used_size) so split + 512B append forces capacity grow!
        std::vector<uint8_t> tight(t_build.data(), t_build.data() + t_build.size());
        Buffer tb(tight);
        legacy::BufferLegacy lb(tight);
        const std::string big512(512, 'M');
        const HashedKey med_hk(ckeys[3], kMedColHash); // exact lexicographical median (index 3 of 0..6)
        tb.set_str(0, med_hk, big512);
        lb.set_str(0, med_hk, big512);
        expect_wire_bit_exact(tb, lb, "promoted median collision + capacity grow 512B overwrite");
        EXPECT_EQ(tb.get_str(0, med_hk), big512);
        for (int i = 0; i < 7; ++i) {
            if (i == 3) continue;
            const HashedKey hk(ckeys[static_cast<size_t>(i)], kMedColHash);
            EXPECT_EQ(tb.get_i64(0, hk), 100 + i);
            EXPECT_EQ(lb.view().get_i64(0, hk), 100 + i);
        }
    }

    // 6. Self-aliasing payload > 64 bytes (val_heap branch) + exception parity for -6, -7, -10, -11, -12
    {
        // (a) Self-aliasing > 64 bytes in both Object set_str/set_bytes and Array arr_append_str/arr_append_bytes
        Buffer tb;
        legacy::BufferLegacy lb;
        tb.init_object();
        lb.init_object();
        std::string big_str(256, 'A');
        for (size_t i = 0; i < big_str.size(); ++i) {
            big_str[i] = static_cast<char>('a' + (i % 26));
        }
        tb.set_str(0, "src256", big_str);
        lb.set_str(0, "src256", big_str);
        const std::string_view t_s256 = tb.get_str(0, "src256");
        const std::string_view l_s256 = lb.view().get_str(0, "src256");
        tb.set_str(0, "dst256", t_s256);
        lb.set_str(0, "dst256", l_s256);
        expect_wire_bit_exact(tb, lb, "self-aliasing 256B set_str (val_heap)");

        const size_t t_a = tb.set_arr(0, "arr256");
        const size_t l_a = lb.set_arr(0, "arr256");
        ASSERT_EQ(t_a, l_a);
        const std::string_view t_s256_b = tb.get_str(0, "src256");
        const std::string_view l_s256_b = lb.view().get_str(0, "src256");
        tb.arr_append_str(t_a, t_s256_b);
        lb.arr_append_str(l_a, l_s256_b);
        expect_wire_bit_exact(tb, lb, "self-aliasing 256B arr_append_str (val_heap)");

        // (b) Error -6 ("Corrupt B-tree parent link"): mismatched start_parent_ofs/start_i_in_parent via shim
        {
            std::vector<uint8_t> two_nodes(1024, 0);
            const size_t used_two = 2 * config::node_size;
            MutableNodeView p(reinterpret_cast<PackedNodeLayout*>(two_nodes.data()));
            p.set_gen_type(1, Type::Object);
            p.set_size_kc(0, 1);
            p.set_child_offset(0, static_cast<uint32_t>(config::node_size));
            MutableNodeView c(reinterpret_cast<PackedNodeLayout*>(two_nodes.data() + config::node_size));
            c.set_gen_type(1, Type::Object);
            c.set_size_kc(0, 7);
            const auto r_parent = telos_shim::set_entry(
                two_nodes.data(), two_nodes.size(), used_two, 0,
                "k", 1u, static_cast<uint8_t>(Type::Int64), nullptr, 8, 1,
                false, false, false, config::node_size, 0, /*wrong i_in_parent=*/1, 1);
            EXPECT_FALSE(r_parent.ok);
            EXPECT_EQ(r_parent.err, -6);
        }

        // Helper to build a 1-key object for corrupt value/key-tag exception parity tests
        auto make_one_key_obj = [](std::string_view k, std::string_view val) {
            Buffer b;
            b.init_object();
            b.set_str(0, k, val);
            return std::vector<uint8_t>(b.data(), b.data() + b.size());
        };

        // (c) Error -7 ("Corrupted value in buffer"): String length claims 10000 bytes past EOF
        {
            auto raw = make_one_key_obj("k7", "hello");
            const auto* p = reinterpret_cast<const PackedNodeLayout*>(raw.data());
            const size_t vo = p->kv_ofs[0] + 1 + 3; // 1B tag + "k7\0"
            ASSERT_EQ(raw[vo], static_cast<uint8_t>(Type::String));
            const uint32_t huge_len = 10000u;
            std::memcpy(raw.data() + vo + 1, &huge_len, 4);
            Buffer tb7(raw);
            legacy::BufferLegacy lb7(raw);
            expect_exception_parity(
                [&] { tb7.set_i64(0, "k7", 1); return 0; },
                [&] { lb7.set_i64(0, "k7", 1); return 0; },
                "error -7 Corrupted value in buffer");
        }

        // (d) Error -10 ("Corrupted key tag in buffer"): kv_ofs[0] points past used_size
        {
            auto raw = make_one_key_obj("k10", "hello");
            auto* p = reinterpret_cast<PackedNodeLayout*>(raw.data());
            p->kv_ofs[0] = static_cast<uint32_t>(raw.size() + 32u);
            Buffer tb10(raw);
            legacy::BufferLegacy lb10(raw);
            expect_exception_parity(
                [&] { tb10.set_i64(0, "k10", 1); return 0; },
                [&] { lb10.set_i64(0, "k10", 1); return 0; },
                "error -10 Corrupted key tag in buffer");
        }

        // (e) Error -11 ("Corrupted value offset in buffer"): truncate right before value tag byte
        {
            auto raw = make_one_key_obj("k11", "hello");
            const auto* p = reinterpret_cast<const PackedNodeLayout*>(raw.data());
            const size_t vo = p->kv_ofs[0] + 1 + 4; // 1B tag + "k11\0"
            raw.resize(vo); // vo == used_size -> out of bounds!
            Buffer tb11(raw);
            legacy::BufferLegacy lb11(raw);
            expect_exception_parity(
                [&] { tb11.set_i64(0, "k11", 1); return 0; },
                [&] { lb11.set_i64(0, "k11", 1); return 0; },
                "error -11 Corrupted value offset in buffer");
        }

        // (f) Error -12 ("Corrupted value length in buffer"): String tag present, 4B length truncated to 2B
        {
            auto raw = make_one_key_obj("k12", "hello");
            const auto* p = reinterpret_cast<const PackedNodeLayout*>(raw.data());
            const size_t vo = p->kv_ofs[0] + 1 + 4; // 1B tag + "k12\0"
            ASSERT_EQ(raw[vo], static_cast<uint8_t>(Type::String));
            raw.resize(vo + 3); // only 1B tag + 2B of length (< 5B needed!)
            Buffer tb12(raw);
            legacy::BufferLegacy lb12(raw);
            expect_exception_parity(
                [&] { tb12.set_i64(0, "k12", 1); return 0; },
                [&] { lb12.set_i64(0, "k12", 1); return 0; },
                "error -12 Corrupted value length in buffer");
        }
    }
}

// ============================================================================
// Wave 4 Differential Oracle: Verified Iterator, ViewIterator, bitcast f64 & JSON
// ============================================================================

namespace {

void expect_iter_parity_at(const Buffer& buf, size_t node_ofs, const std::string& ctx) {
    std::vector<legacy::LegacyIterEntry> leg_entries;
    bool leg_max_h = false;
    ASSERT_TRUE(legacy::collect_entries_legacy(buf.data(), buf.size(), node_ofs, leg_entries, &leg_max_h))
        << ctx;
    ASSERT_FALSE(leg_max_h) << ctx;

    std::vector<legacy::LegacyIterEntry> buf_entries;
    for (auto it = buf.begin(node_ofs); it != buf.end(node_ofs); ++it) {
        buf_entries.push_back({it->key, it->value_offset, it->value_type});
    }

    const BufferView bv(buf.data(), buf.size());
    std::vector<legacy::LegacyIterEntry> view_entries;
    for (auto it = bv.begin(node_ofs); it != bv.end(node_ofs); ++it) {
        view_entries.push_back({it->key, it->value_offset, it->value_type});
    }

    ASSERT_EQ(buf_entries.size(), leg_entries.size()) << ctx << " (Buffer::begin vs legacy)";
    ASSERT_EQ(view_entries.size(), leg_entries.size()) << ctx << " (BufferView::begin vs legacy)";
    for (size_t i = 0; i < leg_entries.size(); ++i) {
        EXPECT_EQ(buf_entries[i].key, leg_entries[i].key) << ctx << " idx=" << i;
        EXPECT_EQ(buf_entries[i].value_offset, leg_entries[i].value_offset) << ctx << " idx=" << i;
        EXPECT_EQ(buf_entries[i].value_type, leg_entries[i].value_type) << ctx << " idx=" << i;
        EXPECT_EQ(view_entries[i].key, leg_entries[i].key) << ctx << " view idx=" << i;
        EXPECT_EQ(view_entries[i].value_offset, leg_entries[i].value_offset) << ctx << " view idx=" << i;
        EXPECT_EQ(view_entries[i].value_type, leg_entries[i].value_type) << ctx << " view idx=" << i;
    }
}

} // namespace

TEST(TelosDifferentialOracle, Wave4IteratorAndViewIteratorParity) {
    // 1. Empty object & empty array
    {
        Buffer empty_obj;
        empty_obj.init_object();
        expect_iter_parity_at(empty_obj, 0, "empty object");
        EXPECT_EQ(empty_obj.begin(0), empty_obj.end(0));

        Buffer empty_arr;
        empty_arr.init_array();
        expect_iter_parity_at(empty_arr, 0, "empty array");
        EXPECT_EQ(empty_arr.begin(0), empty_arr.end(0));
    }

    // 2. Single-element object & array (verifies equality on last element where m_depth == -1)
    {
        Buffer single_obj;
        single_obj.init_object();
        single_obj.set_i64(0, "only", 77);
        expect_iter_parity_at(single_obj, 0, "single object");
        auto it1 = single_obj.begin(0);
        auto it2 = single_obj.begin(0);
        ASSERT_NE(it1, single_obj.end(0));
        EXPECT_EQ(it1, it2);
        EXPECT_EQ(it1.key(), "only");
        ++it1;
        EXPECT_NE(it1, it2);
        EXPECT_EQ(it1, single_obj.end(0));

        Buffer single_arr;
        single_arr.init_array();
        single_arr.arr_append_str(0, "sole");
        expect_iter_parity_at(single_arr, 0, "single array");
        const BufferView bv(single_arr.data(), single_arr.size());
        auto v1 = bv.begin(0);
        auto v2 = bv.begin(0);
        EXPECT_EQ(v1, v2);
        ++v1;
        EXPECT_EQ(v1, bv.end(0));

        // Special keys: empty key "", embedded-NUL key, and 2-byte varint 80-byte key
        Buffer special_obj;
        special_obj.init_object();
        const std::string nul_k("a\0b", 3);
        const std::string long_k(80, 'z');
        special_obj.set_i64(0, "", 1);
        special_obj.set_i64(0, nul_k, 2);
        special_obj.set_i64(0, long_k, 3);
        expect_iter_parity_at(special_obj, 0, "special keys (empty, embedded-NUL, 2B varint)");
    }

    // 3. 320-key split object with 20 DJB2 hash collisions and 50 tombstoned/erased keys
    {
        Buffer obj(65536);
        obj.init_object();
        std::vector<HashedKey> all_keys;
        std::vector<std::string> key_storage;
        key_storage.reserve(320);

        // 300 regular keys spanning multiple B-tree levels
        for (int i = 0; i < 300; ++i) {
            key_storage.push_back("iter_key_" + std::to_string(i) + "_m" + std::to_string((i * 29) % 89));
        }
        // 20 forced same-hash colliding keys spanning splits
        constexpr uint32_t kColHash = 0xCAFEBABEu;
        for (int i = 0; i < 20; ++i) {
            key_storage.push_back("col_iter_" + std::to_string(i));
        }

        for (size_t i = 0; i < 300; ++i) {
            HashedKey hk(key_storage[i]);
            switch (i % 5) {
                case 0: obj.set_i64(0, hk, static_cast<int64_t>(i) * 13); break;
                case 1: obj.set_f64(0, hk, static_cast<double>(i) * 0.25); break;
                case 2: obj.set_str(0, hk, "v_" + std::to_string(i)); break;
                case 3: obj.set_bool(0, hk, (i % 2) == 0); break;
                case 4: obj.set_null(0, hk); break;
            }
            all_keys.push_back(hk);
        }
        for (size_t i = 300; i < 320; ++i) {
            HashedKey hk(key_storage[i], kColHash);
            obj.set_i64(0, hk, static_cast<int64_t>(i));
            all_keys.push_back(hk);
        }

        // Erase 50 keys (including some colliding keys and boundary keys)
        for (size_t i = 0; i < 50; ++i) {
            const size_t victim = (i < 44) ? (i * 6 + 1) : (300 + (i - 44) * 3);
            ASSERT_TRUE(obj.erase(0, all_keys[victim]));
        }

        expect_iter_parity_at(obj, 0, "320-key split object with 20 collisions & 50 tombstones");

        // Verify live count == 270
        size_t live = 0;
        for (auto it = obj.begin(0); it != obj.end(0); ++it) {
            ++live;
        }
        EXPECT_EQ(live, 270u);

        // Verify Iterator == / != at start, mid, last, and end
        auto a = obj.begin(0);
        auto b = obj.begin(0);
        EXPECT_EQ(a, b);
        for (size_t step = 0; step < 135; ++step) {
            ++a;
            ++b;
        }
        EXPECT_EQ(a, b);
        ++a;
        EXPECT_NE(a, b);
        ++b;
        EXPECT_EQ(a, b);
        for (size_t step = 136; step < 269; ++step) {
            ++a;
            ++b;
        }
        EXPECT_EQ(a, b); // both at last element!
        ++a;
        EXPECT_EQ(a, obj.end(0));
        EXPECT_NE(a, b);
        ++b;
        EXPECT_EQ(a, b);

        // Verify Buffer::from_view iteration stays is_view() == true
        Buffer view_buf = Buffer::from_view(obj.data(), obj.size());
        EXPECT_TRUE(view_buf.is_view());
        expect_iter_parity_at(view_buf, 0, "from_view 320-key object");
        EXPECT_TRUE(view_buf.is_view());

        // Verify Iterator invalidation detection after mutation
        auto inv_it = obj.begin(0);
        ASSERT_NE(inv_it, obj.end(0));
        auto inv_it2 = obj.begin(0);
        EXPECT_EQ(inv_it, inv_it2);
        obj.set_i64(0, "post_iter_mutation", 999);
        EXPECT_FALSE(inv_it == inv_it2);
        EXPECT_THROW((void)*inv_it, exception);
        EXPECT_THROW((void)++inv_it, exception);
    }

    // 4. 220-element split array with nested objects & arrays
    {
        Buffer arr(65536);
        arr.init_array();
        std::vector<size_t> nested_offsets;
        for (uint32_t i = 0; i < 220; ++i) {
            if (i % 5 == 0) {
                const size_t sub_o = arr.arr_append_obj(0);
                for (int k = 0; k < 10; ++k) {
                    arr.set_i64(sub_o, "f" + std::to_string(k), static_cast<int64_t>(i * 10 + k));
                }
                nested_offsets.push_back(sub_o);
            } else if (i % 5 == 1) {
                const size_t sub_a = arr.arr_append_arr(0);
                for (int k = 0; k < 9; ++k) {
                    arr.arr_append_i64(sub_a, static_cast<int64_t>(k));
                }
                nested_offsets.push_back(sub_a);
            } else if (i % 5 == 2) {
                arr.arr_append_str(0, "s_" + std::to_string(i));
            } else if (i % 5 == 3) {
                arr.arr_append_f64(0, static_cast<double>(i) * 1.5);
            } else {
                arr.arr_append_bool(0, (i % 2) == 0);
            }
        }
        expect_iter_parity_at(arr, 0, "220-element split array");
        for (size_t idx = 0; idx < nested_offsets.size(); ++idx) {
            expect_iter_parity_at(arr, nested_offsets[idx],
                                  "nested sub-container #" + std::to_string(idx));
        }

        // Verify nested sub-container Iterator invalidation when nested node is mutated
        const size_t first_sub = nested_offsets[0];
        auto sub_it = arr.begin(first_sub);
        ASSERT_NE(sub_it, arr.end(first_sub));
        arr.set_i64(first_sub, "extra_nested", 123);
        EXPECT_THROW((void)*sub_it, exception);
    }

    // 5. Corrupt cyclic B-tree, OOB child, corrupt key tag, and tombstone DAG bomb
    {
        // (a) Cyclic B-tree (root -> child1 -> child1 self-cycle on child_ofs[0])
        std::vector<uint8_t> cyclic(2 * config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(cyclic.data()));
        n0.set_gen_type(1, Type::Object);
        n0.set_child_offset(0, static_cast<uint32_t>(config::node_size));
        MutableNodeView n1(reinterpret_cast<PackedNodeLayout*>(cyclic.data() + config::node_size));
        n1.set_gen_type(1, Type::Object);
        n1.set_child_offset(0, static_cast<uint32_t>(config::node_size));

        Buffer cyc_buf = Buffer::from_view(cyclic.data(), cyclic.size());
        try {
            (void)cyc_buf.begin(0);
            FAIL() << "Expected Iterator on cyclic B-tree to throw";
        } catch (const exception& e) {
            EXPECT_STREQ(e.what(), "Corrupt B-tree: max height exceeded");
        }
        const BufferView cyc_view(cyclic.data(), cyclic.size());
        EXPECT_EQ(cyc_view.begin(0), cyc_view.end(0));

        std::vector<legacy::LegacyIterEntry> leg_out;
        bool leg_max_h = false;
        EXPECT_FALSE(legacy::collect_entries_legacy(cyclic.data(), cyclic.size(), 0, leg_out, &leg_max_h));
        EXPECT_TRUE(leg_max_h);

        // (b) Corrupt OOB child pointer
        std::vector<uint8_t> oob_child(config::node_size, 0);
        MutableNodeView oob_n(reinterpret_cast<PackedNodeLayout*>(oob_child.data()));
        oob_n.set_gen_type(1, Type::Object);
        oob_n.set_child_offset(0, 4096u);
        Buffer oob_buf = Buffer::from_view(oob_child.data(), oob_child.size());
        EXPECT_EQ(oob_buf.begin(0), oob_buf.end(0));
        const BufferView oob_view(oob_child.data(), oob_child.size());
        EXPECT_EQ(oob_view.begin(0), oob_view.end(0));

        // (c) Corrupt key tag (kv_ofs[0] points past EOF)
        Buffer bad_tag_src;
        bad_tag_src.init_object();
        bad_tag_src.set_i64(0, "k", 1);
        std::vector<uint8_t> bad_tag(bad_tag_src.data(), bad_tag_src.data() + bad_tag_src.size());
        reinterpret_cast<PackedNodeLayout*>(bad_tag.data())->kv_ofs[0] =
            static_cast<uint32_t>(bad_tag.size() + 32u);
        Buffer bad_tag_buf = Buffer::from_view(bad_tag.data(), bad_tag.size());
        EXPECT_EQ(bad_tag_buf.begin(0), bad_tag_buf.end(0));
        const BufferView bad_tag_view(bad_tag.data(), bad_tag.size());
        EXPECT_EQ(bad_tag_view.begin(0), bad_tag_view.end(0));

        // (d) Adversarial tombstone DAG bomb (8-level DAG where all 8 child pointers point to next level,
        //     all leaves hold Type::Invalid tombstones -> 8^7 = 2,097,152 paths in a 1 KiB buffer!).
        //     Bounded step budget in lite3_telos_iter_next terminates in microseconds instead of hanging!
        constexpr size_t kLevels = 8;
        std::vector<uint8_t> dag(kLevels * config::node_size + 16, 0);
        const uint32_t tomb_ofs = static_cast<uint32_t>(kLevels * config::node_size);
        dag[tomb_ofs] = static_cast<uint8_t>(Type::Invalid);
        for (size_t lvl = 0; lvl < kLevels; ++lvl) {
            auto* p = reinterpret_cast<PackedNodeLayout*>(dag.data() + lvl * config::node_size);
            MutableNodeView nv(p);
            nv.set_gen_type(1, Type::Array);
            nv.set_size_kc(7, 7);
            for (int k = 0; k < 7; ++k) {
                p->hashes[k] = static_cast<uint32_t>(k);
                p->kv_ofs[k] = tomb_ofs;
            }
            if (lvl + 1 < kLevels) {
                const uint32_t next_ofs = static_cast<uint32_t>((lvl + 1) * config::node_size);
                for (int c = 0; c < 8; ++c) {
                    p->child_ofs[c] = next_ofs;
                }
            }
        }
        const BufferView dag_view(dag.data(), dag.size());
        EXPECT_EQ(dag_view.begin(0), dag_view.end(0));

        // (e) iter_step_from_stack non-leftmost child descent (child_ofs[kidx + 1]):
        //     Case 1: 1-key node with child_ofs[0] == 0 and cyclic/OOB child_ofs[1]
        //             (hits child_ofs[1] descent directly inside iter_init -> iter_step_from_stack).
        {
            Buffer base_1k;
            base_1k.init_object();
            base_1k.set_i64(0, "k0", 10);
            const size_t base_sz = base_1k.size();

            // Cyclic child_ofs[1] -> status -4 ("Corrupt B-tree: max height exceeded")
            std::vector<uint8_t> cyc_r(base_sz + config::node_size, 0);
            std::memcpy(cyc_r.data(), base_1k.data(), base_sz);
            const uint32_t cyc_node_ofs = static_cast<uint32_t>(base_sz);
            MutableNodeView r_nv(reinterpret_cast<PackedNodeLayout*>(cyc_r.data()));
            r_nv.set_child_offset(0, 0u);
            r_nv.set_child_offset(1, cyc_node_ofs);
            MutableNodeView c_nv(reinterpret_cast<PackedNodeLayout*>(cyc_r.data() + cyc_node_ofs));
            c_nv.set_gen_type(1, Type::Object);
            c_nv.set_child_offset(0, cyc_node_ofs);

            uint8_t st[telos_shim::kIterStackBytes]{};
            const auto step_cyc = telos_shim::iter_init(cyc_r.data(), cyc_r.size(), 0, st);
            EXPECT_TRUE(step_cyc.ok);
            EXPECT_EQ(step_cyc.status, -4);

            Buffer cyc_r_buf = Buffer::from_view(cyc_r.data(), cyc_r.size());
            try {
                (void)cyc_r_buf.begin(0);
                FAIL() << "Expected Iterator on cyclic child_ofs[1] to throw";
            } catch (const exception& e) {
                EXPECT_STREQ(e.what(), "Corrupt B-tree: max height exceeded");
            }
            const BufferView cyc_r_view(cyc_r.data(), cyc_r.size());
            EXPECT_EQ(cyc_r_view.begin(0), cyc_r_view.end(0));

            // OOB child_ofs[1] -> status -2
            std::vector<uint8_t> oob_r(base_1k.data(), base_1k.data() + base_sz);
            MutableNodeView oob_r_nv(reinterpret_cast<PackedNodeLayout*>(oob_r.data()));
            oob_r_nv.set_child_offset(0, 0u);
            oob_r_nv.set_child_offset(1, 4096u);
            const auto step_oob = telos_shim::iter_init(oob_r.data(), oob_r.size(), 0, st);
            EXPECT_TRUE(step_oob.ok);
            EXPECT_EQ(step_oob.status, -2);
            EXPECT_EQ(Buffer::from_view(oob_r.data(), oob_r.size()).begin(0),
                      Buffer::from_view(oob_r.data(), oob_r.size()).end(0));
            const BufferView oob_r_view(oob_r.data(), oob_r.size());
            EXPECT_EQ(oob_r_view.begin(0), oob_r_view.end(0));
        }

        //     Case 2: 2-node valid leftmost leaf child_ofs[0] + cyclic/OOB child_ofs[1]
        //             so begin(0) yields leftmost key, then ++it exercises iter_next -> child_ofs[1],
        //             AND to_json_string vs to_json_string_legacy match exact exception messages!
        {
            // Layout:
            //   [0..95]:     root Object (kc=1, key="mid", child_ofs[0]=96, child_ofs[1]=192 or 4096)
            //   [96..191]:   valid left leaf Object (kc=1, key="left")
            //   [192..287]:  cyclic node (child_ofs[0]=192)
            //   [288..]:     encoded KV entries for "left" and "mid"
            std::vector<uint8_t> tree(3 * config::node_size + 64, 0);
            const size_t kv_left = 3 * config::node_size;
            tree[kv_left] = static_cast<uint8_t>(5u << 2u); // klen_with_null = 5 ("left\0")
            std::memcpy(tree.data() + kv_left + 1, "left\0", 5);
            tree[kv_left + 6] = static_cast<uint8_t>(Type::Int64);
            const int64_t v1 = 1;
            std::memcpy(tree.data() + kv_left + 7, &v1, sizeof(v1));

            const size_t kv_mid = kv_left + 16;
            tree[kv_mid] = static_cast<uint8_t>(4u << 2u); // klen_with_null = 4 ("mid\0")
            std::memcpy(tree.data() + kv_mid + 1, "mid\0", 4);
            tree[kv_mid + 5] = static_cast<uint8_t>(Type::Int64);
            const int64_t v2 = 2;
            std::memcpy(tree.data() + kv_mid + 6, &v2, sizeof(v2));

            MutableNodeView root_nv(reinterpret_cast<PackedNodeLayout*>(tree.data()));
            root_nv.set_gen_type(1, Type::Object);
            root_nv.set_size_kc(0, 1);
            root_nv.set_hash(0, utils::djb2_hash("mid"));
            root_nv.set_kv_offset(0, static_cast<uint32_t>(kv_mid));
            root_nv.set_child_offset(0, static_cast<uint32_t>(config::node_size));
            root_nv.set_child_offset(1, static_cast<uint32_t>(2 * config::node_size));

            MutableNodeView left_nv(reinterpret_cast<PackedNodeLayout*>(tree.data() + config::node_size));
            left_nv.set_gen_type(1, Type::Object);
            left_nv.set_size_kc(0, 1);
            left_nv.set_hash(0, utils::djb2_hash("left"));
            left_nv.set_kv_offset(0, static_cast<uint32_t>(kv_left));

            MutableNodeView right_cyc(reinterpret_cast<PackedNodeLayout*>(tree.data() + 2 * config::node_size));
            right_cyc.set_gen_type(1, Type::Object);
            right_cyc.set_child_offset(0, static_cast<uint32_t>(2 * config::node_size));

            // Cyclic right child: begin() succeeds ("left"), ++it throws max height exceeded, ViewIterator reaches end
            Buffer cyc2 = Buffer::from_view(tree.data(), tree.size());
            auto it = cyc2.begin(0);
            ASSERT_NE(it, cyc2.end(0));
            EXPECT_EQ(it.key(), "left");
            try {
                ++it;
                FAIL() << "Expected ++it on cyclic child_ofs[1] to throw";
            } catch (const exception& e) {
                EXPECT_STREQ(e.what(), "Corrupt B-tree: max height exceeded");
            }
            const BufferView cyc2_v(tree.data(), tree.size());
            auto vit = cyc2_v.begin(0);
            ASSERT_NE(vit, cyc2_v.end(0));
            EXPECT_EQ(vit.key(), "left");
            ++vit;
            EXPECT_EQ(vit, cyc2_v.end(0));
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(cyc2, 0); },
                [&] { return legacy::to_json_string_legacy(tree.data(), tree.size(), 0); },
                "json cyclic child_ofs[1]");

            // OOB right child: ++it and ++vit cleanly reach end, JSON throws "Corrupt B-tree node offset"
            std::vector<uint8_t> tree_oob = tree;
            MutableNodeView(reinterpret_cast<PackedNodeLayout*>(tree_oob.data()))
                .set_child_offset(1, 4096u);
            Buffer oob2 = Buffer::from_view(tree_oob.data(), tree_oob.size());
            auto oit = oob2.begin(0);
            ASSERT_NE(oit, oob2.end(0));
            EXPECT_EQ(oit.key(), "left");
            ++oit;
            EXPECT_EQ(oit, oob2.end(0));
            const BufferView oob2_v(tree_oob.data(), tree_oob.size());
            auto ovit = oob2_v.begin(0);
            ASSERT_NE(ovit, oob2_v.end(0));
            ++ovit;
            EXPECT_EQ(ovit, oob2_v.end(0));
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(oob2, 0); },
                [&] { return legacy::to_json_string_legacy(tree_oob.data(), tree_oob.size(), 0); },
                "json OOB child_ofs[1]");
        }

        // (f) Status -5 ("Corrupt value offset"): Array kv_ofs[0] >= bound & Object val_ofs == bound
        {
            uint8_t st[telos_shim::kIterStackBytes]{};

            // Array with kv_ofs[0] == bound
            Buffer arr_src;
            arr_src.init_array();
            arr_src.arr_append_i64(0, 42);
            std::vector<uint8_t> bad_arr_vo(arr_src.data(), arr_src.data() + arr_src.size());
            reinterpret_cast<PackedNodeLayout*>(bad_arr_vo.data())->kv_ofs[0] =
                static_cast<uint32_t>(bad_arr_vo.size());
            const auto st_arr = telos_shim::iter_init(bad_arr_vo.data(), bad_arr_vo.size(), 0, st);
            EXPECT_TRUE(st_arr.ok);
            EXPECT_EQ(st_arr.status, -5);
            Buffer bad_arr_buf = Buffer::from_view(bad_arr_vo.data(), bad_arr_vo.size());
            EXPECT_EQ(bad_arr_buf.begin(0), bad_arr_buf.end(0));
            const BufferView bad_arr_view(bad_arr_vo.data(), bad_arr_vo.size());
            EXPECT_EQ(bad_arr_view.begin(0), bad_arr_view.end(0));
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(bad_arr_buf, 0); },
                [&] { return legacy::to_json_string_legacy(bad_arr_vo.data(), bad_arr_vo.size(), 0); },
                "json status -5 array val_ofs == bound");

            // Object whose key ends right at bound (so val_ofs == bound)
            Buffer obj_src;
            obj_src.init_object();
            obj_src.set_i64(0, "ab", 99);
            const auto* p_obj = reinterpret_cast<const PackedNodeLayout*>(obj_src.data());
            const size_t obj_val_ofs = p_obj->kv_ofs[0] + 1 + 3; // 1B tag + "ab\0"
            std::vector<uint8_t> bad_obj_vo(obj_src.data(), obj_src.data() + obj_val_ofs);
            const auto st_obj = telos_shim::iter_init(bad_obj_vo.data(), bad_obj_vo.size(), 0, st);
            EXPECT_TRUE(st_obj.ok);
            EXPECT_EQ(st_obj.status, -5);
            Buffer bad_obj_buf = Buffer::from_view(bad_obj_vo.data(), bad_obj_vo.size());
            EXPECT_EQ(bad_obj_buf.begin(0), bad_obj_buf.end(0));
            const BufferView bad_obj_view(bad_obj_vo.data(), bad_obj_vo.size());
            EXPECT_EQ(bad_obj_view.begin(0), bad_obj_view.end(0));
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(bad_obj_buf, 0); },
                [&] { return legacy::to_json_string_legacy(bad_obj_vo.data(), bad_obj_vo.size(), 0); },
                "json status -5 object val_ofs == bound");
        }

        // (g) Wave 4 shim defensive guards (iter_init, iter_next, iter_pack_frame, iter_unpack_frame)
        {
            std::vector<uint8_t> valid_buf(config::node_size, 0);
            uint8_t stack_buf[telos_shim::kIterStackBytes]{};
            const size_t over_max = telos_shim::kMaxSliceLen + 1u;

            // iter_init guards
            auto r1 = telos_shim::iter_init(nullptr, 96, 0, stack_buf);
            EXPECT_FALSE(r1.ok);
            EXPECT_EQ(r1.err, -1);

            auto r2 = telos_shim::iter_init(valid_buf.data(), valid_buf.size(), 0, nullptr);
            EXPECT_FALSE(r2.ok);
            EXPECT_EQ(r2.err, -1);

            auto r3 = telos_shim::iter_init(valid_buf.data(), valid_buf.size(), 0, stack_buf,
                                            telos_shim::kIterStackBytes - 1u);
            EXPECT_FALSE(r3.ok);
            EXPECT_EQ(r3.err, -1);

            auto r4 = telos_shim::iter_init(valid_buf.data(), over_max, 0, stack_buf);
            EXPECT_FALSE(r4.ok);
            EXPECT_EQ(r4.err, -1);

            auto r5 = telos_shim::iter_init(valid_buf.data(), valid_buf.size(), over_max, stack_buf);
            EXPECT_FALSE(r5.ok);
            EXPECT_EQ(r5.err, -1);

            // iter_next guards (including out-of-range cur_depth -2 and 10)
            auto n1 = telos_shim::iter_next(nullptr, 96, false, 0, stack_buf);
            EXPECT_FALSE(n1.ok);
            EXPECT_EQ(n1.err, -1);

            auto n2 = telos_shim::iter_next(valid_buf.data(), valid_buf.size(), false, 0, nullptr);
            EXPECT_FALSE(n2.ok);
            EXPECT_EQ(n2.err, -1);

            auto n3 = telos_shim::iter_next(valid_buf.data(), valid_buf.size(), false, 0, stack_buf,
                                            telos_shim::kIterStackBytes - 1u);
            EXPECT_FALSE(n3.ok);
            EXPECT_EQ(n3.err, -1);

            auto n4 = telos_shim::iter_next(valid_buf.data(), over_max, false, 0, stack_buf);
            EXPECT_FALSE(n4.ok);
            EXPECT_EQ(n4.err, -1);

            auto n5 = telos_shim::iter_next(valid_buf.data(), valid_buf.size(), false, -2, stack_buf);
            EXPECT_FALSE(n5.ok);
            EXPECT_EQ(n5.err, -1);

            auto n6 = telos_shim::iter_next(valid_buf.data(), valid_buf.size(), false, 10, stack_buf);
            EXPECT_FALSE(n6.ok);
            EXPECT_EQ(n6.err, -1);

            // iter_pack_frame / iter_unpack_frame defensive guards
            telos_shim::iter_pack_frame(nullptr, 0, 123, 4);
            telos_shim::iter_pack_frame(stack_buf, -1, 123, 4);
            telos_shim::iter_pack_frame(stack_buf, 10, 123, 4);
            size_t out_ofs = 999;
            int out_kidx = 999;
            telos_shim::iter_unpack_frame(nullptr, 0, out_ofs, out_kidx);
            EXPECT_EQ(out_ofs, 0u);
            EXPECT_EQ(out_kidx, 0);
            out_ofs = 999;
            out_kidx = 999;
            telos_shim::iter_unpack_frame(stack_buf, -1, out_ofs, out_kidx);
            EXPECT_EQ(out_ofs, 0u);
            EXPECT_EQ(out_kidx, 0);
            out_ofs = 999;
            out_kidx = 999;
            telos_shim::iter_unpack_frame(stack_buf, 10, out_ofs, out_kidx);
            EXPECT_EQ(out_ofs, 0u);
            EXPECT_EQ(out_kidx, 0);
        }
    }
}

TEST(TelosDifferentialOracle, Wave4BitcastReadF64AndJsonRoundTripParity) {
    // 1. Direct lite3_telos_read_f64 (bitcast) & Buffer/BufferView get_f64 / arr_get_f64 bit-exact parity
    {
        const std::array<uint64_t, 8> bit_patterns = {
            0x0000000000000000ULL, // +0.0
            0x8000000000000000ULL, // -0.0
            std::bit_cast<uint64_t>(3.141592653589793),
            std::bit_cast<uint64_t>(std::numeric_limits<double>::infinity()),
            std::bit_cast<uint64_t>(-std::numeric_limits<double>::infinity()),
            std::bit_cast<uint64_t>(std::numeric_limits<double>::quiet_NaN()),
            0x7FF8000012345678ULL, // custom positive payload NaN
            0xFFF80000CAFEBABEULL, // custom negative payload NaN
        };

        Buffer tb(4096);
        legacy::BufferLegacy lb(4096);
        tb.init_object();
        lb.init_object();
        const size_t t_arr = tb.set_arr(0, "f_arr");
        const size_t l_arr = lb.set_arr(0, "f_arr");
        ASSERT_EQ(t_arr, l_arr);

        for (size_t i = 0; i < bit_patterns.size(); ++i) {
            const double val = std::bit_cast<double>(bit_patterns[i]);
            const std::string k = "f_" + std::to_string(i);
            tb.set_f64(0, k, val);
            lb.set_f64(0, k, val);
            tb.arr_append_f64(t_arr, val);
            lb.arr_append_f64(l_arr, val);
        }

        const BufferView tv(tb.data(), tb.size());
        const legacy::BufferViewLegacy lv(lb.data(), lb.size());

        for (size_t i = 0; i < bit_patterns.size(); ++i) {
            const double expected = std::bit_cast<double>(bit_patterns[i]);
            const std::string k = "f_" + std::to_string(i);
            const HashedKey hk(k);

            // Direct C ABI call to lite3_telos_read_f64 (bitcast)
            const auto hit = telos_shim::find_key(tb.data(), tb.size(), 0, hk.key, hk.hash);
            ASSERT_TRUE(hit.ok);
            const auto c_res = ::lite3_telos_read_f64(
                telos_shim::make_slice(tb.data(), tb.size()),
                static_cast<int64_t>(hit.val_ofs));
            ASSERT_EQ(c_res.tag, 0);
            EXPECT_EQ(std::memcmp(&c_res.payload.ok, &expected, sizeof(double)), 0)
                << "direct lite3_telos_read_f64 idx=" << i;

            // telos_shim::read_f64
            const auto s_val = telos_shim::read_f64(tb.data(), tb.size(), hit.val_ofs);
            ASSERT_TRUE(s_val.has_value());
            EXPECT_EQ(std::memcmp(&(*s_val), &expected, sizeof(double)), 0) << "shim idx=" << i;

            // Buffer::get_f64, BufferView::get_f64, Buffer::arr_get_f64, BufferView::arr_get_f64
            const double b_val = tb.get_f64(0, hk);
            const double v_val = tv.get_f64(0, hk);
            const double l_val = lv.get_f64(0, hk);
            EXPECT_EQ(std::memcmp(&b_val, &expected, sizeof(double)), 0) << "Buffer::get_f64 idx=" << i;
            EXPECT_EQ(std::memcmp(&v_val, &expected, sizeof(double)), 0) << "BufferView::get_f64 idx=" << i;
            EXPECT_EQ(std::memcmp(&l_val, &expected, sizeof(double)), 0) << "Legacy::get_f64 idx=" << i;

            const double ba_val = tb.arr_get_f64(t_arr, static_cast<uint32_t>(i));
            const double va_val = tv.arr_get_f64(t_arr, static_cast<uint32_t>(i));
            const double la_val = lv.arr_get_f64(l_arr, static_cast<uint32_t>(i));
            EXPECT_EQ(std::memcmp(&ba_val, &expected, sizeof(double)), 0) << "Buffer::arr_get_f64 idx=" << i;
            EXPECT_EQ(std::memcmp(&va_val, &expected, sizeof(double)), 0) << "BufferView::arr_get_f64 idx=" << i;
            EXPECT_EQ(std::memcmp(&la_val, &expected, sizeof(double)), 0) << "Legacy::arr_get_f64 idx=" << i;
        }
    }

    // 2. Complex JSON serialization & round-trip parity (Telos Buffer vs legacy::BufferLegacy)
    {
        Buffer tb(16384);
        legacy::BufferLegacy lb(16384);
        tb.init_object();
        lb.init_object();

        const std::array<std::byte, 6> raw_bytes = {
            std::byte{0x00}, std::byte{0x0A}, std::byte{0x5F},
            std::byte{0xAB}, std::byte{0xCD}, std::byte{0xFF},
        };

        tb.set_null(0, "null_v");
        lb.set_null(0, "null_v");
        tb.set_bool(0, "bool_t", true);
        lb.set_bool(0, "bool_t", true);
        tb.set_bool(0, "bool_f", false);
        lb.set_bool(0, "bool_f", false);
        tb.set_i64(0, "i_min", std::numeric_limits<int64_t>::min());
        lb.set_i64(0, "i_min", std::numeric_limits<int64_t>::min());
        tb.set_i64(0, "i_max", std::numeric_limits<int64_t>::max());
        lb.set_i64(0, "i_max", std::numeric_limits<int64_t>::max());
        tb.set_f64(0, "f_pi", 3.141592653589793);
        lb.set_f64(0, "f_pi", 3.141592653589793);
        tb.set_f64(0, "f_nzero", -0.0);
        lb.set_f64(0, "f_nzero", -0.0);
        tb.set_str(0, "s_utf8", "hello \"world\" \n caf\xC3\xA9");
        lb.set_str(0, "s_utf8", "hello \"world\" \n caf\xC3\xA9");
        tb.set_bytes(0, "bin", raw_bytes);
        lb.set_bytes(0, "bin", raw_bytes);
        tb.set_bytes(0, "bin_empty", {});
        lb.set_bytes(0, "bin_empty", {});

        // Multi-level splits + tombstones inside root object
        for (int i = 0; i < 60; ++i) {
            const std::string k = "bulk_" + std::to_string(i);
            tb.set_i64(0, k, i * 100);
            lb.set_i64(0, k, i * 100);
        }
        for (int i = 0; i < 60; i += 3) {
            const std::string k = "bulk_" + std::to_string(i);
            ASSERT_TRUE(tb.erase(0, k));
            ASSERT_TRUE(lb.erase(0, k));
        }

        // Deep nested objects & split arrays
        const size_t t_nested_o = tb.set_obj(0, "nested");
        const size_t l_nested_o = lb.set_obj(0, "nested");
        ASSERT_EQ(t_nested_o, l_nested_o);
        tb.set_str(t_nested_o, "inner", "ok");
        lb.set_str(l_nested_o, "inner", "ok");
        const size_t t_nested_a = tb.set_arr(t_nested_o, "list");
        const size_t l_nested_a = lb.set_arr(l_nested_o, "list");
        ASSERT_EQ(t_nested_a, l_nested_a);
        for (int i = 0; i < 40; ++i) {
            if (i % 4 == 0) {
                tb.arr_append_i64(t_nested_a, -i);
                lb.arr_append_i64(l_nested_a, -i);
            } else if (i % 4 == 1) {
                tb.arr_append_str(t_nested_a, "item_" + std::to_string(i));
                lb.arr_append_str(l_nested_a, "item_" + std::to_string(i));
            } else if (i % 4 == 2) {
                tb.arr_append_bytes(t_nested_a, raw_bytes);
                lb.arr_append_bytes(l_nested_a, raw_bytes);
            } else {
                const size_t t_e = tb.arr_append_obj(t_nested_a);
                const size_t l_e = lb.arr_append_obj(l_nested_a);
                ASSERT_EQ(t_e, l_e);
                tb.set_bool(t_e, "flag", (i % 8) == 3);
                lb.set_bool(l_e, "flag", (i % 8) == 3);
                tb.set_null(t_e, "nil");
                lb.set_null(l_e, "nil");
            }
        }

        const std::string json_telos = lite3_json::to_json_string(tb, 0);
        const std::string json_legacy = legacy::to_json_string_legacy(lb.data(), lb.size(), 0);
        EXPECT_EQ(json_telos, json_legacy);

        // Round-trip from_json_string -> to_json_string matches legacy serializer identically
        const Buffer rt = lite3_json::from_json_string(json_telos);
        EXPECT_EQ(lite3_json::to_json_string(rt, 0),
                  legacy::to_json_string_legacy(rt.data(), rt.size(), 0));
        EXPECT_EQ(rt.get_str(0, "bin"), "000a5fabcdff");
        EXPECT_EQ(rt.get_i64(0, "i_min"), std::numeric_limits<int64_t>::min());
        EXPECT_EQ(rt.get_i64(0, "i_max"), std::numeric_limits<int64_t>::max());
        EXPECT_EQ(rt.get_type(0, "bulk_0"), Type::Invalid); // tombstone omitted from JSON
        EXPECT_EQ(rt.get_i64(0, "bulk_1"), 100);
    }

    // 3. JSON corrupt B-tree exact exception-message parity (Telos vs legacy)
    {
        // (a) Corrupt cyclic B-tree -> "Corrupt B-tree: max height exceeded"
        std::vector<uint8_t> cyclic(2 * config::node_size, 0);
        MutableNodeView n0(reinterpret_cast<PackedNodeLayout*>(cyclic.data()));
        n0.set_gen_type(1, Type::Object);
        n0.set_child_offset(0, static_cast<uint32_t>(config::node_size));
        MutableNodeView n1(reinterpret_cast<PackedNodeLayout*>(cyclic.data() + config::node_size));
        n1.set_gen_type(1, Type::Object);
        n1.set_child_offset(0, static_cast<uint32_t>(config::node_size));
        Buffer cyc_buf = Buffer::from_view(cyclic.data(), cyclic.size());
        expect_exception_parity(
            [&] { return lite3_json::to_json_string(cyc_buf, 0); },
            [&] { return legacy::to_json_string_legacy(cyclic.data(), cyclic.size(), 0); },
            "json cyclic B-tree");

        // (b) Corrupt key tag -> "Corrupted key tag in buffer"
        Buffer bad_src;
        bad_src.init_object();
        bad_src.set_i64(0, "k", 1);
        std::vector<uint8_t> bad_tag(bad_src.data(), bad_src.data() + bad_src.size());
        reinterpret_cast<PackedNodeLayout*>(bad_tag.data())->kv_ofs[0] =
            static_cast<uint32_t>(bad_tag.size() + 32u);
        Buffer bad_tag_buf = Buffer::from_view(bad_tag.data(), bad_tag.size());
        expect_exception_parity(
            [&] { return lite3_json::to_json_string(bad_tag_buf, 0); },
            [&] { return legacy::to_json_string_legacy(bad_tag.data(), bad_tag.size(), 0); },
            "json corrupt key tag");

        // (c) Corrupt OOB child node -> "Corrupt B-tree node offset"
        std::vector<uint8_t> oob_child(config::node_size, 0);
        MutableNodeView oob_n(reinterpret_cast<PackedNodeLayout*>(oob_child.data()));
        oob_n.set_gen_type(1, Type::Object);
        oob_n.set_child_offset(0, 4096u);
        Buffer oob_buf = Buffer::from_view(oob_child.data(), oob_child.size());
        expect_exception_parity(
            [&] { return lite3_json::to_json_string(oob_buf, 0); },
            [&] { return legacy::to_json_string_legacy(oob_child.data(), oob_child.size(), 0); },
            "json corrupt OOB child node");
    }

    // 4. Unified Buffer & to_json_string truncated-decoder parity + try_get_bytes_mut + root-Array/embedded-NUL JSON
    {
        const std::array<std::byte, 4> b4 = {
            std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};

        auto make_trunc_obj = [](auto setter, size_t trim) {
            Buffer b(512);
            b.init_object();
            setter(b);
            return std::vector<uint8_t>(b.data(), b.data() + b.size() - trim);
        };

        // (a) to_json_string vs to_json_string_legacy on truncated Bool / Int64 / Float64 / String / Bytes
        {
            auto raw_b = make_trunc_obj([](Buffer& x) { x.set_bool(0, "k", true); }, 1);
            Buffer tb_b = Buffer::from_view(raw_b.data(), raw_b.size());
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(tb_b, 0); },
                [&] { return legacy::to_json_string_legacy(raw_b.data(), raw_b.size(), 0); },
                "json truncated bool");

            auto raw_i = make_trunc_obj([](Buffer& x) { x.set_i64(0, "k", 123456); }, 1);
            Buffer tb_i = Buffer::from_view(raw_i.data(), raw_i.size());
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(tb_i, 0); },
                [&] { return legacy::to_json_string_legacy(raw_i.data(), raw_i.size(), 0); },
                "json truncated i64");

            auto raw_f = make_trunc_obj([](Buffer& x) { x.set_f64(0, "k", 1.25); }, 1);
            Buffer tb_f = Buffer::from_view(raw_f.data(), raw_f.size());
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(tb_f, 0); },
                [&] { return legacy::to_json_string_legacy(raw_f.data(), raw_f.size(), 0); },
                "json truncated f64");

            auto raw_s = make_trunc_obj([](Buffer& x) { x.set_str(0, "k", "abcdef"); }, 3);
            Buffer tb_s = Buffer::from_view(raw_s.data(), raw_s.size());
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(tb_s, 0); },
                [&] { return legacy::to_json_string_legacy(raw_s.data(), raw_s.size(), 0); },
                "json truncated string");

            auto raw_bin = make_trunc_obj([&](Buffer& x) { x.set_bytes(0, "k", b4); }, 1);
            Buffer tb_bin = Buffer::from_view(raw_bin.data(), raw_bin.size());
            expect_exception_parity(
                [&] { return lite3_json::to_json_string(tb_bin, 0); },
                [&] { return legacy::to_json_string_legacy(raw_bin.data(), raw_bin.size(), 0); },
                "json truncated bytes");

            // (b) Unified Buffer::get_str / get_bytes / arr_get_str / arr_get_bytes truncated parity
            const legacy::BufferViewLegacy lv_s(raw_s.data(), raw_s.size());
            expect_exception_parity(
                [&] { return tb_s.get_str(0, "k"); },
                [&] { return lv_s.get_str(0, "k"); },
                "Buffer::get_str truncated");

            const legacy::BufferViewLegacy lv_bin(raw_bin.data(), raw_bin.size());
            expect_exception_parity(
                [&] { return tb_bin.get_bytes(0, "k"); },
                [&] { return lv_bin.get_bytes(0, "k"); },
                "Buffer::get_bytes truncated");

            Buffer arr_s_src;
            arr_s_src.init_array();
            arr_s_src.arr_append_str(0, "abcdef");
            std::vector<uint8_t> raw_as(arr_s_src.data(), arr_s_src.data() + arr_s_src.size() - 3);
            Buffer tb_as = Buffer::from_view(raw_as.data(), raw_as.size());
            const legacy::BufferViewLegacy lv_as(raw_as.data(), raw_as.size());
            expect_exception_parity(
                [&] { return tb_as.arr_get_str(0, 0); },
                [&] { return lv_as.arr_get_str(0, 0); },
                "Buffer::arr_get_str truncated");

            Buffer arr_b_src;
            arr_b_src.init_array();
            arr_b_src.arr_append_bytes(0, b4);
            std::vector<uint8_t> raw_ab(arr_b_src.data(), arr_b_src.data() + arr_b_src.size() - 1);
            Buffer tb_ab = Buffer::from_view(raw_ab.data(), raw_ab.size());
            const legacy::BufferViewLegacy lv_ab(raw_ab.data(), raw_ab.size());
            expect_exception_parity(
                [&] { return tb_ab.arr_get_bytes(0, 0); },
                [&] { return lv_ab.arr_get_bytes(0, 0); },
                "Buffer::arr_get_bytes truncated");

            // (c) Unified Buffer::try_get_bytes_mut on empty, truncated, missing, and from_view
            EXPECT_TRUE(tb_bin.try_get_bytes_mut(0, "k").empty());
            EXPECT_TRUE(tb_bin.is_view()); // truncated bytes must NOT materialize view

            Buffer b_mut_src;
            b_mut_src.init_object();
            b_mut_src.set_bytes(0, "empty_b", {});
            b_mut_src.set_bytes(0, "live_b", b4);
            Buffer b_mut_view = Buffer::from_view(b_mut_src.data(), b_mut_src.size());
            EXPECT_TRUE(b_mut_view.is_view());
            EXPECT_TRUE(b_mut_view.try_get_bytes_mut(0, "missing").empty());
            EXPECT_TRUE(b_mut_view.is_view());
            auto sp_empty = b_mut_view.try_get_bytes_mut(0, "empty_b");
            EXPECT_TRUE(sp_empty.empty());
            EXPECT_FALSE(b_mut_view.is_view()); // empty bytes hit materializes cleanly

            Buffer b_mut_view2 = Buffer::from_view(b_mut_src.data(), b_mut_src.size());
            auto sp_live = b_mut_view2.try_get_bytes_mut(0, "live_b");
            ASSERT_EQ(sp_live.size(), 4u);
            EXPECT_FALSE(b_mut_view2.is_view());
            sp_live[0] = std::byte{0xEE};
            EXPECT_EQ(b_mut_view2.get_bytes(0, "live_b")[0], std::byte{0xEE});
            EXPECT_EQ(b_mut_src.get_bytes(0, "live_b")[0], std::byte{0x11}); // source untouched
        }

        // (d) Split root Array + embedded-NUL string JSON parity (Telos vs legacy)
        {
            Buffer t_rarr(16384);
            legacy::BufferLegacy l_rarr(16384);
            t_rarr.init_array();
            l_rarr.init_array();
            const std::string nul_payload("ab\0cd\0ef", 8);
            for (int i = 0; i < 60; ++i) {
                if (i % 5 == 0) {
                    t_rarr.arr_append_i64(0, static_cast<int64_t>(i) * -17);
                    l_rarr.arr_append_i64(0, static_cast<int64_t>(i) * -17);
                } else if (i % 5 == 1) {
                    t_rarr.arr_append_str(0, nul_payload);
                    l_rarr.arr_append_str(0, nul_payload);
                } else if (i % 5 == 2) {
                    t_rarr.arr_append_bytes(0, b4);
                    l_rarr.arr_append_bytes(0, b4);
                } else if (i % 5 == 3) {
                    const size_t t_o = t_rarr.arr_append_obj(0);
                    const size_t l_o = l_rarr.arr_append_obj(0);
                    ASSERT_EQ(t_o, l_o);
                    t_rarr.set_str(t_o, "nul", nul_payload);
                    l_rarr.set_str(l_o, "nul", nul_payload);
                    t_rarr.set_f64(t_o, "f", static_cast<double>(i) * 0.5);
                    l_rarr.set_f64(l_o, "f", static_cast<double>(i) * 0.5);
                } else {
                    const size_t t_a = t_rarr.arr_append_arr(0);
                    const size_t l_a = l_rarr.arr_append_arr(0);
                    ASSERT_EQ(t_a, l_a);
                    t_rarr.arr_append_bool(t_a, (i % 2) == 0);
                    l_rarr.arr_append_bool(l_a, (i % 2) == 0);
                    t_rarr.arr_append_null(t_a);
                    l_rarr.arr_append_null(l_a);
                }
            }
            EXPECT_EQ(lite3_json::to_json_string(t_rarr, 0),
                      legacy::to_json_string_legacy(l_rarr.data(), l_rarr.size(), 0));
        }
    }
}

} // namespace
