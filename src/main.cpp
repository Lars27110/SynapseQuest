// Synapse (unofficial Quest port) - single-file implementation.
// Original PCVR mod: Synapse by Aeroluna. Quest port: Lars27110.
// Target: Beat Saber 1.40.8 (Quest), Scotland2 modloader, bs-cordl / beatsaber-hook 6.x.
//
// Layout of this file:
//   1. PORTABLE layer  (std C++/POSIX only): wire protocol, TCP client, time sync, ISO date parser.
//   2. GAME layer      (il2cpp / BSML):      config, listing, state, UI, mod entry points.

// >>> PORTABLE-BEGIN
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

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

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

// ---------------------------------------------------------------- ISO-8601 (UTC) -> epoch seconds
// Accepts YYYY-MM-DDTHH:MM:SS[.fraction][Z|+HH:MM|-HH:MM]. Returns false on malformed input.
inline bool ParseIso8601(const std::string& s, double& epoch) {
    int Y, M, D, h, m; double sec;
    int consumed = 0;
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

// ---------------------------------------------------------------- time sync (port of TimeSyncManager)
class RollingAverage {
    std::deque<float> v_; size_t n_;
public:
    explicit RollingAverage(size_t n) : n_(n) {}
    void Update(float x) { v_.push_back(x); if (v_.size() > n_) v_.pop_front(); }
    void Reset() { v_.clear(); }
    float Average() const { if (v_.empty()) return 0; double s = 0; for (float x : v_) s += x; return (float)(s / v_.size()); }
};

class TimeSync {
    static constexpr int kPingIntervalMs = 10000, kMaxTimeoutMs = 10000;
    std::mutex m_; std::condition_variable cv_;
    RollingAverage latency_{30}, offset_{30};
    std::chrono::steady_clock::time_point t0_ = std::chrono::steady_clock::now();
    bool pong_ = false; std::atomic<bool> stop_{true}, synced_{false};
    std::thread th_; std::function<void(float)> sendPing_;

    void Loop() {
        for (;;) {
            std::unique_lock<std::mutex> lk(m_);
            if (stop_) return;
            pong_ = false;
            float sent = ElapsedLocked();
            lk.unlock();
            sendPing_(sent);
            lk.lock();
            bool got = cv_.wait_for(lk, std::chrono::milliseconds(kMaxTimeoutMs), [&] { return pong_ || stop_; });
            if (stop_) return;
            if (!got) latency_.Update(kMaxTimeoutMs * 0.001f);
            synced_ = true;
            cv_.wait_for(lk, std::chrono::milliseconds(kPingIntervalMs), [&] { return stop_.load(); });
            if (stop_) return;
        }
    }
    float ElapsedLocked() const {
        return std::chrono::duration<float>(std::chrono::steady_clock::now() - t0_).count();
    }
public:
    ~TimeSync() { Stop(); }
    void Start(std::function<void(float)> sendPing) {
        Stop();
        { std::lock_guard<std::mutex> g(m_); latency_.Reset(); offset_.Reset(); t0_ = std::chrono::steady_clock::now(); stop_ = false; synced_ = false; sendPing_ = std::move(sendPing); }
        th_ = std::thread(&TimeSync::Loop, this);
    }
    void Stop() {
        { std::lock_guard<std::mutex> g(m_); stop_ = true; }
        cv_.notify_all();
        if (th_.joinable() && th_.get_id() != std::this_thread::get_id()) th_.join();
        synced_ = false;
    }
    void OnPong(float sentLocal, float serverTime) {
        std::lock_guard<std::mutex> g(m_);
        float e = ElapsedLocked();
        offset_.Update(serverTime - e);
        latency_.Update((e - sentLocal) * 0.5f);
        pong_ = true; cv_.notify_all();
    }
    bool Synced() const { return synced_; }
    float Elapsed() { std::lock_guard<std::mutex> g(m_); return ElapsedLocked(); }
    float Latency() { std::lock_guard<std::mutex> g(m_); return latency_.Average(); }
    float Offset() { std::lock_guard<std::mutex> g(m_); return offset_.Average() + latency_.Average(); }
    float SyncTime() { std::lock_guard<std::mutex> g(m_); return ElapsedLocked() + offset_.Average() + latency_.Average(); }
};

// ---------------------------------------------------------------- TCP client (port of AsyncTcpLocalClient)
class NetClient {
public:
    enum class Ev { Connecting, ConnectFailed, Connected, Closed, GaveUp, Packet };
    // retry: reconnect counter. For Ev::Packet: op + payload (after opcode) are valid.
    using Handler = std::function<void(Ev ev, int retry, uint8_t op, const uint8_t* data, size_t len)>;

    ~NetClient() { Stop(); }

    void Start(const std::string& host, int port, int maxTries, Handler h) {
        Stop();
        handler_ = std::move(h); host_ = host; port_ = port; tries_ = maxTries; stop_ = false;
        th_ = std::thread(&NetClient::Run, this);
    }
    bool IsConnected() const { return connected_; }
    bool Running() const { return !stop_ && th_.joinable(); }

    bool Send(const std::vector<uint8_t>& d) {
        if (d.empty()) return false;
        std::lock_guard<std::mutex> g(sendMtx_);
        if (fd_ < 0) return false;
        size_t off = 0;
        while (off < d.size()) {
            ssize_t k = ::send(fd_, d.data() + off, d.size() - off, MSG_NOSIGNAL);
            if (k < 0) { if (errno == EINTR) continue; return false; }
            off += (size_t)k;
        }
        return true;
    }
    void RequestStop() {  // safe from any thread, including the network thread
        stop_ = true;
        std::lock_guard<std::mutex> g(sendMtx_);
        if (fd_ >= 0) ::shutdown(fd_, SHUT_RDWR);
    }
    void Stop() {  // never call from the network thread
        RequestStop();
        if (th_.joinable() && th_.get_id() != std::this_thread::get_id()) th_.join();
    }

private:
    Handler handler_; std::string host_; int port_ = 0, tries_ = 3;
    std::thread th_; std::atomic<bool> stop_{true}, connected_{false};
    std::mutex sendMtx_; int fd_ = -1;

    void Emit(Ev e, int retry = 0, uint8_t op = 0, const uint8_t* d = nullptr, size_t n = 0) { if (handler_) handler_(e, retry, op, d, n); }
    void SleepMs(int ms) { for (int t = 0; t < ms && !stop_; t += 50) std::this_thread::sleep_for(std::chrono::milliseconds(50)); }

    int ConnectTo(int timeoutMs) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &res) != 0) return -1;
        int result = -1;
        for (addrinfo* a = res; a && result < 0 && !stop_; a = a->ai_next) {
            int fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (fd < 0) continue;
            int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK);
            int rc = ::connect(fd, a->ai_addr, a->ai_addrlen);
            bool ok = (rc == 0);
            if (rc < 0 && errno == EINPROGRESS) {
                for (int waited = 0; waited < timeoutMs && !stop_; waited += 100) {
                    pollfd pf{fd, POLLOUT, 0};
                    int r = poll(&pf, 1, 100);
                    if (r > 0) {
                        int err = 0; socklen_t el = sizeof(err);
                        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                        ok = (err == 0); break;
                    }
                    if (r < 0 && errno != EINTR) break;
                }
            }
            if (ok) { fcntl(fd, F_SETFL, fl); int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)); result = fd; }
            else ::close(fd);
        }
        freeaddrinfo(res);
        return result;
    }

    bool ReadExact(int fd, uint8_t* p, size_t n) {
        size_t got = 0;
        while (got < n) {
            if (stop_) return false;
            pollfd pf{fd, POLLIN, 0};
            int r = poll(&pf, 1, 200);
            if (r < 0) { if (errno == EINTR) continue; return false; }
            if (r == 0) continue;
            ssize_t k = ::recv(fd, p + got, n - got, 0);
            if (k <= 0) return false;
            got += (size_t)k;
        }
        return true;
    }

    void ReadLoop(int fd) {
        std::vector<uint8_t> buf;
        for (;;) {
            uint8_t lb[2];
            if (!ReadExact(fd, lb, 2)) return;
            size_t len = lb[0] | (lb[1] << 8);
            if (len == 0 || len > kMaxMessageLength) return;  // zero length / too long => protocol error
            buf.resize(len);
            if (!ReadExact(fd, buf.data(), len)) return;
            try { Emit(Ev::Packet, 0, buf[0], buf.data() + 1, len - 1); } catch (...) {}
        }
    }

    void Run() {
        int attempt = 0;
        while (!stop_) {
            Emit(Ev::Connecting, attempt);
            int fd = ConnectTo(5000);
            if (fd >= 0) {
                attempt = 0;
                { std::lock_guard<std::mutex> g(sendMtx_); fd_ = fd; }
                connected_ = true;
                Emit(Ev::Connected);
                ReadLoop(fd);
                connected_ = false;
                { std::lock_guard<std::mutex> g(sendMtx_); fd_ = -1; ::close(fd); }
                Emit(Ev::Closed);
                if (stop_) return;
            } else if (stop_) return;
            if (++attempt >= tries_) { Emit(Ev::GaveUp, attempt); stop_ = true; return; }
            Emit(Ev::ConnectFailed, attempt);
            SleepMs(2000);
        }
    }
};

}  // namespace syn
// <<< PORTABLE-END

