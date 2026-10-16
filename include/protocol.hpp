#pragma once
// Synapse wire protocol: opcodes and .NET BinaryWriter/Reader compatible codec.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace syn {

// ---------------------------------------------------------------- opcodes
enum ClientOp : uint8_t {
    C_Authenticated, C_Disconnect, C_RefusedPacket, C_Ping, C_Status, C_ChatMessage, C_UserBanned,
    C_AcknowledgeScore, C_InvalidateScores, C_LeaderboardScores, C_StopLevel, C_PlayerCount,
    C_UserJoin, C_UserLeave
};
enum ServerOp : uint8_t {
    S_Authentication, S_Disconnect, S_Ping, S_SetChatter, S_SetDivision, S_ChatMessage, S_Command,
    S_ScoreSubmission, S_LeaderboardRequest
};
enum DisconnectCode : uint8_t {
    D_UnexpectedException, D_ConnectionClosedUnexpectedly, D_DisconnectedByUser, D_ClientDisposed,
    D_ServerClosing, D_DuplicateConnection, D_MaximumConnections, D_RateLimited, D_Unauthenticated,
    D_Banned, D_NotWhitelisted, D_ListingMismatch, D_InvalidGameVersion
};
inline const char* DisconnectReason(uint8_t c) {
    switch (c) {
        case D_UnexpectedException: return "An unexpected exception has occurred";
        case D_ConnectionClosedUnexpectedly: return "Connection closed unexpectedly";
        case D_DisconnectedByUser: return "Disconnect by user";
        case D_ClientDisposed: return "Client was disposed";
        case D_ServerClosing: return "Server closing";
        case D_DuplicateConnection: return "Connected from another client";
        case D_MaximumConnections: return "Server is full";
        case D_RateLimited: return "Too many connections";
        case D_Unauthenticated: return "Authentication failed, verify your connection and try restarting your game";
        case D_Banned: return "Banned";
        case D_NotWhitelisted: return "Not whitelisted";
        case D_ListingMismatch: return "Listing mismatch, try rejoining";
        case D_InvalidGameVersion: return "Unsupported game version";
        default: return "Unknown reason";
    }
}

constexpr size_t kMaxMessageLength = 16384;

// ---------------------------------------------------------------- codec (.NET BinaryWriter/Reader compatible)
// Frame: [u16 LE length][opcode][payload]; length counts opcode + payload.
class PacketBuilder {
    std::vector<uint8_t> b_;
public:
    explicit PacketBuilder(uint8_t op) : b_{0, 0, op} {}
    PacketBuilder& U8(uint8_t v) { b_.push_back(v); return *this; }
    PacketBuilder& Bool(bool v) { b_.push_back(v ? 1 : 0); return *this; }
    PacketBuilder& U16(uint16_t v) { b_.push_back(v & 0xFF); b_.push_back(v >> 8); return *this; }
    PacketBuilder& I32(int32_t v) { uint32_t u = (uint32_t)v; for (int i = 0; i < 4; i++) b_.push_back((u >> (8 * i)) & 0xFF); return *this; }
    PacketBuilder& F32(float v) { uint32_t u; std::memcpy(&u, &v, 4); return I32((int32_t)u); }
    PacketBuilder& Str(const std::string& s) {  // 7-bit encoded length + UTF-8
        size_t n = s.size();
        do { uint8_t byte = n & 0x7F; n >>= 7; if (n) byte |= 0x80; b_.push_back(byte); } while (n);
        b_.insert(b_.end(), s.begin(), s.end());
        return *this;
    }
    // Returns empty vector when the packet would be too large for the server.
    std::vector<uint8_t> Bytes() const {
        size_t len = b_.size() - 2;
        if (len > kMaxMessageLength) return {};
        std::vector<uint8_t> out = b_;
        out[0] = len & 0xFF; out[1] = (len >> 8) & 0xFF;
        return out;
    }
};

class PacketReader {
    const uint8_t* p_; size_t n_, i_ = 0; bool ok_ = true;
    bool Need(size_t k) { if (!ok_ || n_ - i_ < k) { ok_ = false; return false; } return true; }
public:
    PacketReader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    bool Ok() const { return ok_; }
    uint8_t U8() { if (!Need(1)) return 0; return p_[i_++]; }
    bool Bool() { return U8() != 0; }
    uint16_t U16() { if (!Need(2)) return 0; uint16_t v = p_[i_] | (p_[i_ + 1] << 8); i_ += 2; return v; }
    int32_t I32() { if (!Need(4)) return 0; uint32_t u = 0; for (int k = 0; k < 4; k++) u |= (uint32_t)p_[i_ + k] << (8 * k); i_ += 4; return (int32_t)u; }
    float F32() { int32_t v = I32(); uint32_t u = (uint32_t)v; float f; std::memcpy(&f, &u, 4); return f; }
    std::string Str() {
        uint32_t len = 0; int shift = 0;
        for (;;) {
            if (!Need(1) || shift > 28) { ok_ = false; return {}; }
            uint8_t byte = p_[i_++];
            len |= (uint32_t)(byte & 0x7F) << shift; shift += 7;
            if (!(byte & 0x80)) break;
        }
        if (!Need(len)) return {};
        std::string s((const char*)p_ + i_, len); i_ += len; return s;
    }
};

}  // namespace syn
