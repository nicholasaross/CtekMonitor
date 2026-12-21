#include "ctek_upload.h"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace ctek {

uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc) {
  crc = ~crc;
  while (len--) {
    crc ^= *data++;
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

// ---------------------------------------------------------------- SHA-256 ---

namespace {

const uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

}  // namespace

void Sha256::reset() {
  static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(h_, init, sizeof h_);
  bytes_ = 0;
  used_ = 0;
}

void Sha256::block(const uint8_t *p) {
  uint32_t w[64];
  for (int t = 0; t < 16; t++)
    w[t] = (uint32_t)p[4 * t] << 24 | (uint32_t)p[4 * t + 1] << 16 | (uint32_t)p[4 * t + 2] << 8 | p[4 * t + 3];
  for (int t = 16; t < 64; t++) {
    const uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
    const uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
    w[t] = w[t - 16] + s0 + w[t - 7] + s1;
  }
  uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
  for (int t = 0; t < 64; t++) {
    const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[t] + w[t];
    const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  h_[0] += a;
  h_[1] += b;
  h_[2] += c;
  h_[3] += d;
  h_[4] += e;
  h_[5] += f;
  h_[6] += g;
  h_[7] += h;
}

void Sha256::update(const uint8_t *data, size_t len) {
  bytes_ += len;
  if (used_) {
    const size_t take = len < 64 - used_ ? len : 64 - used_;
    memcpy(buf_ + used_, data, take);
    used_ += take;
    data += take;
    len -= take;
    if (used_ < 64) return;
    block(buf_);
    used_ = 0;
  }
  for (; len >= 64; data += 64, len -= 64) block(data);
  memcpy(buf_, data, len);
  used_ = len;
}

void Sha256::finish(uint8_t digest[32]) {
  const uint64_t bits = bytes_ * 8;
  static const uint8_t pad[64] = {0x80};
  update(pad, used_ < 56 ? 56 - used_ : 120 - used_);
  uint8_t length[8];
  for (int k = 0; k < 8; k++) length[k] = (uint8_t)(bits >> (56 - 8 * k));
  update(length, 8);
  for (int k = 0; k < 8; k++)
    for (int j = 0; j < 4; j++) digest[4 * k + j] = (uint8_t)(h_[k] >> (24 - 8 * j));
  reset();
}

void Sha256::hex(const uint8_t digest[32], char out[65]) {
  static const char digits[] = "0123456789abcdef";
  for (int k = 0; k < 32; k++) {
    out[2 * k] = digits[digest[k] >> 4];
    out[2 * k + 1] = digits[digest[k] & 15];
  }
  out[64] = 0;
}

// ------------------------------------------------------------------ Upload ---

bool Upload::begin(size_t size, const char *sha256Hex, size_t maxSize, const char **why) {
  const char *reason = nullptr;
  char lower[65] = "";
  if (!sha256Hex || strlen(sha256Hex) != 64) reason = "sha256 must be 64 hex digits";
  for (int k = 0; !reason && k < 64; k++) {
    if (!isxdigit((unsigned char)sha256Hex[k])) reason = "sha256 must be 64 hex digits";
    lower[k] = (char)tolower((unsigned char)sha256Hex[k]);
  }
  if (!reason && (size == 0 || size > maxSize)) reason = "size must be from 1 to the update partition's size";
  if (!reason && active() && size == size_ && strcmp(lower, sha_) == 0) return true;   // carry on
  if (!reason) {
    reset();
    image_ = static_cast<uint8_t *>(alloc_(size));
    if (!image_) reason = "not enough memory for the image";
  }
  if (reason) {
    if (why) *why = reason;
    return false;
  }
  size_ = size;
  have_ = 0;
  received_.assign((size + kPiece - 1) / kPiece, 0);
  memcpy(sha_, lower, sizeof sha_);
  return true;
}

size_t Upload::pieceLength(size_t i) const {
  if (i >= received_.size()) return 0;
  const size_t rest = size_ - i * kPiece;
  return rest < kPiece ? rest : kPiece;
}

Upload::Result Upload::piece(size_t i, const uint8_t *data, size_t len, uint32_t crc) {
  if (!active()) return kNoUpload;
  if (i >= received_.size()) return kBadIndex;
  if (len != pieceLength(i)) return kBadLength;
  if (crc32(data, len) != crc) return kBadCrc;
  if (received_[i]) return kDuplicate;
  memcpy(image_ + i * kPiece, data, len);
  received_[i] = 1;
  have_++;
  return kStored;
}

const char *Upload::describe(Result r) {
  switch (r) {
    case kStored: return "stored";
    case kDuplicate: return "already had it";
    case kNoUpload: return "no upload started (POST /update/begin first)";
    case kBadIndex: return "no such piece";
    case kBadLength: return "wrong length for that piece";
    case kBadCrc: return "CRC-32 doesn't match";
  }
  return "?";
}

void Upload::missing(char *out, size_t n) const {
  if (!n) return;
  out[0] = 0;
  size_t len = 0;
  const size_t count = received_.size();
  for (size_t i = 0; i < count;) {
    if (received_[i]) {
      i++;
      continue;
    }
    size_t j = i;
    while (j + 1 < count && !received_[j + 1]) j++;
    char range[32];
    const int r = j > i ? snprintf(range, sizeof range, "%s%u-%u", len ? "," : "", (unsigned)i, (unsigned)j)
                        : snprintf(range, sizeof range, "%s%u", len ? "," : "", (unsigned)i);
    if (len + r + 4 > n) {   // no room for this and "...": stop here
      if (len + 4 <= n) memcpy(out + len, "...", 4);
      return;
    }
    memcpy(out + len, range, r + 1);
    len += r;
    i = j + 1;
  }
}

bool Upload::verify(char actual[65]) const {
  actual[0] = 0;
  if (!active()) return false;
  Sha256 s;
  s.update(image_, size_);
  uint8_t digest[32];
  s.finish(digest);
  Sha256::hex(digest, actual);
  return strcmp(actual, sha_) == 0;
}

void Upload::reset() {
  if (image_) free_(image_);
  image_ = nullptr;
  size_ = have_ = 0;
  received_.clear();
  sha_[0] = 0;
}

}  // namespace ctek