// =====================================================================================
//                                     GAME LAYER
// =====================================================================================
#include <android/log.h>
#include <fstream>
#include <map>
#include <random>
#include <sstream>

#include "scotland2/shared/loader.hpp"

#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/document.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/prettywriter.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/stringbuffer.h"

#include "custom-types/shared/delegate.hpp"
#include "custom-types/shared/macros.hpp"
#include "custom-types/shared/register.hpp"

#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML-Lite.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/Helpers/creation.hpp"
#include "bsml/shared/Helpers/getters.hpp"

#include "HMUI/FlowCoordinator.hpp"
#include "HMUI/ViewController.hpp"
#include "System/Action_1.hpp"
#include "TMPro/TextAlignmentOptions.hpp"
#include "TMPro/TextMeshProUGUI.hpp"
#include "UnityEngine/Application.hpp"
#include "UnityEngine/AsyncOperation.hpp"
#include "UnityEngine/Networking/DownloadHandler.hpp"
#include "UnityEngine/Networking/UnityWebRequest.hpp"
#include "UnityEngine/Networking/UnityWebRequestAsyncOperation.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/Vector2.hpp"

namespace rj = rapidjson;

#define SLOGI(...) __android_log_print(ANDROID_LOG_INFO, "Synapse", __VA_ARGS__)
#define SLOGW(...) __android_log_print(ANDROID_LOG_WARN, "Synapse", __VA_ARGS__)
#define SLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Synapse", __VA_ARGS__)

