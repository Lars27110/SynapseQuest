#include "util.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace syn::util {

// ------------------------------------------------------------------ dates
bool ParseIso8601(const std::string& s, double& epoch) {
    int Y, M, D, h, m; double sec; int consumed = 0;
    if (std::sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%lf%n", &Y, &M, &D, &h, &m, &sec, &consumed) < 6) return false;
    struct tm t{}; t.tm_year = Y - 1900; t.tm_mon = M - 1; t.tm_mday = D; t.tm_hour = h; t.tm_min = m; t.tm_sec = 0;
    double base = (double)timegm(&t) + sec;
    std::string tz = s.substr((size_t)consumed);
    if (!tz.empty() && (tz[0] == '+' || tz[0] == '-')) {
        int th = 0, tm = 0;
        if (std::sscanf(tz.c_str() + 1, "%2d:%2d", &th, &tm) >= 1) {
            double off = th * 3600 + tm * 60;
            base += (tz[0] == '+') ? -off : off;
        }
    }
    epoch = base;
    return true;
}

// ------------------------------------------------------------------ MD5 (RFC 1321)
namespace {
inline uint32_t rol(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
}
std::string Md5Hex(const uint8_t* data, size_t len) {
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
    static const int R[64] = {7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
                              4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
    uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    Bytes msg(data, data + len);
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) msg.push_back((bits >> (8 * i)) & 0xFF);
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t M[16];
        for (int i = 0; i < 16; i++) M[i] = msg[off + i*4] | (msg[off + i*4 + 1] << 8) | (msg[off + i*4 + 2] << 16) | ((uint32_t)msg[off + i*4 + 3] << 24);
        uint32_t A = a0, B = b0, C = c0, D = d0;
        for (int i = 0; i < 64; i++) {
            uint32_t F; int g;
            if (i < 16) { F = (B & C) | (~B & D); g = i; }
            else if (i < 32) { F = (D & B) | (~D & C); g = (5*i + 1) % 16; }
            else if (i < 48) { F = B ^ C ^ D; g = (3*i + 5) % 16; }
            else { F = C ^ (B | ~D); g = (7*i) % 16; }
            F = F + A + K[i] + M[g];
            A = D; D = C; C = B; B = B + rol(F, R[i]);
        }
        a0 += A; b0 += B; c0 += C; d0 += D;
    }
    char out[33]; uint32_t v[4] = {a0, b0, c0, d0};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) std::snprintf(out + i*8 + j*2, 3, "%02x", (v[i] >> (8*j)) & 0xFF);
    return std::string(out, 32);
}

