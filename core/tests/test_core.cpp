// mef3io — standalone C++ unit tests (no Python). Covers the codec, crypto,
// header round-trips, and RED encode/decode independent of the golden fixtures.
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <vector>

#include "mef3io/byteio.hpp"
#include "mef3io/crc.hpp"
#include "mef3io/errors.hpp"
#include "mef3io/crypto.hpp"
#include "mef3io/headers.hpp"
#include "mef3io/c_api.h"
#include "mef3io/reader.hpp"
#include "mef3io/red.hpp"
#include "mef3io/session.hpp"
#include "mef3io/session_writer.hpp"
#include "mef3io/validate.hpp"
#include "mef3io/version.hpp"
#include "mef3io/writer.hpp"

using namespace mef3io;

static std::vector<ui1> bytes(const std::string& s) {
  return std::vector<ui1>(s.begin(), s.end());
}

TEST_CASE("CRC-32 Koopman known value") {
  auto b = bytes("hello world");
  // Cross-checked against the Python oracle (reimplementation.py).
  REQUIRE(crc::calculate(b) == 0x20c8c2c3u);
}

TEST_CASE("SHA-256 NIST 'abc'") {
  auto h = crypto::sha256(bytes("abc"));
  const std::array<ui1, 4> prefix = {0xba, 0x78, 0x16, 0xbf};
  REQUIRE(std::equal(prefix.begin(), prefix.end(), h.begin()));
}

TEST_CASE("AES-128 FIPS-197 vector round trip") {
  std::vector<ui1> key = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                          0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
  std::vector<ui1> pt = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                         0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  std::vector<ui1> ct = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                         0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
  REQUIRE(crypto::aes128_ecb_encrypt(pt, key) == ct);
  REQUIRE(crypto::aes128_ecb_decrypt(ct, key) == pt);
}

TEST_CASE("Two-level password derivation") {
  auto vf = crypto::make_validation_fields("pass1", "pass2");
  auto l2 = crypto::validate_password("pass2", vf.level1, vf.level2);
  REQUIRE(l2.access_level == fmt::LEVEL_2_ACCESS);
  REQUIRE(l2.level1_key.has_value());
  REQUIRE(l2.level2_key.has_value());
  auto l1 = crypto::validate_password("pass1", vf.level1, vf.level2);
  REQUIRE(l1.access_level == fmt::LEVEL_1_ACCESS);
  REQUIRE(l1.level1_key.has_value());
  REQUIRE_FALSE(l1.level2_key.has_value());
  auto bad = crypto::validate_password("nope", vf.level1, vf.level2);
  REQUIRE(bad.access_level == fmt::LEVEL_0_ACCESS);
}

TEST_CASE("write_string keeps fixed-width fields null-terminated and valid UTF-8") {
  std::vector<ui1> buf(16, 0xAA);

  SECTION("an over-long value is truncated to field_len - 1") {
    byteio::write_string(buf, 0, 8, std::string(20, 'x'));
    REQUIRE(byteio::read_string(buf, 0, 8) == "xxxxxxx");
    REQUIRE(buf[7] == 0);  // terminator, so meflib's C string reads stop here
    REQUIRE(buf[8] == 0xAA);  // the next field is untouched
  }

  SECTION("an exact-fit value still reserves the terminator") {
    byteio::write_string(buf, 0, 8, "abcdefgh");
    REQUIRE(byteio::read_string(buf, 0, 8) == "abcdefg");
    REQUIRE(buf[7] == 0);
  }

  SECTION("truncation cuts on a UTF-8 boundary, never mid-character") {
    // 6 ASCII + "µ" (2 bytes): the field holds 7 bytes of content, so the
    // multi-byte character must be dropped whole rather than half-written.
    byteio::write_string(buf, 0, 8, "abcdef\xc2\xb5");
    REQUIRE(byteio::read_string(buf, 0, 8) == "abcdef");
    byteio::write_string(buf, 0, 8, "\xc2\xb5\xc2\xb5\xc2\xb5\xc2\xb5");
    REQUIRE(byteio::read_string(buf, 0, 8) == "\xc2\xb5\xc2\xb5\xc2\xb5");
  }

  SECTION("a value that fits is stored verbatim") {
    byteio::write_string(buf, 0, 8, "\xc2\xb5V");
    REQUIRE(byteio::read_string(buf, 0, 8) == "\xc2\xb5V");
  }

  SECTION("write_fixed_code fills the field without a terminator") {
    // Record type codes ("EDFA", "Note") are exactly field-width by design.
    byteio::write_fixed_code(buf, 0, 4, "EDFA");
    REQUIRE(std::memcmp(buf.data(), "EDFA", 4) == 0);
  }

  SECTION("write_fixed_code rejects any width but the exact one") {
    // Padding or trimming here would emit a valid-looking header carrying a
    // code the caller never wrote, so both directions must throw.
    REQUIRE_THROWS_AS(byteio::write_fixed_code(buf, 0, 4, "Notes"), FormatError);
    REQUIRE_THROWS_AS(byteio::write_fixed_code(buf, 0, 4, "Not"), FormatError);
    REQUIRE_THROWS_AS(byteio::write_fixed_code(buf, 0, 4, ""), FormatError);
  }
}

TEST_CASE("Universal header serialize/parse round trip") {
  fmt::UniversalHeader uh;
  uh.file_type_string = "tmet";
  uh.start_time = -1577836800000000LL;
  uh.number_of_entries = 1;
  uh.channel_name = "ch1";
  std::vector<ui1> buf(fmt::UNIVERSAL_HEADER_BYTES);
  uh.serialize(buf);
  auto p = fmt::UniversalHeader::parse(buf);
  REQUIRE(p.file_type_string == "tmet");
  REQUIRE(p.start_time == -1577836800000000LL);
  REQUIRE(p.number_of_entries == 1);
  REQUIRE(p.channel_name == "ch1");
}

TEST_CASE("RED encode -> decode reproduces samples") {
  std::mt19937 rng(42);
  std::uniform_int_distribution<si4> dist(-1000, 1000);
  for (int n : {1, 5, 100, 2560}) {
    std::vector<si4> data(n);
    si4 acc = 0;
    for (auto& x : data) {
      acc += dist(rng) % 50;  // smooth-ish
      x = acc;
    }
    si4 mn = 0, mx = 0;
    auto block = red::encode_block(data, 12345, false, mn, mx);
    auto dec = red::decode_block(block);
    REQUIRE(dec.samples == data);
    REQUIRE(mn == *std::min_element(data.begin(), data.end()));
    REQUIRE(mx == *std::max_element(data.begin(), data.end()));
  }
}

TEST_CASE("RED handles int32 extremes") {
  std::vector<si4> data = {std::numeric_limits<si4>::min() + 1, 0,
                           std::numeric_limits<si4>::max() - 1, -5, 5};
  si4 mn = 0, mx = 0;
  auto block = red::encode_block(data, 1, true, mn, mx);
  auto dec = red::decode_block(block);
  REQUIRE(dec.samples == data);
  REQUIRE(dec.discontinuity);
}