static modloader::ModInfo modInfo{MOD_ID, VERSION, 0};

namespace syn {

// ---------------------------------------------------------------- JSON helpers
static std::string JStr(const rj::Value& v, const char* k, const std::string& def = "") {
    if (v.IsObject() && v.HasMember(k) && v[k].IsString()) return v[k].GetString();
    return def;
}
static int JInt(const rj::Value& v, const char* k, int def = 0) {
    if (v.IsObject() && v.HasMember(k) && v[k].IsNumber()) return v[k].GetInt();
    return def;
}
static double JNum(const rj::Value& v, const char* k, double def = 0) {
    if (v.IsObject() && v.HasMember(k) && v[k].IsNumber()) return v[k].GetDouble();
    return def;
}
static bool JBool(const rj::Value& v, const char* k, bool def = false) {
    if (v.IsObject() && v.HasMember(k) && v[k].IsBool()) return v[k].GetBool();
    return def;
}

// ---------------------------------------------------------------- config (UserData-like JSON file)
struct Config {
    std::string url = "https://synapse.totalbs.dev/api/v1/directory";
    bool joinChat = false;
    bool profanityFilter = true;      // reserved: the PCVR word list is not ported
    bool showJoinLeaveMessages = true;
    bool showEliminated = true;
    int division = -1;                // -1 = not chosen
    std::string userId;               // digits only, 2..32 chars (server requirement)
    std::string userName = "QuestPlayer";
    std::string lastEventTitle;
};
static Config cfg;
static const char* kCfgPath = "/sdcard/ModData/com.beatgames.beatsaber/Configs/Synapse.json";

static void SaveConfig() {
    rj::Document d; d.SetObject(); auto& a = d.GetAllocator();
    d.AddMember("Url", rj::Value(cfg.url.c_str(), a), a);
    d.AddMember("JoinChat", cfg.joinChat, a);
    d.AddMember("ProfanityFilter", cfg.profanityFilter, a);
    d.AddMember("ShowJoinLeaveMessages", cfg.showJoinLeaveMessages, a);
    d.AddMember("ShowEliminated", cfg.showEliminated, a);
    d.AddMember("Division", cfg.division, a);
    d.AddMember("UserId", rj::Value(cfg.userId.c_str(), a), a);
    d.AddMember("UserName", rj::Value(cfg.userName.c_str(), a), a);
    d.AddMember("LastEventTitle", rj::Value(cfg.lastEventTitle.c_str(), a), a);
    rj::StringBuffer sb; rj::PrettyWriter<rj::StringBuffer> w(sb); d.Accept(w);
    std::ofstream(kCfgPath) << sb.GetString();
}

static void LoadConfig() {
    std::ifstream f(kCfgPath);
    if (f) {
        std::stringstream ss; ss << f.rdbuf();
        rj::Document d; d.Parse(ss.str().c_str());
        if (!d.HasParseError() && d.IsObject()) {
            cfg.url = JStr(d, "Url", cfg.url);
            cfg.joinChat = JBool(d, "JoinChat", cfg.joinChat);
            cfg.profanityFilter = JBool(d, "ProfanityFilter", cfg.profanityFilter);
            cfg.showJoinLeaveMessages = JBool(d, "ShowJoinLeaveMessages", cfg.showJoinLeaveMessages);
            cfg.showEliminated = JBool(d, "ShowEliminated", cfg.showEliminated);
            cfg.division = JInt(d, "Division", cfg.division);
            cfg.userId = JStr(d, "UserId", cfg.userId);
            cfg.userName = JStr(d, "UserName", cfg.userName);
            cfg.lastEventTitle = JStr(d, "LastEventTitle", cfg.lastEventTitle);
        }
    }
    // The stock Synapse server only checks that the id is 2..32 digits (Oculus accounts are not verified),
    // so a stable random id is generated on first run. Edit UserId/UserName in the JSON to change identity.
    bool bad = cfg.userId.size() < 2 || cfg.userId.size() > 32 ||
               !std::all_of(cfg.userId.begin(), cfg.userId.end(), [](char c) { return c >= '0' && c <= '9'; });
    if (bad) {
        std::random_device rd; std::mt19937_64 g(((uint64_t)rd() << 32) ^ rd());
        cfg.userId = "9" + std::to_string(100000000000000ULL + g() % 800000000000000ULL);
    }
    SaveConfig();
}

// ---------------------------------------------------------------- models
struct Division { std::string name, description; };
struct Listing {
    std::string guid, title, ip, bannerImage, bannerColor, gameVersion;
    double time = 0; std::vector<Division> divisions;
};
struct Status {
    std::string motd, stage = "invalid";
    std::string url; int mapCount = 0;                   // intro / finish
    int index = -1; double startTime = -3.4e38; bool eliminated = false;  // play
    bool hasScore = false; int score = 0; float percentage = 0;
    std::string mapName;
};
struct LbCell { int rank = 0; std::string name; int score = 0; float pct = 0; };
struct Leaderboard { int index = 0; std::string title; int playerScoreIndex = -1; int scoreCount = 0, aliveCount = 0; std::vector<LbCell> cells; };
struct ChatLine { int type = 1; std::string user, color, text; };

enum class Conn { Idle, FetchingListing, NoEvent, Connecting, Authenticating, Online, Failed };

// ---------------------------------------------------------------- controller
class Controller {
public:
    std::mutex mtx;
    Conn conn = Conn::Idle; int retry = 0; std::string error;
    Listing listing; bool hasListing = false;
    Status status; Leaderboard board; bool hasBoard = false;
    int chatters = 0, total = 0;
    std::deque<ChatLine> chat;
    std::map<int, int> acked;
    std::function<void()> onChanged;  // called on the main thread (via scheduler)