bool HexToBytes(const std::string& hex, Bytes& out) {
    out.clear();
    if (hex.size() % 2) return false;
    auto nib = [](char c) -> int { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int a = nib(hex[i]), b = nib(hex[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back((uint8_t)(a * 16 + b));
    }
    return true;
}

// ------------------------------------------------------------------ AES (decrypt only) + CBC/PKCS7
namespace {
uint8_t g_sbox[256], g_inv[256]; bool g_init = false;
void InitTables() {
    if (g_init) return;
    uint8_t p = 1, q = 1;
    do {
        p = p ^ (uint8_t)(p << 1) ^ ((p & 0x80) ? 0x1B : 0);
        q ^= q << 1; q ^= q << 2; q ^= q << 4; if (q & 0x80) q ^= 0x09;
        auto rotl8 = [](uint8_t x, int s) { return (uint8_t)((x << s) | (x >> (8 - s))); };
        g_sbox[p] = (uint8_t)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
    } while (p != 1);
    g_sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) g_inv[g_sbox[i]] = (uint8_t)i;
    g_init = true;
}
uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) { if (b & 1) r ^= a; bool hi = a & 0x80; a <<= 1; if (hi) a ^= 0x1B; b >>= 1; }
    return r;
}
struct AesKey {
    uint8_t rk[240]; int nr = 0;
    bool Init(const Bytes& key) {
        InitTables();
        int nk = (int)key.size() / 4;
        if (key.size() != 16 && key.size() != 24 && key.size() != 32) return false;
        nr = nk + 6;
        int total = 4 * (nr + 1);
        std::memcpy(rk, key.data(), key.size());
        uint8_t rcon = 1;
        for (int i = nk; i < total; i++) {
            uint8_t t[4]; std::memcpy(t, rk + (i - 1) * 4, 4);
            if (i % nk == 0) {
                uint8_t x = t[0]; t[0] = g_sbox[t[1]] ^ rcon; t[1] = g_sbox[t[2]]; t[2] = g_sbox[t[3]]; t[3] = g_sbox[x];
                rcon = (uint8_t)((rcon << 1) ^ ((rcon & 0x80) ? 0x1B : 0));
            } else if (nk > 6 && i % nk == 4) {
                for (int j = 0; j < 4; j++) t[j] = g_sbox[t[j]];
            }
            for (int j = 0; j < 4; j++) rk[i * 4 + j] = rk[(i - nk) * 4 + j] ^ t[j];
        }
        return true;
    }
    void DecryptBlock(const uint8_t* in, uint8_t* out) const {
        uint8_t s[16]; std::memcpy(s, in, 16);
        auto addrk = [&](int r) { for (int i = 0; i < 16; i++) s[i] ^= rk[r * 16 + i]; };
        auto invshift = [&] {
            uint8_t t[16];
            for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) t[((c + r) % 4) * 4 + r] = s[c * 4 + r];
            std::memcpy(s, t, 16);
        };
        auto invsub = [&] { for (int i = 0; i < 16; i++) s[i] = g_inv[s[i]]; };
        auto invmix = [&] {
            for (int c = 0; c < 4; c++) {
                uint8_t* col = s + c * 4; uint8_t a = col[0], b = col[1], cc = col[2], d = col[3];
                col[0] = gmul(a,14) ^ gmul(b,11) ^ gmul(cc,13) ^ gmul(d,9);
                col[1] = gmul(a,9)  ^ gmul(b,14) ^ gmul(cc,11) ^ gmul(d,13);
                col[2] = gmul(a,13) ^ gmul(b,9)  ^ gmul(cc,14) ^ gmul(d,11);
                col[3] = gmul(a,11) ^ gmul(b,13) ^ gmul(cc,9)  ^ gmul(d,14);
            }
        };
        addrk(nr);
        for (int r = nr - 1; r >= 1; r--) { invshift(); invsub(); addrk(r); invmix(); }
        invshift(); invsub(); addrk(0);
        std::memcpy(out, s, 16);
    }
};
}  // namespace

bool AesCbcDecryptWithIv(const Bytes& data, const Bytes& key, Bytes& plain) {
    plain.clear();
    AesKey k; if (!k.Init(key)) return false;
    if (data.size() < 32 || (data.size() - 16) % 16 != 0) return false;
    size_t n = data.size() - 16;
    plain.resize(n);
    const uint8_t* prev = data.data();
    for (size_t off = 0; off < n; off += 16) {
        const uint8_t* ct = data.data() + 16 + off;
        uint8_t blk[16]; k.DecryptBlock(ct, blk);
        for (int i = 0; i < 16; i++) plain[off + i] = blk[i] ^ prev[i];
        prev = ct;
    }
    uint8_t pad = plain.back();
    if (pad == 0 || pad > 16 || pad > plain.size()) { plain.clear(); return false; }
    for (size_t i = plain.size() - pad; i < plain.size(); i++) if (plain[i] != pad) { plain.clear(); return false; }
    plain.resize(plain.size() - pad);
    return true;
}

// ------------------------------------------------------------------ filesystem
bool DirExists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
bool FileExists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode); }

bool MkdirP(const std::string& path) {
    if (path.empty()) return false;
    std::string cur;
    for (size_t i = 0; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            if (!cur.empty() && !DirExists(cur)) { if (mkdir(cur.c_str(), 0775) != 0 && !DirExists(cur)) return false; }
        }
        if (i < path.size()) cur += path[i];
    }
    return DirExists(path);
}

bool PurgeDirectory(const std::string& path) {
    DIR* d = opendir(path.c_str());
    if (!d) return false;
    bool ok = true;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        ok &= RemoveAll(path + "/" + n);
    }
    closedir(d);
    return ok;
}

bool RemoveAll(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return true;
    if (S_ISDIR(st.st_mode)) { PurgeDirectory(path); return rmdir(path.c_str()) == 0; }
    return unlink(path.c_str()) == 0;
}

bool WriteFile(const std::string& path, const uint8_t* data, size_t len) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = len == 0 || std::fwrite(data, 1, len, f) == len;
    return std::fclose(f) == 0 && ok;
}
bool WriteFile(const std::string& path, const std::string& text) { return WriteFile(path, (const uint8_t*)text.data(), text.size()); }
bool ReadFile(const std::string& path, Bytes& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear(); uint8_t buf[65536]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    std::fclose(f); return true;
}