// Blocks whose last symbol used to depend on the bytes after the payload.
namespace {
const std::vector<std::vector<si4>> UNSAFE_ENDINGS = {
    // last sample decoded as -4563
    {-137, -155, -2888, -2934, -5328, -5361, -4512, -4530, -4568},
    // last sample decoded as 269549072
    {-4698, -2419, -2420, -2444, -2468, -415, -435, -459, -1520},
    // "RED keysample truncated"
    {-1711, -1666, -1636, -1571, -1599, -1584, -1570, -1603, -1593, -1559, -1611, -1010,
     -1053, -987,  -948,  -891,  -889,  811,   781,   739,   787,   794,   751,   -204,
     -210,  -230,  -217,  -190,  -243,  -281,  -345,  -416,  -477,  -460,  -443,  -477,
     -394,  -357,  -374,  -339,  -369,  -286,  -317,  -290,  -346,  -362,  -279}};

std::vector<ui1> encode_without_padding(const std::vector<si4>& data) {
  si4 mn = 0, mx = 0;
  auto block = red::encode_block(data, 0, false, mn, mx);
  while (block.back() == 0x7e) block.pop_back();
  return block;
}

std::vector<si4> decode_with_tail(std::vector<ui1> block, std::size_t n, ui1 value) {
  block.insert(block.end(), n, value);
  byteio::write<ui4>(block, 36, static_cast<ui4>(block.size()));  // block_bytes
  return red::decode_block(block, {}, /*validate_crc=*/false).samples;
}
}  // namespace

TEST_CASE("RED encode: bytes after the payload cannot change the last symbol") {
  // 0xff is the worst case, and unlike padding the decoder does not remove it.
  for (const auto& data : UNSAFE_ENDINGS)
    REQUIRE(decode_with_tail(encode_without_padding(data), 3, 0xff) == data);
}

TEST_CASE("RED decode: padding after a single closing 0x00 is not read as data") {
  for (const auto& data : UNSAFE_ENDINGS) {
    auto block = encode_without_padding(data);
    while (block.back() == 0) block.pop_back();
    block.push_back(0);
    REQUIRE(decode_with_tail(block, 7, 0x7e) == data);
  }
}

// #80: meflib encrypts ONE AES block — bytes 0..15 of the 256-byte RED
// statistics table (AES_cipher works on a single 4x4 state, meflib.c:292;
// called from RED_encode meflib.c:7027 and RED_decode meflib.c:6676). mef3io
// used to cipher all 256 bytes, which is self-consistent and so survived every
// round trip while being unreadable by meflib/pymef and corrupting their blocks.
TEST_CASE("RED statistics encryption touches only bytes 0..15 (meflib rule)") {
  const std::array<ui1, 16> key = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                   0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};

  SECTION("helpers: first AES block ciphered, the other 240 bytes untouched") {
    std::array<ui1, 256> plain{};
    for (int i = 0; i < 256; ++i) plain[i] = static_cast<ui1>(i * 7 + 3);
    auto enc = plain;
    red::encrypt_statistics(enc, key);
    auto expected_first =
        crypto::aes128_ecb_encrypt(std::span<const ui1>(plain.data(), 16), key);
    REQUIRE(std::equal(expected_first.begin(), expected_first.end(), enc.begin()));
    REQUIRE(std::equal(plain.begin() + 16, plain.end(), enc.begin() + 16));
    REQUIRE_FALSE(std::equal(plain.begin(), plain.begin() + 16, enc.begin()));

    auto dec = enc;
    red::decrypt_statistics(dec, key);
    REQUIRE(dec == plain);
    // Decrypt alone also leaves 16..255 as they were (a plaintext tail must
    // never be "decrypted").
    auto dec_only = plain;
    red::decrypt_statistics(dec_only, key);
    REQUIRE(std::equal(plain.begin() + 16, plain.end(), dec_only.begin() + 16));
  }

  SECTION("encode_block: an encrypted block differs from the plain one only in "
          "CRC, flags and statistics bytes 0..15") {
    auto vf = crypto::make_validation_fields("pass1", "pass2");
    auto keys = crypto::validate_password("pass2", vf.level1, vf.level2);
    REQUIRE(keys.access_level == fmt::LEVEL_2_ACCESS);

    std::mt19937 rng(80);
    std::uniform_int_distribution<si4> dist(-400, 400);
    std::vector<si4> data(3000);
    si4 acc = 0;
    for (auto& x : data) x = (acc += dist(rng) % 40);

    si4 mn = 0, mx = 0;
    const auto plain = red::encode_block(data, -1234567, true, mn, mx);
    constexpr std::size_t STATS = 48;  // statistics table offset in the header
    for (int level : {fmt::LEVEL_1_ENCRYPTION, fmt::LEVEL_2_ENCRYPTION}) {
      CAPTURE(level);
      auto enc = red::encode_block(data, -1234567, true, mn, mx, level, keys);
      REQUIRE(enc.size() == plain.size());
      for (std::size_t i = 0; i < enc.size(); ++i) {
        const bool may_differ = i < 4 /* CRC */ || i == 4 /* flags */ ||
                                (i >= STATS && i < STATS + 16);
        if (!may_differ) {
          CAPTURE(i);
          REQUIRE(enc[i] == plain[i]);
        }
      }
      // Bytes 48..63 really are AES(key, plaintext first block).
      const auto& k = level == fmt::LEVEL_1_ENCRYPTION ? *keys.level1_key : *keys.level2_key;
      auto first =
          crypto::aes128_ecb_encrypt(std::span<const ui1>(plain.data() + STATS, 16), k);
      REQUIRE(std::equal(first.begin(), first.end(), enc.begin() + STATS));
      const ui1 mask = level == fmt::LEVEL_1_ENCRYPTION
                           ? fmt::RedBlockHeader::LEVEL_1_ENCRYPTION_MASK
                           : fmt::RedBlockHeader::LEVEL_2_ENCRYPTION_MASK;
      REQUIRE(enc[4] == (plain[4] | mask));
      // CRC is over the ciphertext (meflib.c:7045): decode validates it.
      auto dec = red::decode_block(enc, keys);
      REQUIRE(dec.samples == data);
      REQUIRE(dec.discontinuity);
      // No key, no decode.
      REQUIRE_THROWS_AS(red::decode_block(enc), PasswordError);
    }
  }

  SECTION("decode: a block encrypted the meflib way (16 bytes, by hand) decodes") {
    auto vf = crypto::make_validation_fields("pass1", "pass2");
    auto keys = crypto::validate_password("pass2", vf.level1, vf.level2);
    std::vector<si4> data(500);
    for (std::size_t i = 0; i < data.size(); ++i)
      data[i] = static_cast<si4>(1000 * std::sin(0.01 * static_cast<double>(i)));
    si4 mn = 0, mx = 0;
    auto block = red::encode_block(data, 42, false, mn, mx);
    // Encrypt bytes 48..63 directly with the generic AES primitive, set the L2
    // flag and re-seal the CRC — no mef3io RED helper involved.
    auto first = crypto::aes128_ecb_encrypt(std::span<const ui1>(block.data() + 48, 16),
                                            *keys.level2_key);
    std::copy(first.begin(), first.end(), block.begin() + 48);
    block[4] |= fmt::RedBlockHeader::LEVEL_2_ENCRYPTION_MASK;
    byteio::write<ui4>(block, 0, crc::calculate(std::span<const ui1>(block).subspan(4)));
    REQUIRE(red::decode_block(block, keys).samples == data);
  }
}