    NetClient client; TimeSync timeSync;
    std::atomic<bool> authenticated{false};
    std::vector<std::vector<uint8_t>> queued;
    std::thread authThread; std::mutex authMtx; std::condition_variable authCv; std::atomic<bool> authStop{false};

    static Controller& I() { static Controller s; return s; }

    void Changed() { if (onChanged) BSML::MainThreadScheduler::Schedule([f = onChanged] { f(); }); }
    void AddChat(int type, const std::string& user, const std::string& color, const std::string& text) {
        std::lock_guard<std::mutex> g(mtx);
        chat.push_back({type, user, color, text});
        while (chat.size() > 60) chat.pop_front();
    }
    void System(const std::string& t) { AddChat(1, "", "yellow", t); Changed(); }

    // ------------------------------------------------ HTTP (UnityWebRequest keeps system TLS certs working)
    static void HttpGet(const std::string& url, std::function<void(bool, std::string)> cb) {
        BSML::MainThreadScheduler::Schedule([url, cb] {
            auto req = UnityEngine::Networking::UnityWebRequest::Get(StringW(url));
            auto op = req->SendWebRequest();
            std::function<void(UnityEngine::AsyncOperation*)> done = [req, cb](UnityEngine::AsyncOperation*) {
                bool ok = req->get_responseCode() == 200;
                std::string body = ok ? std::string(req->get_downloadHandler()->get_text()) : std::string();
                cb(ok, body);
            };
            op->add_completed(custom_types::MakeDelegate<System::Action_1<UnityEngine::AsyncOperation*>*>(done));
        });
    }

    void FetchListing() {
        { std::lock_guard<std::mutex> g(mtx); conn = Conn::FetchingListing; error.clear(); }
        Changed();
        HttpGet(cfg.url, [this](bool ok, std::string body) {
            if (!ok) { SetFail("Could not reach listing server"); return; }
            rj::Document d; d.Parse(body.c_str());
            if (d.HasParseError() || !d.IsObject() || JStr(d, "guid").empty()) { SetFail("No active event listing"); return; }
            Listing l;
            l.guid = JStr(d, "guid"); l.title = JStr(d, "title"); l.ip = JStr(d, "ipAddress");
            l.bannerImage = JStr(d, "bannerImage"); l.bannerColor = JStr(d, "bannerColor"); l.gameVersion = JStr(d, "gameVersion");
            ParseIso8601(JStr(d, "time"), l.time);
            if (d.HasMember("divisions") && d["divisions"].IsArray())
                for (auto& dv : d["divisions"].GetArray()) l.divisions.push_back({JStr(dv, "name"), JStr(dv, "description")});
            {
                std::lock_guard<std::mutex> g(mtx);
                listing = l; hasListing = true; conn = Conn::Idle;
            }
            if (cfg.lastEventTitle != l.title) { cfg.lastEventTitle = l.title; cfg.division = -1; SaveConfig(); }
            SLOGI("Found active listing [%s]", l.title.c_str());
            Changed();
        });
    }
    void SetFail(const std::string& e) {
        { std::lock_guard<std::mutex> g(mtx); conn = Conn::NoEvent; error = e; hasListing = false; }
        SLOGW("%s", e.c_str());
        Changed();
    }

    // ------------------------------------------------ connection
    static std::string GameVersion() {
        std::string v = "1.40.8";
        try { v = std::string(UnityEngine::Application::get_version()); } catch (...) {}
        auto p = v.find('_'); if (p != std::string::npos) v.resize(p);
        return v;
    }

    void Send(const std::vector<uint8_t>& d) {
        if (d.empty()) return;
        if (!(client.IsConnected() && authenticated)) { std::lock_guard<std::mutex> g(mtx); queued.push_back(d); return; }
        client.Send(d);
    }