std::string SanitizeFileName(const std::string& name) {
    std::string r = name;
    for (auto& c : r) if ((unsigned char)c < 32 || std::strchr("<>:\"/\\|?*", c)) c = '_';
    while (!r.empty() && (r.back() == '.' || r.back() == ' ')) r.pop_back();
    if (r.empty()) r = "_";
    if (r.size() > 100) r.resize(100);
    return r;
}

// ------------------------------------------------------------------ ZIP
namespace {
uint16_t R16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t R32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
bool SafeRelative(const std::string& n) {
    if (n.empty() || n[0] == '/' || n[0] == '\\' || n.find(':') != std::string::npos) return false;
    size_t i = 0;
    while (i <= n.size()) {
        size_t j = n.find_first_of("/\\", i); if (j == std::string::npos) j = n.size();
        if (n.compare(i, j - i, "..") == 0) return false;
        i = j + 1;
    }
    return true;
}
}  // namespace

std::string UnzipToDirectory(const uint8_t* z, size_t len, const std::string& dir, const std::function<void(float)>& progress) {
    if (len < 22) return "zip too small";
    size_t eocd = std::string::npos;
    for (size_t i = len - 22 + 1; i-- > 0;) {
        if (R32(z + i) == 0x06054b50) { eocd = i; break; }
        if (len - i > 65557) break;
    }
    if (eocd == std::string::npos) return "end of central directory not found";
    uint16_t count = R16(z + eocd + 10); uint32_t cdOff = R32(z + eocd + 16);
    if ((uint64_t)cdOff > len) return "bad central directory offset";
    if (!MkdirP(dir)) return "cannot create output directory";
    size_t p = cdOff;
    for (uint16_t e = 0; e < count; e++) {
        if (p + 46 > len || R32(z + p) != 0x02014b50) return "bad central directory entry";
        uint16_t method = R16(z + p + 10); uint32_t csize = R32(z + p + 20), usize = R32(z + p + 24);
        uint16_t nlen = R16(z + p + 28), xlen = R16(z + p + 30), clen = R16(z + p + 32); uint32_t lho = R32(z + p + 42);
        if (p + 46 + nlen > len) return "bad entry name";
        std::string name((const char*)z + p + 46, nlen);
        p += 46 + nlen + xlen + clen;
        if (progress) progress((float)e / (count ? count : 1));
        if (!SafeRelative(name)) return "unsafe path in zip: " + name;
        std::string full = dir + "/" + name;
        if (!name.empty() && (name.back() == '/' || name.back() == '\\')) { MkdirP(full); continue; }
        if ((uint64_t)lho + 30 > len || R32(z + lho) != 0x04034b50) return "bad local header";
        size_t dataOff = (size_t)lho + 30 + R16(z + lho + 26) + R16(z + lho + 28);
        if ((uint64_t)dataOff + csize > len) return "entry out of bounds";
        auto slash = full.find_last_of('/');
        if (slash != std::string::npos) MkdirP(full.substr(0, slash));
        if (method == 0) {
            if (!WriteFile(full, z + dataOff, csize)) return "write failed: " + name;
        } else if (method == 8) {
            Bytes out(usize);
            z_stream zs{}; if (inflateInit2(&zs, -15) != Z_OK) return "inflateInit failed";
            zs.next_in = (Bytef*)(z + dataOff); zs.avail_in = csize; zs.next_out = out.data(); zs.avail_out = usize;
            int rc = usize ? inflate(&zs, Z_FINISH) : Z_STREAM_END;
            inflateEnd(&zs);
            if (rc != Z_STREAM_END) return "inflate failed: " + name;
            if (!WriteFile(full, out.data(), out.size())) return "write failed: " + name;
        } else return "unsupported compression method for " + name;
    }
    if (progress) progress(1.f);
    return "";
}

// ------------------------------------------------------------------ text
std::string ToLowerAscii(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> r; size_t i = 0;
    for (;;) { size_t j = s.find(sep, i); r.push_back(s.substr(i, j == std::string::npos ? j : j - i)); if (j == std::string::npos) break; i = j + 1; }
    return r;
}
bool MatchesGameVersion(const std::string& csv, const std::string& v) {
    for (auto& x : Split(csv, ',')) if (x == v) return true;
    return false;
}
std::string FormatClock(double secs) {
    long t = (long)secs; if (t < 0) t = 0;
    char b[32]; std::snprintf(b, sizeof b, "%02ld:%02ld:%02ld", t / 3600, (t / 60) % 60, t % 60); return b;
}

}  // namespace syn::util
