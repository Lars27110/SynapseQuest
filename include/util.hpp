#pragma once
// Portable helpers (no game dependencies): dates, hashing, AES, ZIP, filesystem, text.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace syn::util {

using Bytes = std::vector<uint8_t>;

// ISO-8601 -> epoch seconds. Accepts YYYY-MM-DDTHH:MM:SS[.fraction][Z|+HH:MM|-HH:MM].
bool ParseIso8601(const std::string& s, double& epoch);

// Hashing / crypto (matches System.Security.Cryptography behaviour used by Synapse).
std::string Md5Hex(const uint8_t* data, size_t len);                 // lower-case hex
bool HexToBytes(const std::string& hex, Bytes& out);
// AES-CBC + PKCS7, as used by MediaExtensions.Decrypt: first 16 bytes of `data` are the IV,
// key is 16/24/32 bytes. Returns false on bad key size / padding.
bool AesCbcDecryptWithIv(const Bytes& data, const Bytes& key, Bytes& plain);

// ZIP extraction (stored + deflate) with path traversal protection.
// progress is called with 0..1. Returns empty string on success, error text otherwise.
std::string UnzipToDirectory(const uint8_t* zip, size_t len, const std::string& dir,
                             const std::function<void(float)>& progress = nullptr);

// Filesystem
bool MkdirP(const std::string& path);
bool RemoveAll(const std::string& path);                  // file or directory tree
bool PurgeDirectory(const std::string& path);             // delete contents, keep directory
bool FileExists(const std::string& path);
bool DirExists(const std::string& path);
bool WriteFile(const std::string& path, const uint8_t* data, size_t len);
bool WriteFile(const std::string& path, const std::string& text);
bool ReadFile(const std::string& path, Bytes& out);
std::string SanitizeFileName(const std::string& name);

// Text
std::string ToLowerAscii(std::string s);
std::vector<std::string> Split(const std::string& s, char sep);
bool MatchesGameVersion(const std::string& csvVersions, const std::string& gameVersion);
std::string FormatClock(double seconds);                   // HH:MM:SS

}  // namespace syn::util
