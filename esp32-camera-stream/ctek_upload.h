// ctek_upload.h - firmware updates sent in pieces (/update/begin, /update/piece, /update/commit),
// for the box's poor WiFi. The PC sends the image in pieces of kPiece bytes, each with its CRC-32,
// in any order and as often as it likes; this keeps those that arrive whole. Once all are in, the
// whole image's SHA-256 must match the one the PC gave at the start before anything is written.
//
// No Arduino code, so it also builds on a PC: tools/upload-host-test.cpp tests it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ctek {

// CRC-32 as zlib computes it (IEEE, reflected): crc32 of "123456789" is 0xCBF43926. Pass the
// previous result as crc to continue over more data.
uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc = 0);

// SHA-256 (FIPS 180-4).
class Sha256 {
 public:
  Sha256() { reset(); }
  void reset();
  void update(const uint8_t *data, size_t len);
  void finish(uint8_t digest[32]);
  static void hex(const uint8_t digest[32], char out[65]);

 private:
  void block(const uint8_t *p);
  uint32_t h_[8];
  uint64_t bytes_ = 0;
  uint8_t buf_[64];
  size_t used_ = 0;
};

class Upload {
 public:
  static constexpr size_t kPiece = 16384;
  using Alloc = void *(*)(size_t);
  using Free = void (*)(void *);

  Upload(Alloc alloc, Free release) : alloc_(alloc), free_(release) {}
  ~Upload() { reset(); }
  Upload(const Upload &) = delete;
  Upload &operator=(const Upload &) = delete;

  // Starts an upload of size bytes whose SHA-256 is sha256Hex (64 hex digits, either case), or
  // carries on with the current one if it has the same size and hash, keeping its pieces. False,
  // with why, if size is 0 or above maxSize, the hash isn't 64 hex digits, or there's no memory.
  bool begin(size_t size, const char *sha256Hex, size_t maxSize, const char **why);

  enum Result { kStored, kDuplicate, kNoUpload, kBadIndex, kBadLength, kBadCrc };
  // Stores piece i if its length is right and its CRC-32 is crc. A piece already stored isn't
  // touched (kDuplicate).
  Result piece(size_t i, const uint8_t *data, size_t len, uint32_t crc);
  static const char *describe(Result r);

  bool active() const { return image_ != nullptr; }
  size_t size() const { return size_; }
  size_t pieces() const { return received_.size(); }
  size_t have() const { return have_; }
  bool complete() const { return active() && have_ == received_.size(); }
  size_t pieceLength(size_t i) const;   // 0 for an index out of range
  // The pieces still wanted, as ranges: "0-3,7,9-81", "" if none. Cut short (ending "...") if
  // it won't fit in n bytes.
  void missing(char *out, size_t n) const;
  const uint8_t *image() const { return image_; }
  const char *sha256() const { return sha_; }   // lower case, as given
  // Whether the image's SHA-256 is the one given at begin; puts what it is in actual.
  bool verify(char actual[65]) const;
  void reset();

 private:
  Alloc alloc_;
  Free free_;
  uint8_t *image_ = nullptr;
  size_t size_ = 0, have_ = 0;
  std::vector<uint8_t> received_;
  char sha_[65] = "";
};

}  // namespace ctek
