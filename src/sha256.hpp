// src/sha256.hpp
// C++17 / Self-contained SHA-256 digest for cover keys and .part package verification / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace smkd {

std::string Sha256HexString(const void* data, size_t len);
std::string Sha256HexString(const std::string& text);
bool Sha256FileHex(const std::string& filePath, std::string& outHex);

} // namespace smkd