TEST_CASE("In-segment append extends the last segment") {
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_append_test.mefd";
  fsys::remove_all(dir);

  const si8 start = 1577836800000000;
  const sf8 fs = 250.0;
  std::vector<si4> a(1000), b(1000);
  for (int i = 0; i < 1000; ++i) {
    a[i] = i;
    b[i] = 2 * i;
  }
  {
    SessionWriter w(dir.string(), true);
    auto s1 = w.write_int32("ch1", a, 1.0, start, fs);
    REQUIRE(s1.segment == 0);
    const si8 t2 = start + static_cast<si8>(std::llround(1000 / fs * 1e6));
    auto s2 = w.write_int32("ch1", b, 1.0, t2, fs);
    REQUIRE(s2.segment == 0);  // appended, not a new segment
  }
  int n_seg_dirs = 0;
  for (const auto& e : fsys::directory_iterator(dir / "ch1.timd"))
    if (e.is_directory()) ++n_seg_dirs;
  REQUIRE(n_seg_dirs == 1);

  Session ses(dir.string());
  REQUIRE(ses.channel_info("ch1").number_of_samples == 2000);
  auto runs = ses.read_runs("ch1");
  si8 total = 0;
  for (const auto& r : runs) total += static_cast<si8>(r.samples.size());
  REQUIRE(total == 2000);
  REQUIRE(runs.front().samples.front() == 0);
  REQUIRE(runs.back().samples.back() == 2 * 999);

  auto map = ses.segment_map("ch1");
  REQUIRE(map.size() == 1);
  REQUIRE(map[0].segment_number == 0);
  REQUIRE(map[0].start_sample == 0);
  REQUIRE(map[0].number_of_samples == 2000);
  REQUIRE(map[0].number_of_blocks == 2);
  fsys::remove_all(dir);
}