    void Connect() {
        Listing l; { std::lock_guard<std::mutex> g(mtx); if (!hasListing) return; l = listing; }
        auto c = l.ip.rfind(':');
        if (c == std::string::npos) { SetFail("Invalid listing address"); return; }
        std::string host = l.ip.substr(0, c); int port = std::atoi(l.ip.c_str() + c + 1);
        Disconnect(D_ClientDisposed, false);
        authenticated = false;
        { std::lock_guard<std::mutex> g(mtx); status = Status(); board = Leaderboard(); hasBoard = false; conn = Conn::Connecting; retry = 0; error.clear(); }
        SLOGI("Connecting to %s:%d", host.c_str(), port);
        client.Start(host, port, 3, [this](NetClient::Ev ev, int rt, uint8_t op, const uint8_t* d, size_t n) { OnNet(ev, rt, op, d, n); });
        Changed();
    }

    void Disconnect(DisconnectCode code, bool notify = true) {
        StopAuthThread();
        timeSync.Stop();
        if (client.IsConnected() && notify) {
            client.Send(PacketBuilder(S_Disconnect).U8((uint8_t)code).Bytes());
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        client.Stop();
        authenticated = false;
        { std::lock_guard<std::mutex> g(mtx); if (conn != Conn::NoEvent && conn != Conn::Failed) conn = Conn::Idle; }
        Changed();
    }

    void StopAuthThread() {
        { std::lock_guard<std::mutex> g(authMtx); authStop = true; }
        authCv.notify_all();
        if (authThread.joinable() && authThread.get_id() != std::this_thread::get_id()) authThread.join();
    }

    void SubmitAuth() {
        StopAuthThread();
        authStop = false;
        Listing l; { std::lock_guard<std::mutex> g(mtx); l = listing; }
        // The stock server accepts Test/Steam/OculusRift only (OculusQuest = 2 is rejected), so we declare OculusRift (1).
        auto pkt = PacketBuilder(S_Authentication).Str(cfg.userId).Str(cfg.userName).U8(1).Str("quest")
                       .Str(GameVersion()).Str(l.guid).Bytes();
        authThread = std::thread([this, pkt] {
            for (int attempt = 0; attempt < 4; attempt++) {
                if (!client.Send(pkt)) break;
                std::unique_lock<std::mutex> lk(authMtx);
                authCv.wait_for(lk, std::chrono::milliseconds(2000), [&] { return authStop.load() || authenticated.load(); });
                if (authStop) return;
                if (authenticated) return;
            }
            SLOGE("Failed to authenticate");
            { std::lock_guard<std::mutex> g(mtx); conn = Conn::Failed; error = DisconnectReason(D_Unauthenticated); }
            client.RequestStop();
            Changed();
        });
    }

    void OnNet(NetClient::Ev ev, int rt, uint8_t op, const uint8_t* d, size_t n) {
        switch (ev) {
            case NetClient::Ev::Connecting: { std::lock_guard<std::mutex> g(mtx); conn = Conn::Connecting; retry = rt; } Changed(); break;
            case NetClient::Ev::ConnectFailed: { std::lock_guard<std::mutex> g(mtx); retry = rt; } Changed(); break;
            case NetClient::Ev::Connected: { std::lock_guard<std::mutex> g(mtx); conn = Conn::Authenticating; } authenticated = false; SubmitAuth(); Changed(); break;
            case NetClient::Ev::Closed: timeSync.Stop(); authenticated = false; break;
            case NetClient::Ev::GaveUp: { std::lock_guard<std::mutex> g(mtx); conn = Conn::Failed; error = "Connection failed after 3 tries"; } Changed(); break;
            case NetClient::Ev::Packet: OnPacket(op, PacketReader(d, n)); break;
        }
    }

    void OnPacket(uint8_t op, PacketReader r) {
        switch (op) {
            case C_Authenticated: {
                authenticated = true; authCv.notify_all();
                { std::lock_guard<std::mutex> g(mtx); conn = Conn::Online; }
                if (cfg.joinChat) client.Send(PacketBuilder(S_SetChatter).Bool(true).Bytes());
                if (cfg.division >= 0) client.Send(PacketBuilder(S_SetDivision).I32(cfg.division).Bytes());
                std::vector<std::vector<uint8_t>> q; { std::lock_guard<std::mutex> g(mtx); q.swap(queued); }
                for (auto& p : q) client.Send(p);
                timeSync.Start([this](float t) { client.Send(PacketBuilder(S_Ping).F32(t).Bytes()); });
                Changed(); break;
            }
            case C_Disconnect: {
                uint8_t code = r.U8();
                if (code == D_ListingMismatch) { std::lock_guard<std::mutex> g(mtx); hasListing = false; }
                { std::lock_guard<std::mutex> g(mtx); conn = Conn::Failed; error = std::string("Disconnected by server: ") + DisconnectReason(code); }
                client.RequestStop(); Changed(); break;
            }
            case C_RefusedPacket: System("Packet refused by server: " + r.Str()); break;
            case C_Ping: { float a = r.F32(), s = r.F32(); timeSync.OnPong(a, s); Changed(); break; }
            case C_PlayerCount: { int a = r.U16(), b = r.U16(); { std::lock_guard<std::mutex> g(mtx); chatters = a; total = b; } Changed(); break; }
            case C_Status: ParseStatus(r.Str()); break;
            case C_ChatMessage: {
                rj::Document d; std::string js = r.Str(); d.Parse(js.c_str());
                if (d.HasParseError() || !d.IsObject()) break;
                AddChat(JInt(d, "type", 2), JStr(d, "username"), JStr(d, "color"), JStr(d, "message")); Changed(); break;
            }
            case C_UserJoin: { std::string u = r.Str(); if (cfg.showJoinLeaveMessages) System(u + " joined"); break; }
            case C_UserLeave: { std::string u = r.Str(); if (cfg.showJoinLeaveMessages) System(u + " left"); break; }
            case C_UserBanned: System(r.Str()); break;
            case C_AcknowledgeScore: { int idx = r.U8(); int sc = r.I32(); std::lock_guard<std::mutex> g(mtx); acked[idx] = sc; break; }
            case C_InvalidateScores: { int idx = r.U8(); std::lock_guard<std::mutex> g(mtx); acked.erase(idx); break; }
            case C_StopLevel: System("The host stopped the current level"); break;
            case C_LeaderboardScores: ParseBoard(r.Str()); break;
            default: SLOGW("Unhandled opcode %d", (int)op);
        }
    }

    void ParseStatus(const std::string& js) {
        rj::Document d; d.Parse(js.c_str());
        if (d.HasParseError() || !d.IsObject()) return;
        Status s; s.motd = JStr(d, "motd");
        if (d.HasMember("stage") && d["stage"].IsObject()) {
            auto& st = d["stage"]; s.stage = JStr(st, "name", "invalid");
            s.url = JStr(st, "url"); s.mapCount = JInt(st, "mapCount");
            s.index = JInt(st, "index", -1); s.startTime = JNum(st, "startTime", -3.4e38);
            s.eliminated = JBool(st, "eliminated");
            if (st.HasMember("playerScore") && st["playerScore"].IsObject()) {
                s.hasScore = true; s.score = JInt(st["playerScore"], "score"); s.percentage = (float)JNum(st["playerScore"], "percentage");
            }
            if (st.HasMember("map") && st["map"].IsObject()) s.mapName = JStr(st["map"], "name");
        }
        { std::lock_guard<std::mutex> g(mtx); status = s; }
        Changed();
    }

    void ParseBoard(const std::string& js) {
        rj::Document d; d.Parse(js.c_str());
        if (d.HasParseError() || !d.IsObject()) return;
        Leaderboard b; b.index = JInt(d, "index"); b.title = JStr(d, "title"); b.playerScoreIndex = JInt(d, "playerScoreIndex", -1);
        b.scoreCount = JInt(d, "scoreCount"); b.aliveCount = JInt(d, "aliveCount");
        if (d.HasMember("scores") && d["scores"].IsArray())
            for (auto& c : d["scores"].GetArray()) b.cells.push_back({JInt(c, "rank"), JStr(c, "playerName"), JInt(c, "score"), (float)JNum(c, "percentage")});
        { std::lock_guard<std::mutex> g(mtx); board = b; hasBoard = true; }
        Changed();
    }

    // ------------------------------------------------ user actions
    void SendChat(const std::string& msg) {
        if (msg.empty()) return;
        if (msg[0] == '/') {
            if (msg.size() == 1) return;
            if (msg == "/ping") { char b[32]; std::snprintf(b, sizeof b, "%.0f ms", timeSync.Latency() * 1000); System(b); return; }
            Send(PacketBuilder(S_Command).Str(msg.substr(1)).Bytes());
        } else {
            if (!cfg.joinChat) { System("Enable chat first (Join chat button)"); return; }
            Send(PacketBuilder(S_ChatMessage).Str(msg).Bytes());
        }
    }
    void SetJoinChat(bool v) { cfg.joinChat = v; SaveConfig(); Send(PacketBuilder(S_SetChatter).Bool(v).Bytes()); Changed(); }
    void SetDivision(int d) { cfg.division = d; SaveConfig(); Send(PacketBuilder(S_SetDivision).I32(d).Bytes()); Changed(); }
    void RequestLeaderboard(int index) {
        Send(PacketBuilder(S_LeaderboardRequest).I32(index).I32(std::max(cfg.division, 0)).Bool(cfg.showEliminated).Bytes());
    }
};

// ---------------------------------------------------------------- text rendering
static std::string Esc(std::string s) {  // keep TMP rich text from being injected by other players
    for (auto& c : s) if (c == '<') c = '(';
    return s;
}
static std::string Hms(double secs) {
    long t = (long)secs; if (t < 0) t = 0;
    char b[32]; std::snprintf(b, sizeof b, "%02ld:%02ld:%02ld", t / 3600, (t / 60) % 60, t % 60); return b;
}

static std::string BuildInfo() {
    auto& S = Controller::I();
    float latencyMs = S.timeSync.Latency() * 1000.f, syncNow = S.timeSync.SyncTime();
    std::lock_guard<std::mutex> g(S.mtx);
    std::ostringstream o;
    if (S.hasListing) {
        o << "<b>" << Esc(S.listing.title) << "</b>\n";
        double left = S.listing.time - (double)std::time(nullptr);
        o << (left > 0 ? "Starts in " + Hms(left) : std::string("Event is live")) << "\n";
    } else o << "No event loaded\n";
    switch (S.conn) {
        case Conn::Idle: o << "Not connected"; break;
        case Conn::FetchingListing: o << "Checking for an active event..."; break;
        case Conn::NoEvent: o << Esc(S.error); break;
        case Conn::Connecting: o << "Connecting (try " << S.retry + 1 << "/3)..."; break;
        case Conn::Authenticating: o << "Authenticating..."; break;
        case Conn::Failed: o << Esc(S.error); break;
        case Conn::Online: {
            o << "Online: " << S.chatters << " chatting / " << S.total << " players  |  " << (int)latencyMs << " ms\n";
            const Status& st = S.status;
            if (!st.motd.empty()) o << "<i>" << Esc(st.motd) << "</i>\n";
            if (st.stage == "intro") o << "Stage: intro";
            else if (st.stage == "finish") o << "Stage: finished (" << st.mapCount << " maps)";
            else if (st.stage == "play") {
                o << "Map #" << st.index + 1 << ": " << Esc(st.mapName);
                double untilStart = st.startTime - syncNow;
                if (untilStart > 0 && untilStart < 3600) o << "  (starts in " << (int)untilStart << "s)";
                if (st.eliminated) o << "  [ELIMINATED]";
                if (st.hasScore) { char b[48]; std::snprintf(b, sizeof b, "\nYour score: %d (%.2f%%)", st.score, st.percentage * 100.f); o << b; }
            }
            break;
        }
    }
    return o.str();
}

static std::string BuildChat() {
    auto& S = Controller::I(); std::lock_guard<std::mutex> g(S.mtx);
    std::ostringstream o;
    size_t start = S.chat.size() > 10 ? S.chat.size() - 10 : 0;
    for (size_t i = start; i < S.chat.size(); i++) {
        const ChatLine& c = S.chat[i];
        std::string col = c.color.empty() ? "white" : Esc(c.color);
        if (c.type <= 1) o << "<color=" << col << ">" << Esc(c.text) << "</color>\n";
        else {
            const char* tag = c.type == 3 ? "[from] " : c.type == 4 ? "[to] " : "";
            o << tag << "<color=" << col << ">" << Esc(c.user) << "</color>: " << Esc(c.text) << "\n";
        }
    }
    return o.str();
}

static std::string BuildBoard() {
    auto& S = Controller::I(); std::lock_guard<std::mutex> g(S.mtx);
    if (!S.hasBoard) return "No leaderboard yet - press Refresh while connected";
    std::ostringstream o;
    o << "<b>" << Esc(S.board.title) << "</b>  (" << S.board.aliveCount << " alive / " << S.board.scoreCount << ")\n";
    size_t n = 0;
    for (const auto& c : S.board.cells) {
        if (n++ >= 9) break;
        char b[160]; std::snprintf(b, sizeof b, "#%d  %s  %d  (%.2f%%)\n", c.rank, Esc(c.name).c_str(), c.score, c.pct * 100.f);
        o << b;
    }
    return o.str();
}

}  // namespace syn

// =====================================================================================
//                                          UI
// =====================================================================================
DECLARE_CLASS_CODEGEN(Synapse, MainViewController, HMUI::ViewController,
    DECLARE_INSTANCE_FIELD(TMPro::TextMeshProUGUI*, infoText);
    DECLARE_INSTANCE_FIELD(TMPro::TextMeshProUGUI*, bodyText);
    DECLARE_INSTANCE_FIELD(bool, showBoard);
    DECLARE_INSTANCE_FIELD(bool, active);
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidActivate, &HMUI::ViewController::DidActivate, bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling);
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidDeactivate, &HMUI::ViewController::DidDeactivate, bool removedFromHierarchy, bool screenSystemDisabling);
    DECLARE_INSTANCE_METHOD(void, Refresh);
    DECLARE_INSTANCE_METHOD(void, Tick);
)

