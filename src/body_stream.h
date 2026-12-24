// Presents an HTTP/1.1 response body as a plain stream, removing chunked
// framing, which adsb.fi uses.
#pragma once
#include <Arduino.h>

class BodyStream : public Stream {
  Stream &src;
  bool chunked;
  long left;  // bytes left in this chunk, or in the body; -1 = until close
  bool started = false, done = false;
  uint8_t buf[512];
  int pos = 0, len = 0;

  int rawByte() {
    uint8_t c;
    return src.readBytes(&c, 1) == 1 ? c : -1;
  }

  bool nextChunk() {
    if (started && (rawByte() != '\r' || rawByte() != '\n')) return false;
    started = true;
    long size = 0;
    int digits = 0, c;
    bool extension = false;
    while ((c = rawByte()) != '\n') {
      if (c < 0) return false;
      if (c == ';') extension = true;
      if (extension || !isxdigit(c)) continue;
      if (++digits > 7) return false;
      size = size * 16 + (c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
    }
    left = size;
    return digits > 0 && size > 0;
  }

  bool fill() {
    if (pos < len) return true;
    if (done) return false;
    if (chunked && left <= 0 && !nextChunk()) return !(done = true);
    if (left == 0) return !(done = true);
    size_t want = left < 0 ? sizeof buf : min<long>(left, sizeof buf);
    int ready = src.available();
    want = constrain(ready, 1, (int)want);
    len = src.readBytes(buf, want);
    pos = 0;
    if (len <= 0) {
      len = 0;
      return !(done = true);
    }
    if (left > 0) left -= len;
    return true;
  }

 public:
  // size: Content-Length, or -1 when unknown.
  BodyStream(Stream &s, bool isChunked, int size) : src(s), chunked(isChunked), left(isChunked ? 0 : size) {
    src.setTimeout(8000);
    setTimeout(50);  // read() already waits for the network
  }
  int available() override { return len - pos; }
  int read() override { return fill() ? buf[pos++] : -1; }
  int peek() override { return fill() ? buf[pos] : -1; }
  size_t write(uint8_t) override { return 0; }
};
