// Tests the firmware's piecewise updates (esp32-camera-stream/ctek_upload.cpp): CRC-32 and SHA-256
// against published test values, and the upload's rules for pieces. Built with MSVC by
// tools/test-upload.ps1. Not part of the firmware.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ctek_upload.h"

static int failures = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::printf("  FAILED line %d: %s\n", __LINE__, #cond);           \
      failures++;                                                       \
    }                                                                   \
  } while (0)

static int live = 0;   // allocations not yet freed
static void *countedAlloc(size_t n) {
  live++;
  return std::malloc(n);
}
static void countedFree(void *p) {
  live--;
  std::free(p);
}
static void *failingAlloc(size_t) { return nullptr; }

static std::string sha(const std::string &s) {
  ctek::Sha256 h;
  h.update(reinterpret_cast<const uint8_t *>(s.data()), s.size());
  uint8_t d[32];
  h.finish(d);
  char hex[65];
  ctek::Sha256::hex(d, hex);
  return hex;
}

static std::string missing(const ctek::Upload &u, size_t n = 256) {
  std::vector<char> out(n);
  u.missing(out.data(), n);
  return out.data();
}

int main() {
  std::printf("CRC-32\n");
  const uint8_t *nine = reinterpret_cast<const uint8_t *>("123456789");
  CHECK(ctek::crc32(nine, 9) == 0xCBF43926u);
  CHECK(ctek::crc32(nine, 0) == 0);
  CHECK(ctek::crc32(nine + 4, 5, ctek::crc32(nine, 4)) == 0xCBF43926u);   // in two parts

  std::printf("SHA-256\n");
  CHECK(sha("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(sha("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  {
    const std::string million(1000000, 'a');
    CHECK(sha(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    ctek::Sha256 h;   // the same in uneven pieces
    for (size_t at = 0, step = 1; at < million.size(); at += step, step = step * 7 % 997 + 1)
      h.update(reinterpret_cast<const uint8_t *>(million.data()) + at, std::min(step, million.size() - at));
    uint8_t d[32];
    char hex[65];
    h.finish(d);
    ctek::Sha256::hex(d, hex);
    CHECK(std::string(hex) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    for (size_t len : {55, 56, 57, 63, 64, 65, 119, 120, 121}) {   // padding at block edges
      const std::string s(len, 'x');
      ctek::Sha256 a;
      a.update(reinterpret_cast<const uint8_t *>(s.data()), 1);
      a.update(reinterpret_cast<const uint8_t *>(s.data()) + 1, len - 1);
      a.finish(d);
      ctek::Sha256::hex(d, hex);
      CHECK(std::string(hex) == sha(s));
    }
  }

  std::printf("Upload\n");
  const size_t P = ctek::Upload::kPiece;
  std::vector<uint8_t> image(3 * P + 848);   // 4 pieces, the last of 848 bytes
  for (size_t i = 0; i < image.size(); i++) image[i] = (uint8_t)(i * 31 + i / 977);
  const std::string imageSha = sha(std::string(image.begin(), image.end()));
  auto at = [&](size_t i) { return image.data() + i * P; };
  auto crcOf = [&](size_t i, size_t len) { return ctek::crc32(at(i), len); };
  {
    ctek::Upload u(countedAlloc, countedFree);
    const char *why = nullptr;
    CHECK(!u.active());
    CHECK(u.piece(0, at(0), P, crcOf(0, P)) == ctek::Upload::kNoUpload);
    CHECK(!u.begin(image.size(), "abc", 1 << 22, &why) && why);                       // short hash
    CHECK(!u.begin(image.size(), std::string(64, 'g').c_str(), 1 << 22, &why));     // not hex
    CHECK(!u.begin(0, imageSha.c_str(), 1 << 22, &why));                              // empty
    CHECK(!u.begin(image.size(), imageSha.c_str(), image.size() - 1, &why));        // too big
    CHECK(live == 0);

    std::string upper = imageSha;
    for (auto &ch : upper) ch = (char)toupper((unsigned char)ch);
    CHECK(u.begin(image.size(), upper.c_str(), 1 << 22, &why));                       // either case
    CHECK(u.active() && u.pieces() == 4 && u.have() == 0 && !u.complete());
    CHECK(std::string(u.sha256()) == imageSha);
    CHECK(u.pieceLength(0) == P && u.pieceLength(3) == 848 && u.pieceLength(4) == 0);
    CHECK(missing(u) == "0-3");

    CHECK(u.piece(2, at(2), P, crcOf(2, P)) == ctek::Upload::kStored);
    CHECK(missing(u) == "0-1,3");
    CHECK(u.piece(2, at(2), P, crcOf(2, P)) == ctek::Upload::kDuplicate);
    CHECK(u.have() == 1);
    CHECK(u.piece(4, at(0), P, crcOf(0, P)) == ctek::Upload::kBadIndex);
    CHECK(u.piece(3, at(3), P, crcOf(3, P)) == ctek::Upload::kBadLength);           // last is short
    CHECK(u.piece(0, at(0), P, crcOf(0, P) ^ 1) == ctek::Upload::kBadCrc);
    CHECK(u.have() == 1 && missing(u) == "0-1,3");

    // A resend of the same upload keeps the pieces; the rest arrive out of order.
    CHECK(u.begin(image.size(), imageSha.c_str(), 1 << 22, &why));
    CHECK(u.have() == 1);
    CHECK(u.piece(3, at(3), 848, crcOf(3, 848)) == ctek::Upload::kStored);
    CHECK(missing(u) == "0-1");
    CHECK(u.piece(0, at(0), P, crcOf(0, P)) == ctek::Upload::kStored);
    CHECK(missing(u) == "1");
    char actual[65];
    CHECK(!u.verify(actual) || !u.complete());   // not complete yet: piece 1 is still zeros
    CHECK(u.piece(1, at(1), P, crcOf(1, P)) == ctek::Upload::kStored);
    CHECK(u.complete() && missing(u).empty());
    CHECK(u.verify(actual) && std::string(actual) == imageSha);
    CHECK(std::memcmp(u.image(), image.data(), image.size()) == 0);

    // Another image starts afresh.
    image[5] ^= 0xff;
    const std::string otherSha = sha(std::string(image.begin(), image.end()));
    CHECK(u.begin(image.size(), otherSha.c_str(), 1 << 22, &why));
    CHECK(u.have() == 0 && missing(u) == "0-3" && live == 1);

    // All pieces arrive whole, but the hash given at the start was for something else.
    CHECK(u.begin(image.size(), imageSha.c_str(), 1 << 22, &why));
    for (size_t i = 0; i < 4; i++) CHECK(u.piece(i, at(i), u.pieceLength(i), crcOf(i, u.pieceLength(i))) == ctek::Upload::kStored);
    CHECK(u.complete() && !u.verify(actual) && std::string(actual) == otherSha);

    u.reset();
    CHECK(!u.active() && live == 0);
  }
  {
    // Many missing ranges cut short to fit.
    std::vector<uint8_t> big(100 * P);
    const std::string bigSha = sha(std::string(big.begin(), big.end()));
    ctek::Upload u(countedAlloc, countedFree);
    const char *why = nullptr;
    CHECK(u.begin(big.size(), bigSha.c_str(), 1 << 24, &why));
    for (size_t i = 0; i < 100; i += 2) CHECK(u.piece(i, big.data() + i * P, P, ctek::crc32(big.data() + i * P, P)) == ctek::Upload::kStored);
    const std::string all = missing(u, 1024), cut = missing(u, 40);
    CHECK(all.substr(0, 9) == "1,3,5,7,9" && all.substr(all.size() - 2) == "99");
    CHECK(cut.size() < 40 && cut.size() >= 3 && cut.substr(cut.size() - 3) == "...");
    std::printf("  missing: %s / cut: %s\n", all.substr(0, 30).c_str(), cut.c_str());
  }
  CHECK(live == 0);
  {
    ctek::Upload u(failingAlloc, countedFree);
    const char *why = nullptr;
    CHECK(!u.begin(1000, imageSha.c_str(), 1 << 22, &why) && why && std::strstr(why, "memory"));
    CHECK(!u.active());
  }

  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