DECLARE_CLASS_CODEGEN(Synapse, MainFlowCoordinator, HMUI::FlowCoordinator,
    DECLARE_INSTANCE_FIELD(Synapse::MainViewController*, mainView);
    DECLARE_OVERRIDE_METHOD_MATCH(void, DidActivate, &HMUI::FlowCoordinator::DidActivate, bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling);
    DECLARE_OVERRIDE_METHOD_MATCH(void, BackButtonWasPressed, &HMUI::FlowCoordinator::BackButtonWasPressed, HMUI::ViewController* topViewController);
)

DEFINE_TYPE(Synapse, MainViewController);
DEFINE_TYPE(Synapse, MainFlowCoordinator);

using UnityEngine::Vector2;

void Synapse::MainViewController::DidActivate(bool firstActivation, bool, bool) {
    active = true;
    if (firstActivation) {
        auto self = this;
        auto t = get_transform();
        auto title = BSML::Lite::CreateText(t, "<b>SYNAPSE</b>", Vector2(0, 40), Vector2(100, 8));
        title->set_alignment(TMPro::TextAlignmentOptions::Center);
        title->set_fontSize(7);
        infoText = BSML::Lite::CreateText(t, "", Vector2(0, 24), Vector2(110, 22));
        infoText->set_alignment(TMPro::TextAlignmentOptions::Top);
        infoText->set_fontSize(3.6f);
        infoText->set_enableWordWrapping(true);
        bodyText = BSML::Lite::CreateText(t, "", Vector2(0, 0), Vector2(110, 30));
        bodyText->set_alignment(TMPro::TextAlignmentOptions::TopLeft);
        bodyText->set_fontSize(3.2f);
        bodyText->set_enableWordWrapping(true);

        BSML::Lite::CreateUIButton(t, "Connect", Vector2(-38, -22), Vector2(26, 8), [] {
            auto& S = syn::Controller::I();
            if (!S.hasListing) S.FetchListing(); else S.Connect();
        });
        BSML::Lite::CreateUIButton(t, "Disconnect", Vector2(-10, -22), Vector2(26, 8), [] { syn::Controller::I().Disconnect(syn::D_DisconnectedByUser); });
        BSML::Lite::CreateUIButton(t, "Chat/Board", Vector2(18, -22), Vector2(26, 8), [self] {
            self->showBoard = !self->showBoard;
            if (self->showBoard) syn::Controller::I().RequestLeaderboard(0);
            self->Refresh();
        });
        BSML::Lite::CreateUIButton(t, "Join chat", Vector2(46, -22), Vector2(26, 8), [self] {
            syn::Controller::I().SetJoinChat(!syn::cfg.joinChat);
            syn::Controller::I().System(syn::cfg.joinChat ? "Chat enabled" : "Chat disabled");
        });
        BSML::Lite::CreateUIButton(t, "Division", Vector2(-38, -32), Vector2(26, 8), [] {
            auto& S = syn::Controller::I(); size_t n;
            { std::lock_guard<std::mutex> g(S.mtx); n = S.listing.divisions.size(); }
            if (n == 0) return;
            S.SetDivision((syn::cfg.division + 1) % (int)n);
            std::lock_guard<std::mutex> g(S.mtx);
            S.chat.push_back({1, "", "yellow", "Division: " + S.listing.divisions[syn::cfg.division].name});
        });
        BSML::Lite::CreateUIButton(t, "Refresh", Vector2(-10, -32), Vector2(26, 8), [self] {
            auto& S = syn::Controller::I();
            if (!S.client.IsConnected()) S.FetchListing(); else if (self->showBoard) S.RequestLeaderboard(0);
        });
        auto row = BSML::Lite::CreateHorizontalLayoutGroup(t);
        row->GetComponent<UnityEngine::RectTransform*>()->set_anchoredPosition(Vector2(0, -42));
        BSML::Lite::CreateStringSetting(row->get_transform(), "Send message", "", [](StringW v) {
            syn::Controller::I().SendChat(std::string(v));
        });
    }
    syn::Controller::I().onChanged = [this] { if (active) Refresh(); };
    Refresh();
    if (!syn::Controller::I().hasListing) syn::Controller::I().FetchListing();
    Tick();
}