TEST_CASE("Section-2 sizing declarations match the blocks on disk") {
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_sizing_test.mefd";
  fsys::remove_all(dir);

  const si8 start = 1577836800000000;
  const sf8 fs = 250.0;
  std::vector<si4> a(3000);
  std::mt19937 rng(7);
  std::uniform_int_distribution<si4> dist(-30000, 30000);
  for (auto& v : a) v = dist(rng);
  {
    SessionWriter w(dir.string(), true);
    w.write_int32("ch1", a, 1.0, start, fs);
    // A gap, so the segment holds two contiguous runs rather than one.
    const si8 t2 = start + static_cast<si8>(std::llround(3000 / fs * 1e6)) + 5000000;
    w.write_int32("ch1", a, 1.0, t2, fs);
  }

  const auto seg = dir / "ch1.timd" / "ch1-000000.segd";
  auto read_file = [](const fsys::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    REQUIRE(f);
    std::vector<ui1> buf(static_cast<std::size_t>(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return buf;
  };

  auto md = load_time_series_metadata(read_file(seg / "ch1-000000.tmet"), "");
  const auto& s2 = md.section2;

  // Recompute every declared maximum from the index and the RED block headers.
  auto tidx = read_file(seg / "ch1-000000.tidx");
  auto tdat = read_file(seg / "ch1-000000.tdat");
  const std::size_t n_blocks =
      (tidx.size() - fmt::UNIVERSAL_HEADER_BYTES) / fmt::TIME_SERIES_INDEX_BYTES;
  REQUIRE(n_blocks > 1);

  ui4 max_difference_bytes = 0, max_block_samples = 0;
  si8 max_block_bytes = 0;
  si8 run_blocks = 0, run_bytes = 0, run_samples = 0;
  si8 max_run_blocks = 0, max_run_bytes = 0, max_run_samples = 0;
  for (std::size_t i = 0; i < n_blocks; ++i) {
    auto e = fmt::TimeSeriesIndex::parse(std::span<const ui1>(tidx).subspan(
        fmt::UNIVERSAL_HEADER_BYTES + i * fmt::TIME_SERIES_INDEX_BYTES,
        fmt::TIME_SERIES_INDEX_BYTES));
    auto bh = fmt::RedBlockHeader::parse(std::span<const ui1>(tdat).subspan(
        static_cast<std::size_t>(e.file_offset), fmt::RED_BLOCK_HEADER_BYTES));

    max_difference_bytes = std::max(max_difference_bytes, bh.difference_bytes);
    max_block_samples = std::max(max_block_samples, e.number_of_samples);
    max_block_bytes = std::max<si8>(max_block_bytes, e.block_bytes);

    if (e.red_block_flags & fmt::RedBlockHeader::DISCONTINUITY_MASK)
      run_blocks = run_bytes = run_samples = 0;
    ++run_blocks;
    run_bytes += e.block_bytes;
    run_samples += e.number_of_samples;
    max_run_blocks = std::max(max_run_blocks, run_blocks);
    max_run_bytes = std::max(max_run_bytes, run_bytes);
    max_run_samples = std::max(max_run_samples, run_samples);
  }

  REQUIRE(s2.maximum_difference_bytes == max_difference_bytes);
  REQUIRE(s2.maximum_block_samples == max_block_samples);
  REQUIRE(s2.maximum_block_bytes == max_block_bytes);
  REQUIRE(s2.maximum_contiguous_blocks == max_run_blocks);
  REQUIRE(s2.maximum_contiguous_block_bytes == max_run_bytes);
  REQUIRE(s2.maximum_contiguous_samples == max_run_samples);

  // 0 is not the NO_ENTRY sentinel for any of these, so a reader cannot tell an
  // unset field from a real measurement: none of them may be left at 0.
  REQUIRE(s2.maximum_difference_bytes > 0);
  REQUIRE(s2.maximum_difference_bytes != fmt::UI4_NO_ENTRY);
  REQUIRE(s2.maximum_contiguous_block_bytes > 0);
  // The gap splits the segment, so a contiguous run is shorter than the whole.
  REQUIRE(s2.maximum_contiguous_samples < s2.number_of_samples);
  // meflib sizes its difference buffer at 5 bytes/sample worst case.
  REQUIRE(s2.maximum_difference_bytes <= 5 * s2.maximum_block_samples);

  fsys::remove_all(dir);
}

TEST_CASE("Validator reports declaration defects and repairs only what is selected") {
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_validate_test.mefd";
  fsys::remove_all(dir);

  const si8 start = 1577836800000000;
  const sf8 fs = 250.0;
  std::vector<si4> a(3000);
  std::mt19937 rng(11);
  std::uniform_int_distribution<si4> dist(-30000, 30000);
  for (auto& v : a) v = dist(rng);
  {
    SessionWriter w(dir.string(), true);
    w.write_int32("ch1", a, 1.0, start, fs);
  }

  // A session mef3io just wrote must satisfy every check.
  REQUIRE(validate_session(dir.string()).ok());
  REQUIRE(validate_session(dir.string()).findings.empty());

  const auto tmet = dir / "ch1.timd" / "ch1-000000.segd" / "ch1-000000.tmet";
  auto patch_s2_ui4 = [&](int section_offset, ui4 value) {
    std::vector<ui1> raw(fmt::METADATA_FILE_BYTES);
    {
      std::ifstream in(tmet, std::ios::binary);
      REQUIRE(in);
      in.read(reinterpret_cast<char*>(raw.data()), fmt::METADATA_FILE_BYTES);
    }
    byteio::write<ui4>(raw, fmt::METADATA_SECTION_2_OFFSET + section_offset, value);
    byteio::write<ui4>(raw, 4,
                       crc::calculate(std::span<const ui1>(raw).subspan(
                           fmt::UNIVERSAL_HEADER_BYTES,
                           fmt::METADATA_FILE_BYTES - fmt::UNIVERSAL_HEADER_BYTES)));
    byteio::write<ui4>(raw, 0,
                       crc::calculate(std::span<const ui1>(raw).subspan(
                           4, fmt::UNIVERSAL_HEADER_BYTES - 4)));
    std::ofstream out(tmet, std::ios::binary | std::ios::trunc);
    REQUIRE(out);
    out.write(reinterpret_cast<const char*>(raw.data()), fmt::METADATA_FILE_BYTES);
  };

  // Simulate a writer that never set the difference-buffer size (mef3io
  // <= 1.1.2) and also left the block interval at 0 (legacy pymef).
  patch_s2_ui4(6388, 0);  // maximum_difference_bytes
  patch_s2_ui4(6392, 0);  // block_interval (low half of an si8; 0 either way)

  auto report = validate_session(dir.string());
  REQUIRE_FALSE(report.ok());
  bool saw_difference_bytes = false;
  for (const auto& f : report.findings)
    if (f.check_id == "sizing.difference-bytes") {
      saw_difference_bytes = true;
      REQUIRE(f.severity == Severity::Error);
      REQUIRE(f.repairable);
      REQUIRE_FALSE(f.repaired);
    }
  REQUIRE(saw_difference_bytes);

  // Repairs are never implicit.
  REQUIRE_THROWS_AS(repair_session(dir.string(), RepairSelection{}), std::invalid_argument);
  RepairSelection not_repairable;
  not_repairable.check_ids = {"crc.metadata"};
  REQUIRE_THROWS_AS(repair_session(dir.string(), not_repairable), std::invalid_argument);

  // Repairing one check leaves the other finding outstanding.
  RepairSelection one;
  one.check_ids = {"sizing.difference-bytes"};
  one.backup = false;
  auto repaired = repair_session(dir.string(), one);
  REQUIRE(repaired.segments_repaired == 1);

  auto after = validate_session(dir.string());
  for (const auto& f : after.findings) REQUIRE(f.check_id != "sizing.difference-bytes");
  bool interval_still_open = false;
  for (const auto& f : after.findings)
    if (f.check_id == "times.block-interval") interval_still_open = true;
  REQUIRE(interval_still_open);

  // Opting in to the rest clears the session, and it still decodes.
  RepairSelection rest;
  rest.check_ids = after.repairable_check_ids();
  rest.backup = false;
  REQUIRE_FALSE(rest.check_ids.empty());
  repair_session(dir.string(), rest);
  REQUIRE(validate_session(dir.string()).ok());

  Session ses(dir.string());
  auto runs = ses.read_runs("ch1");
  si8 total = 0;
  for (const auto& r : runs) total += static_cast<si8>(r.samples.size());
  REQUIRE(total == 3000);
  REQUIRE(runs.front().samples.front() == a.front());

  fsys::remove_all(dir);
}

TEST_CASE("C ABI round trip (write, read, records, segments)") {
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_capi_test.mefd";
  fsys::remove_all(dir);
  const std::string path = dir.string();
  const si8 start = 1577836800000000;
  const sf8 fs = 250.0;

  std::vector<double> data(1000);
  for (int i = 0; i < 1000; ++i) data[i] = std::sin(i / 20.0);
  data[100] = std::nan("");  // one-sample gap

  // --- write ---
  mef3io_writer* w = nullptr;
  REQUIRE(mef3io_writer_open(path.c_str(), 1, "", "", &w) == MEF3IO_OK);
  {
    int t = -1;
    REQUIRE(mef3io_writer_threads(w, &t) == MEF3IO_OK);
    REQUIRE(t == 0);  // automatic
    REQUIRE(mef3io_writer_set_threads(w, 2) == MEF3IO_OK);
    REQUIRE(mef3io_writer_threads(w, &t) == MEF3IO_OK);
    REQUIRE(t == 2);
    REQUIRE(mef3io_writer_threads(nullptr, &t) == MEF3IO_ERR_ARGUMENT);
  }
  mef3io_write_summary sum{};
  REQUIRE(mef3io_writer_write_float(w, "ch1", data.data(), 1000, start, fs, 3, 0, &sum) ==
          MEF3IO_OK);
  REQUIRE(sum.samples_written == 999);
  REQUIRE(sum.segment == 0);
  mef3io_records* recs = mef3io_records_create();
  REQUIRE(mef3io_records_add(recs, "Note", start + 1000, "hello", -1) == MEF3IO_OK);
  REQUIRE(mef3io_writer_write_records(w, "ch1", recs) == MEF3IO_OK);
  mef3io_records_free(recs);
  mef3io_writer_close(w);

  // --- read back ---
  mef3io_reader* r = nullptr;
  REQUIRE(mef3io_reader_open(path.c_str(), "", 1, &r) == MEF3IO_OK);
  {
    int t = -1;
    REQUIRE(mef3io_reader_threads(r, &t) == MEF3IO_OK);
    REQUIRE(t == 1);
    REQUIRE(mef3io_reader_set_threads(r, 0) == MEF3IO_OK);
    REQUIRE(mef3io_reader_threads(r, &t) == MEF3IO_OK);
    REQUIRE(t == 0);
    REQUIRE(mef3io_reader_set_threads(nullptr, 1) == MEF3IO_ERR_ARGUMENT);
  }
  int32_t nch = 0;
  REQUIRE(mef3io_reader_n_channels(r, &nch) == MEF3IO_OK);
  REQUIRE(nch == 1);
  char name[64];
  REQUIRE(mef3io_reader_channel_name(r, 0, name, sizeof name) == MEF3IO_OK);
  REQUIRE(std::string(name) == "ch1");

  mef3io_channel_info info{};
  REQUIRE(mef3io_reader_info(r, "ch1", &info) == MEF3IO_OK);
  REQUIRE(info.sampling_frequency == fs);
  REQUIRE(info.number_of_samples == 999);
  REQUIRE(info.start_time == start);
  REQUIRE(info.section3_available == 1);

  {
    mef3io_provenance pv{};
    REQUIRE(mef3io_reader_segment_provenance(r, "ch1", 0, &pv) == MEF3IO_OK);
    REQUIRE(pv.present == 1);
    REQUIRE(pv.layout_version == 1);
    REQUIRE(std::string(pv.created_by) == mef3io_version());
    REQUIRE(std::string(pv.last_modified_by) == mef3io_version());
    REQUIRE(std::string(mef3io_operation_name(pv.last_operation)) == "create");
    REQUIRE(pv.operations_mask == 0x2u);
    REQUIRE(pv.modification_count == 0u);
    REQUIRE(mef3io_operation_name(200) == nullptr);
  }

  int64_t n = 0;
  REQUIRE(mef3io_reader_read_size(r, "ch1", MEF3IO_TIME_UNSET, MEF3IO_TIME_UNSET, &n) ==
          MEF3IO_OK);
  REQUIRE(n == 1000);
  std::vector<double> got(static_cast<size_t>(n));
  int64_t n_read = 0;
  REQUIRE(mef3io_reader_read(r, "ch1", MEF3IO_TIME_UNSET, MEF3IO_TIME_UNSET, got.data(), n,
                             &n_read) == MEF3IO_OK);
  REQUIRE(n_read == 1000);
  REQUIRE(std::isnan(got[100]));
  REQUIRE(got[0] == 0.0);
  REQUIRE(std::abs(got[500] - std::round(std::sin(500 / 20.0) * 1000) / 1000) < 1e-9);

  int32_t nseg = 0;
  REQUIRE(mef3io_reader_n_segments(r, "ch1", &nseg) == MEF3IO_OK);
  REQUIRE(nseg == 1);
  mef3io_segment_info seg{};
  REQUIRE(mef3io_reader_segment(r, "ch1", 0, &seg) == MEF3IO_OK);
  REQUIRE(seg.number_of_samples == 999);

  int32_t nrec = 0;
  REQUIRE(mef3io_reader_n_records(r, "ch1", &nrec) == MEF3IO_OK);
  REQUIRE(nrec == 1);
  mef3io_record_info rec{};
  REQUIRE(mef3io_reader_record(r, "ch1", 0, &rec) == MEF3IO_OK);
  REQUIRE(std::string(rec.type) == "Note");
  REQUIRE(std::string(rec.text) == "hello");
  REQUIRE(rec.duration == -1);

  // errors surface as codes + message
  REQUIRE(mef3io_reader_info(r, "nope", &info) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(std::string(mef3io_last_error()).find("nope") != std::string::npos);
  mef3io_reader_close(r);

  REQUIRE(std::string(mef3io_version()).find('.') != std::string::npos);
  fsys::remove_all(dir);
}

TEST_CASE("Corrupt inputs fail with exceptions, never crashes") {
  namespace fsys = std::filesystem;

  SECTION("RED header counter sanity") {
    std::vector<ui1> block(fmt::RED_BLOCK_HEADER_BYTES, 0);
    fmt::RedBlockHeader bh;
    bh.block_bytes = fmt::RED_BLOCK_HEADER_BYTES;
    bh.number_of_samples = 1000;
    bh.difference_bytes = 0;  // impossible: samples need difference symbols
    bh.serialize(block);
    REQUIRE_THROWS_AS(red::decode_block(block, {}, false), FormatError);

    bh.number_of_samples = 10;
    bh.difference_bytes = 0xFFFFFFFFu;  // would drive a 4-billion-symbol loop
    bh.serialize(block);
    REQUIRE_THROWS_AS(red::decode_block(block, {}, false), FormatError);
  }

  SECTION("truncated .tidx (short network read)") {
    const auto dir = fsys::temp_directory_path() / "mef3io_trunc_test.mefd";
    fsys::remove_all(dir);
    {
      SessionWriter w(dir.string(), true);
      std::vector<si4> a(1000);
      for (int i = 0; i < 1000; ++i) a[i] = i;
      w.write_int32("ch1", a, 1.0, 1577836800000000, 250.0);
    }
    const auto tidx = dir / "ch1.timd" / "ch1-000000.segd" / "ch1-000000.tidx";
    fsys::resize_file(tidx, 500);  // smaller than the universal header

    Session s(dir.string());  // open is lazy on indices and must still work
    REQUIRE_THROWS_AS(s.read_runs("ch1"), FormatError);
    REQUIRE_THROWS_AS(s.collect_blocks("ch1"), FormatError);
    REQUIRE_THROWS_AS(s.read_index("ch1"), FormatError);
    fsys::remove_all(dir);
  }
}

TEST_CASE("tmet tolerates trailing padding but not corruption inside the record") {
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_tmet_pad_test.mefd";
  fsys::remove_all(dir);
  {
    SessionWriter w(dir.string(), true);
    std::vector<si4> a(1000);
    for (int i = 0; i < 1000; ++i) a[i] = i;
    w.write_int32("ch1", a, 1.0, 1577836800000000, 250.0);
  }
  const auto tmet = dir / "ch1.timd" / "ch1-000000.segd" / "ch1-000000.tmet";
  REQUIRE(fsys::file_size(tmet) == static_cast<std::uintmax_t>(fmt::METADATA_FILE_BYTES));

  SECTION("trailing bytes past the fixed-length record are not part of the body CRC") {
    {
      std::ofstream f(tmet, std::ios::binary | std::ios::app);
      std::vector<char> pad(4096, 0);
      f.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    }
    Session s(dir.string());
    REQUIRE(s.channel_info("ch1").number_of_samples == 1000);
    REQUIRE(s.channel_info("ch1").sampling_frequency == 250.0);
  }

  SECTION("corruption within the record still fails, padding or not") {
    {
      std::fstream f(tmet, std::ios::binary | std::ios::in | std::ios::out);
      f.seekp(fmt::METADATA_SECTION_2_OFFSET + 8);
      const char junk[4] = {'\xde', '\xad', '\xbe', '\xef'};
      f.write(junk, 4);
    }
    {
      std::ofstream f(tmet, std::ios::binary | std::ios::app);
      std::vector<char> pad(512, 0);
      f.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    }
    REQUIRE_THROWS_AS(Session(dir.string()), CrcError);
  }
  fsys::remove_all(dir);
}

TEST_CASE("Decoding is thread-count invariant when blocks overlap the sample grid") {
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_overlap_test.mefd";
  fsys::remove_all(dir);

  const si8 start = 1577836800000000;
  const sf8 fs = 250.0;
  std::mt19937 rng(7);
  std::vector<si4> a(60000);
  for (std::size_t i = 0; i < a.size(); ++i) a[i] = static_cast<si4>(rng() % 20000) - 10000;
  {
    SessionWriter w(dir.string(), true);
    w.write_int32("ch1", a, 1.0, start, fs);
  }

  // Foreign writers store per-block timestamps carrying acquisition jitter, so
  // blocks can claim overlapping output samples. Emulate that by moving each
  // stored block start off the grid (times are stored NEGATED on disk).
  const auto tidx = dir / "ch1.timd" / "ch1-000000.segd" / "ch1-000000.tidx";
  std::vector<ui1> idx;
  {
    std::ifstream f(tidx, std::ios::binary);
    idx.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  const std::size_t n_entries =
      (idx.size() - fmt::UNIVERSAL_HEADER_BYTES) / fmt::TIME_SERIES_INDEX_BYTES;
  REQUIRE(n_entries > 4);
  const int shifts[] = {-9, 4, -13, 7, -2, 11};  // samples
  for (std::size_t i = 1; i < n_entries; ++i) {
    const std::size_t off =
        fmt::UNIVERSAL_HEADER_BYTES + i * fmt::TIME_SERIES_INDEX_BYTES + 8;
    std::span<ui1> field(idx.data() + off, 8);
    const si8 stored = byteio::read<si8>(std::span<const ui1>(idx).subspan(off, 8), 0);
    const si8 shift_us =
        static_cast<si8>(std::llround(shifts[i % 6] * 1e6 / fs));
    byteio::write<si8>(field, 0, stored - shift_us);
  }
  {
    std::ofstream f(tidx, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(idx.data()), static_cast<std::streamsize>(idx.size()));
  }

  // Overlapping blocks are resolved by "last block wins", the result a serial
  // scatter produces; every thread count must reproduce it byte for byte.
  Reader r(dir.string(), "", 1);
  const RawData base = r.read_raw("ch1");
  for (int threads : {2, 3, 4, 8, 16, 0}) {
    r.set_threads(threads);
    for (int rep = 0; rep < 3; ++rep) {
      const RawData got = r.read_raw("ch1");
      REQUIRE(got.samples == base.samples);
      REQUIRE(got.valid == base.valid);
    }
  }
  fsys::remove_all(dir);
}

TEST_CASE("Report::ok is false when nothing was examined") {
  // The C++ Report::ok has its own copy of this rule, and only the C ABI and
  // the MATLAB binding consume it — the Python layer recomputes `ok` itself,
  // so no Python test can reach this one. Deleting the guard here left both
  // suites green while a filter that matched nothing reported a clean session.
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_report_ok_test.mefd";
  fsys::remove_all(dir);

  const si8 start = 1577836800000000;
  std::vector<si4> a(2000);
  std::mt19937 rng(3);
  std::uniform_int_distribution<si4> dist(-1000, 1000);
  for (auto& v : a) v = dist(rng);
  {
    SessionWriter w(dir.string(), true);
    w.write_int32("ch1", a, 1.0, start, 250.0);
  }

  // The session itself is clean...
  REQUIRE(validate_session(dir.string()).ok());

  // ...but a channel filter that matches nothing examined no bytes at all, and
  // "no findings" from "no work" must never read as a pass.
  ValidateOptions opts;
  opts.channels = {"no-such-channel"};
  const auto report = validate_session(dir.string(), opts);
  REQUIRE(report.segments_checked == 0);
  REQUIRE(report.findings.empty());
  REQUIRE_FALSE(report.ok());

  fsys::remove_all(dir);
}

TEST_CASE("C ABI exposes append and recovery for the MATLAB binding") {
  // The MATLAB binding goes through the flat C ABI, so parity with Python has
  // to be tested here — there is no MATLAB on CI. (2.0 removed the durability
  // knob, mef3io_writer_set_durable; an append flushes only the .tmet.)
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_c_api_durability.mefd";
  fsys::remove_all(dir);

  std::vector<si4> a(4000);
  std::mt19937 rng(21);
  std::uniform_int_distribution<si4> dist(-9000, 9000);
  for (auto& v : a) v = dist(rng);

  mef3io_writer* w = nullptr;
  REQUIRE(mef3io_writer_open(dir.string().c_str(), 1, "", "", &w) == 0);
  REQUIRE(mef3io_writer_write_int32(w, "ch1", a.data(), nullptr, static_cast<int64_t>(a.size()),
                                    0.5, 1577836800000000LL, 256.0, 0, nullptr) == 0);
  REQUIRE(mef3io_writer_flush(w) == 0);                 // everything so far on disk
  REQUIRE(mef3io_writer_set_wait_for_disk(w, 1) == 0);  // each write waits for its own
  REQUIRE(mef3io_writer_write_int32(w, "ch1", a.data(), nullptr, static_cast<int64_t>(a.size()),
                                    0.5, 1577836800000000LL + 15625000LL, 256.0, 0, nullptr) == 0);
  REQUIRE(mef3io_writer_flush(nullptr) != 0);
  mef3io_writer_close(w);

  // A healthy session needs no recovery, and a dry run writes nothing.
  char summary[4096] = {0};
  int64_t segments = -1;
  REQUIRE(mef3io_recover_session(dir.string().c_str(), 0, 1, "", summary, sizeof summary,
                                 &segments) == 0);
  REQUIRE(segments == 0);
  REQUIRE(std::string(summary).find("segment(s) examined") != std::string::npos);
  REQUIRE_FALSE(fsys::exists(dir.string() + ".recover-backup"));

  // ...and the session still validates.
  REQUIRE(validate_session(dir.string()).ok());

  // Recovery refuses a tar archive rather than writing into one.
  char tar_path[2048] = {0};
  REQUIRE(mef3io_archive_session(dir.string().c_str(), "", 1, tar_path, sizeof tar_path) == 0);
  const std::string tar = tar_path;
  REQUIRE(mef3io_recover_session(tar.c_str(), 1, 1, "", summary, sizeof summary, &segments) != 0);
  REQUIRE(std::string(mef3io_last_error()).find("tar") != std::string::npos);

  fsys::remove_all(dir);
  fsys::remove(tar);
}


TEST_CASE("every write path refuses an invalid rate, factor or block length first (#83)") {
  namespace fsys = std::filesystem;
  const double nan = std::nan(""), inf = HUGE_VAL;
  const auto dir = fsys::temp_directory_path() / "mef3io_bad_args.mefd";
  fsys::remove_all(dir);
  std::vector<si4> a(100, 3);
  const si8 start = 1577836800000000LL;

  // The rule itself.
  for (double fs : {0.0, -256.0, nan, inf, -inf})
    REQUIRE_THROWS_AS(check_signal_parameters(fs, 1.0), std::invalid_argument);
  for (double u : {0.0, nan, inf, -inf})
    REQUIRE_THROWS_AS(check_signal_parameters(256.0, u), std::invalid_argument);
  REQUIRE_NOTHROW(check_signal_parameters(256.0, -0.5));  // polarity inversion
  REQUIRE_NOTHROW(check_signal_parameters(1e-3, 1e-12));
  REQUIRE_NOTHROW(check_block_length(MAX_BLOCK_SAMPLES));
  REQUIRE_NOTHROW(check_block_length(0));                 // = derive from fs
  REQUIRE_THROWS_AS(check_block_length(MAX_BLOCK_SAMPLES + 1), std::invalid_argument);
  // The worst case of the largest block still fits the ui4 size fields.
  REQUIRE(5 * MAX_BLOCK_SAMPLES + 304 + 7 < static_cast<si8>(fmt::UI4_NO_ENTRY));

  {
    SessionWriter w(dir.string(), true);
    for (double fs : {0.0, -256.0, nan, inf, 1e-300, 1e12}) {
      REQUIRE_THROWS_AS(w.write_int32("ch1", a, 1.0, start, fs), std::invalid_argument);
      std::vector<sf8> f(100, 1.0);
      REQUIRE_THROWS_AS(w.write_float("ch1", f, start, fs), std::invalid_argument);
    }
    for (double u : {0.0, nan, inf})
      REQUIRE_THROWS_AS(w.write_int32("ch1", a, u, start, 256.0), std::invalid_argument);
    REQUIRE_THROWS_AS(w.set_block_length(MAX_BLOCK_SAMPLES + 1), std::invalid_argument);
    REQUIRE_FALSE(fsys::exists(dir / "ch1.timd"));  // nothing was created
    // A rate below 0.1 Hz derives a block of less than one sample: it must
    // still advance (it used to loop forever).
    REQUIRE(w.write_int32("slow", std::span<const si4>(a.data(), 3), 1.0, start, 0.01)
                .samples_written == 3);
    // An append with a bad argument is refused too, before the segment moves.
    REQUIRE(w.write_int32("ch2", a, 1.0, start, 256.0).samples_written == 100);
    const auto tdat = dir / "ch2.timd" / "ch2-000000.segd" / "ch2-000000.tdat";
    const auto before = fsys::file_size(tdat);
    REQUIRE_THROWS_AS(w.write_int32("ch2", a, 0.0, start + 1000000, 256.0),
                      std::invalid_argument);
    REQUIRE(fsys::file_size(tdat) == before);
  }

  // The C ABI reports it as an argument error.
  mef3io_writer* w = nullptr;
  REQUIRE(mef3io_writer_open(dir.string().c_str(), 1, "", "", &w) == 0);
  REQUIRE(mef3io_writer_write_int32(w, "ch1", a.data(), nullptr, 100, 1.0, start, 0.0, 0,
                                    nullptr) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(std::string(mef3io_last_error()).find("sampling frequency") != std::string::npos);
  REQUIRE(mef3io_writer_write_int32(w, "ch1", a.data(), nullptr, 100, nan, start, 256.0, 0,
                                    nullptr) == MEF3IO_ERR_ARGUMENT);
  std::vector<double> f(100, 1.0);
  REQUIRE(mef3io_writer_write_float(w, "ch1", f.data(), 100, start, nan, -1, 0, nullptr) ==
          MEF3IO_ERR_ARGUMENT);
  REQUIRE(mef3io_writer_set_block_length(w, MAX_BLOCK_SAMPLES + 1) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(mef3io_writer_write_int32(w, "keep", a.data(), nullptr, 100, 1.0, start, 256.0, 0,
                                    nullptr) == 0);
  mef3io_writer_close(w);
  REQUIRE_FALSE(fsys::exists(dir / "ch1.timd"));

  // The checks a caller runs BEFORE mef3io_writer_open, which with overwrite
  // removes the existing session (the MATLAB Writer does exactly this).
  REQUIRE(MEF3IO_MAX_BLOCK_SAMPLES == MAX_BLOCK_SAMPLES);
  REQUIRE(mef3io_check_block_length(MEF3IO_MAX_BLOCK_SAMPLES) == 0);
  REQUIRE(mef3io_check_block_length(0) == 0);
  REQUIRE(mef3io_check_block_length(MEF3IO_MAX_BLOCK_SAMPLES + 1) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(std::string(mef3io_last_error()).find("block length") != std::string::npos);
  REQUIRE(mef3io_check_signal_parameters(256.0, -0.5) == 0);
  REQUIRE(mef3io_check_signal_parameters(0.0, 1.0) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(mef3io_check_signal_parameters(256.0, 0.0) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(fsys::exists(dir / "keep.timd"));  // a refused check touched nothing
  fsys::remove_all(dir);
}

TEST_CASE("provenance region: frozen layout, bounds, saturation, foreign data",
          "[headers][provenance]") {
  using namespace mef3io;
  namespace pv = fmt::provenance;
  using Op = pv::Operation;

  SECTION("golden bytes: the layout is frozen") {
    fmt::UniversalHeader uh;
    pv::stamp_created(uh, "1.2.0");
    REQUIRE(pv::stamp_modified(uh, Op::Append, "1.3.0"));
    std::vector<ui1> buf(fmt::UNIVERSAL_HEADER_BYTES, 0);
    uh.serialize(buf);
    // Every byte of the region, written out literally. If this fails, the
    // on-disk format changed — which the spec forbids.
    const std::array<ui1, 64> expected = {
        'M', '3', 'I', 'O', 1, 2, 0, 0,                                         // 0..7
        '1', '.', '2', '.', '0', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 8..27
        '1', '.', '3', '.', '0', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 28..47
        0x06, 0, 0, 0,                                                          // 48: mask
        0x01, 0, 0, 0,                                                          // 52: count
        0, 0, 0, 0, 0, 0, 0, 0};                                                // 56: reserved
    REQUIRE(std::equal(expected.begin(), expected.end(), buf.begin() + 960));
    // and nothing before the region was touched by the stamp
    REQUIRE(std::all_of(buf.begin() + 900, buf.begin() + 960, [](ui1 b) { return b == 0; }));
  }

  SECTION("operation codes are append-only") {
    REQUIRE(static_cast<int>(Op::Unset) == 0);
    REQUIRE(static_cast<int>(Op::Create) == 1);
    REQUIRE(static_cast<int>(Op::Append) == 2);
    REQUIRE(static_cast<int>(Op::HeaderRepair) == 3);
    REQUIRE(static_cast<int>(Op::Recovery) == 4);
    REQUIRE(static_cast<int>(Op::MetadataUpdate) == 5);
    REQUIRE(std::string(pv::operation_name(1)) == "create");
    REQUIRE(std::string(pv::operation_name(2)) == "append");
    REQUIRE(std::string(pv::operation_name(3)) == "header-repair");
    REQUIRE(std::string(pv::operation_name(4)) == "recovery");
    REQUIRE(std::string(pv::operation_name(5)) == "metadata-update");
    REQUIRE(std::string(pv::operation_name(6)) == "anonymize");
    REQUIRE(static_cast<int>(Op::Rename) == 7);
    REQUIRE(std::string(pv::operation_name(7)) == "rename");
    REQUIRE(std::string(pv::operation_name(8)) == "transform");
    REQUIRE(static_cast<int>(Op::SegmentRepaired) == 9);
    REQUIRE(std::string(pv::operation_name(9)) == "segment-repaired");
    REQUIRE(static_cast<int>(Op::RecordsEdit) == 10);
    REQUIRE(std::string(pv::operation_name(10)) == "records-edit");
    REQUIRE(pv::operation_name(11) == nullptr);
    REQUIRE(pv::MAX_CODE == 10);
  }

  SECTION("the count saturates; it never wraps back to zero") {
    fmt::UniversalHeader uh;
    pv::stamp_created(uh);
    for (int i = 0; i < 10000; ++i) REQUIRE(pv::stamp_modified(uh, Op::Append));
    REQUIRE(pv::read(uh).modification_count == 10000u);
    // jump to the edge
    byteio::write<ui4>(std::span<ui1>(uh.discretionary_region), pv::COUNT_OFFSET,
                       pv::COUNT_MAX - 1);
    REQUIRE(pv::stamp_modified(uh, Op::Append));
    REQUIRE(pv::read(uh).modification_count == pv::COUNT_MAX);
    for (int i = 0; i < 3; ++i) REQUIRE(pv::stamp_modified(uh, Op::Append));
    REQUIRE(pv::read(uh).modification_count == pv::COUNT_MAX);
    // and the saturated count did not bleed into the neighbouring fields
    REQUIRE(pv::read(uh).operations_mask == 0x6u);
    REQUIRE(std::all_of(uh.discretionary_region.begin() + 56, uh.discretionary_region.end(),
                        [](ui1 b) { return b == 0; }));
  }

  SECTION("any version string stays inside its 20-byte field") {
    fmt::UniversalHeader uh;
    const std::string huge(500, 'x');
    pv::stamp_created(uh, huge);
    REQUIRE(pv::stamp_modified(uh, Op::Append, "1.2.0\xC3\xA9\x01weird"));
    auto p = pv::read(uh);
    REQUIRE(p.created_by == std::string(19, 'x'));  // 19 chars + NUL
    REQUIRE(p.last_modified_by == "1.2.0???weird");  // non-ASCII/control -> '?'
    const auto& r = uh.discretionary_region;
    REQUIRE(r[pv::CREATED_BY_OFFSET + 19] == 0);
    REQUIRE(r[pv::MODIFIED_BY_OFFSET + 19] == 0);
    REQUIRE(pv::read(uh).operations_mask == 0x6u);  // neighbours intact
  }

  SECTION("an unstamped (all-zero) file gains provenance but no created-by") {
    fmt::UniversalHeader uh;
    REQUIRE_FALSE(pv::read(uh).present);
    REQUIRE(pv::stamp_modified(uh, Op::HeaderRepair));
    auto p = pv::read(uh);
    REQUIRE(p.present);
    REQUIRE(p.created_by.empty());
    REQUIRE(p.last_modified_by == version());
    REQUIRE(p.ever(Op::HeaderRepair));
    REQUIRE_FALSE(p.ever(Op::Create));
    REQUIRE(p.modification_count == 1u);
  }

  SECTION("the mask remembers what a later operation would hide") {
    fmt::UniversalHeader uh;
    pv::stamp_created(uh);
    REQUIRE(pv::stamp_modified(uh, Op::HeaderRepair));
    REQUIRE(pv::stamp_modified(uh, Op::Append));
    auto p = pv::read(uh);
    REQUIRE(p.last_operation == static_cast<ui1>(Op::Append));
    REQUIRE(p.ever(Op::Create));
    REQUIRE(p.ever(Op::HeaderRepair));
    REQUIRE(p.ever(Op::Append));
    REQUIRE_FALSE(p.ever(Op::Recovery));
  }

  SECTION("another application's region is never written") {
    fmt::UniversalHeader uh;
    for (std::size_t i = 0; i < uh.discretionary_region.size(); ++i)
      uh.discretionary_region[i] = static_cast<ui1>(i + 1);
    const auto before = uh.discretionary_region;
    REQUIRE_FALSE(pv::read(uh).present);
    REQUIRE_FALSE(pv::stamp_modified(uh, Op::Append));
    REQUIRE(uh.discretionary_region == before);
  }

  SECTION("a newer layout's bytes survive an older writer") {
    fmt::UniversalHeader uh;
    pv::stamp_created(uh);
    auto& r = uh.discretionary_region;
    r[pv::LAYOUT_OFFSET] = 2;  // a future layout...
    r[6] = 0xAB; r[7] = 0xCD;  // ...that assigned the reserved bytes
    for (std::size_t i = 56; i < 64; ++i) r[i] = static_cast<ui1>(0xF0 + i - 56);
    const auto before = r;
    REQUIRE(pv::stamp_modified(uh, Op::Append));
    REQUIRE(r[pv::LAYOUT_OFFSET] == 2);  // not downgraded
    REQUIRE(r[6] == 0xAB);
    REQUIRE(r[7] == 0xCD);
    REQUIRE(std::equal(before.begin() + 56, before.end(), r.begin() + 56));
    REQUIRE(std::equal(before.begin() + pv::CREATED_BY_OFFSET,
                       before.begin() + pv::CREATED_BY_OFFSET + pv::VERSION_BYTES,
                       r.begin() + pv::CREATED_BY_OFFSET));
  }
}

TEST_CASE("per-segment conversion factors: reads, spans and the C ABI (#150)") {
  // Segments of one channel may store different factors (MEF keeps one per
  // segment); every read scales a sample by ITS segment's.
  namespace fsys = std::filesystem;
  const auto dir = fsys::temp_directory_path() / "mef3io_segment_factors.mefd";
  fsys::remove_all(dir);
  const int64_t start = 1577836800000000LL;
  const double fs = 256.0;
  const std::vector<double> factors = {0.01, 0.195, -0.5};
  std::vector<std::vector<si4>> counts(3, std::vector<si4>(512));
  std::mt19937 rng(150);
  std::uniform_int_distribution<si4> dist(-3000, 3000);
  for (auto& c : counts)
    for (auto& v : c) v = dist(rng);
  // 2 s each; a 2 s gap before the second; the third touches the second.
  const std::vector<int64_t> starts = {start, start + 4000000LL, start + 6000000LL};

  mef3io_writer* w = nullptr;
  REQUIRE(mef3io_writer_open(dir.string().c_str(), 1, "", "", &w) == 0);
  for (std::size_t k = 0; k < 3; ++k)
    REQUIRE(mef3io_writer_write_int32(w, "ch", counts[k].data(), nullptr, 512, factors[k],
                                      starts[k], fs, k > 0 ? 1 : 0, nullptr) == 0);
  mef3io_writer_close(w);

  {
    Reader r(dir.string());
    REQUIRE_FALSE(r.info("ch").units_conversion_factor.has_value());
    auto segs = r.segments("ch");
    REQUIRE(segs.size() == 3);
    for (std::size_t k = 0; k < 3; ++k) REQUIRE(segs[k].units_conversion_factor == factors[k]);

    auto x = r.read("ch");
    REQUIRE(x.size() == 2048);
    const std::vector<std::size_t> at = {0, 1024, 1536};
    for (std::size_t k = 0; k < 3; ++k)
      for (std::size_t i = 0; i < 512; ++i)
        REQUIRE(x[at[k] + i] == static_cast<double>(counts[k][i]) * factors[k]);
    REQUIRE(std::isnan(x[600]));

    auto raw = r.read_raw("ch");
    REQUIRE_FALSE(raw.units_conversion_factor.has_value());
    REQUIRE(raw.factor_spans.size() == 3);
    for (std::size_t k = 0; k < 3; ++k) {
      REQUIRE(raw.factor_spans[k].start_index == static_cast<si8>(at[k]));
      REQUIRE(raw.factor_spans[k].end_index == static_cast<si8>(at[k] + 512));
      REQUIRE(raw.factor_spans[k].units_conversion_factor == factors[k]);
    }
    auto one = r.read_raw("ch", start + 4000000LL, start + 5000000LL);
    REQUIRE(one.units_conversion_factor == std::optional<double>(0.195));
    REQUIRE(one.factor_spans.size() == 1);

    auto env = r.block_envelope("ch");
    for (std::size_t b = 0; b < env.minimum.size(); ++b) REQUIRE(env.minimum[b] <= env.maximum[b]);

    auto runs = r.session().read_runs("ch");
    REQUIRE(runs.size() == 3);
    for (std::size_t k = 0; k < 3; ++k) REQUIRE(runs[k].units_conversion_factor == factors[k]);
  }

  // The C ABI: NaN for the channel, each segment's own, spans with the raw read.
  mef3io_reader* r = nullptr;
  REQUIRE(mef3io_reader_open(dir.string().c_str(), "", 1, &r) == 0);
  mef3io_channel_info ci{};
  REQUIRE(mef3io_reader_info(r, "ch", &ci) == 0);
  REQUIRE(std::isnan(ci.units_conversion_factor));
  for (int32_t k = 0; k < 3; ++k) {
    double f = 0.0;
    REQUIRE(mef3io_reader_segment_units_conversion_factor(r, "ch", k, &f) == 0);
    REQUIRE(f == factors[static_cast<std::size_t>(k)]);
  }
  std::vector<int32_t> s(2048);
  std::vector<uint8_t> v(2048);
  int64_t n = 0, t0 = 0;
  std::array<mef3io_factor_span, 3> spans{};
  int32_t n_spans = 0;
  // Too small a span buffer: refused, with the size it needs.
  REQUIRE(mef3io_reader_read_raw_factors(r, "ch", INT64_MIN, INT64_MIN, s.data(), v.data(), 2048,
                                         &n, &t0, spans.data(), 2, &n_spans, nullptr, nullptr,
                                         nullptr) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(n_spans == 3);
  REQUIRE(mef3io_reader_read_raw_factors(r, "ch", INT64_MIN, INT64_MIN, s.data(), v.data(), 2048,
                                         &n, &t0, spans.data(), 3, &n_spans, nullptr, nullptr,
                                         nullptr) == 0);
  REQUIRE(n == 2048);
  REQUIRE(spans[1].start_index == 1024);
  REQUIRE(spans[1].end_index == 1536);
  REQUIRE(spans[2].units_conversion_factor == -0.5);
  std::vector<double> x(2048);
  REQUIRE(mef3io_reader_read(r, "ch", INT64_MIN, INT64_MIN, x.data(), 2048, &n) == 0);
  REQUIRE(x[1600] == static_cast<double>(counts[2][64]) * -0.5);
  // Every segment in one call: one segment map, not one per index.
  int32_t n_segs = 0;
  REQUIRE(mef3io_reader_segment_table(r, "ch", nullptr, nullptr, nullptr, 0, &n_segs) == 0);
  REQUIRE(n_segs == 3);
  std::array<mef3io_segment_info, 3> infos{};
  std::array<mef3io_provenance, 3> provs{};
  std::array<double, 3> table_factors{};
  REQUIRE(mef3io_reader_segment_table(r, "ch", infos.data(), provs.data(), table_factors.data(),
                                      2, &n_segs) == MEF3IO_ERR_ARGUMENT);
  REQUIRE(n_segs == 3);
  REQUIRE(mef3io_reader_segment_table(r, "ch", infos.data(), provs.data(), table_factors.data(),
                                      3, &n_segs) == 0);
  for (int32_t k = 0; k < 3; ++k) {
    mef3io_segment_info one{};
    REQUIRE(mef3io_reader_segment(r, "ch", k, &one) == 0);
    const auto& t = infos[static_cast<std::size_t>(k)];
    REQUIRE(one.segment_number == t.segment_number);
    REQUIRE(one.start_time == t.start_time);
    REQUIRE(one.end_time == t.end_time);
    REQUIRE(one.start_sample == t.start_sample);
    REQUIRE(one.number_of_samples == t.number_of_samples);
    REQUIRE(one.number_of_blocks == t.number_of_blocks);
    REQUIRE(std::string(one.path) == std::string(t.path));
    mef3io_provenance pv{};
    REQUIRE(mef3io_reader_segment_provenance(r, "ch", k, &pv) == 0);
    const auto& q = provs[static_cast<std::size_t>(k)];
    REQUIRE(pv.present == q.present);
    REQUIRE(pv.last_operation == q.last_operation);
    REQUIRE(pv.modification_count == q.modification_count);
    REQUIRE(std::string(pv.created_by) == std::string(q.created_by));
    REQUIRE(table_factors[static_cast<std::size_t>(k)] == factors[static_cast<std::size_t>(k)]);
  }
  double only_factors[3] = {0, 0, 0};
  REQUIRE(mef3io_reader_segment_table(r, "ch", nullptr, nullptr, only_factors, 3, &n_segs) == 0);
  REQUIRE(only_factors[2] == -0.5);
  mef3io_reader_close(r);
  fsys::remove_all(dir);
}
