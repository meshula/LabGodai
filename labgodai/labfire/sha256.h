#pragma once

// Minimal self-contained SHA-256 used for SHOT lines and asset checks.

#include <cstddef>
#include <cstdint>
#include <string>

namespace labfire {

class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t len);
    void finish(uint8_t out[32]);
    std::string finishHex();

private:
    void transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bits_ = 0;
    uint8_t buffer_[64];
    size_t buffered_ = 0;
};

std::string sha256Hex(const void* data, size_t len);
std::string sha256Hex(const std::string& s);
// Reads the file and returns lowercase hex; empty string + error on failure.
std::string sha256File(const std::string& path, std::string* error = nullptr);

} // namespace labfire