void Synapse::MainViewController::DidDeactivate(bool, bool) {
    active = false;
    syn::Controller::I().onChanged = nullptr;
}

void Synapse::MainViewController::Refresh() {
    if (!infoText || !bodyText) return;
    infoText->set_text(StringW(syn::BuildInfo()));
    bodyText->set_text(StringW(showBoard ? syn::BuildBoard() : syn::BuildChat()));
}

void Synapse::MainViewController::Tick() {  // 1 Hz refresh for countdowns / latency
    if (!active) return;
    Refresh();
    auto self = this;
    BSML::MainThreadScheduler::ScheduleAfterTime(1.0f, [self] { if (self->active) self->Tick(); });
}

void Synapse::MainFlowCoordinator::DidActivate(bool firstActivation, bool, bool) {
    if (firstActivation) {
        if (!mainView) mainView = BSML::Helpers::CreateViewController<Synapse::MainViewController*>();
        set_showBackButton(true);
        SetTitle("Synapse", HMUI::ViewController::AnimationType::In);
        ProvideInitialViewControllers(mainView, nullptr, nullptr, nullptr, nullptr);
    }
}

void Synapse::MainFlowCoordinator::BackButtonWasPressed(HMUI::ViewController*) {
    ____parentFlowCoordinator->DismissFlowCoordinator(this, HMUI::ViewController::AnimationDirection::Horizontal, nullptr, false);
}

static void OpenSynapse() {
    auto main = BSML::Helpers::GetMainFlowCoordinator();
    auto fc = BSML::Helpers::CreateFlowCoordinator<Synapse::MainFlowCoordinator*>();
    main->PresentFlowCoordinator(fc, nullptr, HMUI::ViewController::AnimationDirection::Horizontal, false, false);
}

// =====================================================================================
//                                    MOD ENTRY POINTS
// =====================================================================================
MOD_EXTERN_FUNC void setup(CModInfo* info) noexcept {
    *info = modInfo.to_c();
    SLOGI("Synapse %s setup", VERSION);
}

MOD_EXTERN_FUNC void late_load() noexcept {
    il2cpp_functions::Init();
    custom_types::Register::AutoRegister();
    syn::LoadConfig();
    BSML::Register::RegisterMenuButton("Synapse", "Join live Synapse events", [] { OpenSynapse(); });
    // Check for an active event at startup (listing only; connection is manual from the Synapse menu).
    BSML::MainThreadScheduler::ScheduleAfterTime(5.0f, [] { syn::Controller::I().FetchListing(); });
    SLOGI("Synapse loaded");
}
