#include "manager.hpp"

#include <android/log.h>

#include "http.hpp"
#include "UnityEngine/Application.hpp"
#include "util.hpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Synapse", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Synapse", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Synapse", __VA_ARGS__)

namespace syn {

Manager& Manager::I() { static Manager m; return m; }

std::string Manager::GameVersion() {
    std::string v = "1.40.8";
    try { v = std::string(UnityEngine::Application::get_version()); } catch (...) {}
    auto p = v.find('_'); if (p != std::string::npos) v.resize(p);   // "1.40.8_7379" -> "1.40.8"
    return v;
}

void Manager::SetState(Conn c, const std::string& err) {
    { std::lock_guard<std::mutex> g(mtx_); conn_ = c; error_ = err; }
    Changed();
}

Snapshot Manager::Take() {
    float lat = timeSync_.Latency() * 1000.f, st = timeSync_.SyncTime(); bool sy = timeSync_.Synced();
    std::lock_guard<std::mutex> g(mtx_);
    Snapshot s;
    s.conn = conn_; s.retry = retry_; s.error = error_; s.hasListing = hasListing_; s.listing = listing_; s.status = status_;
    s.chatters = chatters_; s.total = total_; s.chat.assign(chat_.begin(), chat_.end()); s.board = board_; s.hasBoard = hasBoard_;
    s.latencyMs = lat; s.syncTime = st; s.synced = sy;
    return s;
}
Listing Manager::CurrentListing() { std::lock_guard<std::mutex> g(mtx_); return listing_; }
Status Manager::CurrentStatus() { std::lock_guard<std::mutex> g(mtx_); return status_; }
int Manager::AcknowledgedScore(int index) { std::lock_guard<std::mutex> g(mtx_); auto it = acked_.find(index); return it == acked_.end() ? -1 : it->second; }

void Manager::AddSystemMessage(const std::string& text, bool priority) {
    { std::lock_guard<std::mutex> g(mtx_);
      ChatLine l; l.type = priority ? 0 : 1; l.color = "yellow"; l.text = text; chat_.push_back(l);
      while (chat_.size() > 80) chat_.pop_front(); }
    Changed();
}

// ------------------------------------------------------------------ listing
void Manager::FetchListing(std::function<void(bool)> cb) {
    SetState(Conn::FetchingListing);
    http::GetString(cfg.url, [this, cb](bool ok, int, std::string body) {
        Listing l;
        if (!ok || !ParseListing(body, l)) {
            { std::lock_guard<std::mutex> g(mtx_); hasListing_ = false; }
            SetState(Conn::NoEvent, ok ? "No active event listing" : "Could not reach the listing server");
            LOGW("Listing unavailable");
            if (cb) cb(false);
            return;
        }
        { std::lock_guard<std::mutex> g(mtx_); listing_ = l; hasListing_ = true; }
        if (cfg.lastEventGuid != l.guid) { cfg.lastEventGuid = l.guid; cfg.division = -1; SaveConfig(); }
        LOGI("Found active listing [%s]", l.title.c_str());
        SetState(Conn::Idle);
        if (cb) cb(true);
    });
}

// ------------------------------------------------------------------ connection
void Manager::Connect() {
    Listing l; { std::lock_guard<std::mutex> g(mtx_); if (!hasListing_) return; l = listing_; }
    auto c = l.ip.rfind(':');
    if (c == std::string::npos) { SetState(Conn::NoEvent, "Invalid listing address"); return; }
    std::string host = l.ip.substr(0, c); int port = std::atoi(l.ip.c_str() + c + 1);
    Disconnect(D_ClientDisposed, false);
    authenticated_ = false; online_ = false;
    { std::lock_guard<std::mutex> g(mtx_); status_ = Status(); board_ = Leaderboard(); hasBoard_ = false; chat_.clear(); acked_.clear(); retry_ = 0; }
    SetState(Conn::Connecting);
    LOGI("Connecting to %s:%d", host.c_str(), port);
    client_.Start(host, port, 3, [this](NetClient::Ev ev, int rt, uint8_t op, const uint8_t* d, size_t n) { OnNet(ev, rt, op, d, n); });
}

void Manager::Disconnect(DisconnectCode code, bool notify) {
    StopAuthThread();
    timeSync_.Stop();
    scoreGen_++;
    if (client_.IsConnected() && notify) {
        client_.Send(PacketBuilder(S_Disconnect).U8((uint8_t)code).Bytes());
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    client_.Stop();
    if (scoreThread_.joinable()) scoreThread_.join();
    authenticated_ = false; online_ = false;
    { std::lock_guard<std::mutex> g(mtx_); if (conn_ != Conn::NoEvent && conn_ != Conn::Failed) conn_ = Conn::Idle; }
    Changed();
}

void Manager::StopAuthThread() {
    { std::lock_guard<std::mutex> g(authMtx_); authStop_ = true; }
    authCv_.notify_all();
    if (authThread_.joinable() && authThread_.get_id() != std::this_thread::get_id()) authThread_.join();
}

void Manager::Send(const std::vector<uint8_t>& d) {
    if (d.empty()) return;
    if (!(client_.IsConnected() && authenticated_)) { std::lock_guard<std::mutex> g(mtx_); queued_.push_back(d); return; }
    client_.Send(d);
}

void Manager::SubmitAuth() {
    StopAuthThread();
    authStop_ = false;
    Listing l; { std::lock_guard<std::mutex> g(mtx_); l = listing_; }
    // The stock server accepts Test/Steam/OculusRift only (OculusQuest = 2 is rejected), so we declare OculusRift (1).
    auto pkt = PacketBuilder(S_Authentication).Str(cfg.userId).Str(cfg.userName).U8(1).Str("quest").Str(GameVersion()).Str(l.guid).Bytes();
    authThread_ = std::thread([this, pkt] {
        for (int attempt = 0; attempt < 4; attempt++) {           // same cadence as the PC mod: every 2 s, 4 tries
            if (!client_.Send(pkt)) break;
            std::unique_lock<std::mutex> lk(authMtx_);
            authCv_.wait_for(lk, std::chrono::milliseconds(2000), [&] { return authStop_.load() || authenticated_.load(); });
            if (authStop_ || authenticated_) return;
        }
        LOGE("Failed to authenticate");
        SetState(Conn::Failed, DisconnectReason(D_Unauthenticated));
        if (onDisconnected) onDisconnected(DisconnectReason(D_Unauthenticated));
        client_.RequestStop();
    });
}

void Manager::OnNet(NetClient::Ev ev, int rt, uint8_t op, const uint8_t* d, size_t n) {
    switch (ev) {
        case NetClient::Ev::Connecting: { std::lock_guard<std::mutex> g(mtx_); conn_ = Conn::Connecting; retry_ = rt; } Changed(); break;
        case NetClient::Ev::ConnectFailed: { std::lock_guard<std::mutex> g(mtx_); retry_ = rt; } Changed(); break;
        case NetClient::Ev::Connected: SetState(Conn::Authenticating); authenticated_ = false; SubmitAuth(); break;
        case NetClient::Ev::Closed: timeSync_.Stop(); authenticated_ = false; online_ = false; break;
        case NetClient::Ev::GaveUp:
            SetState(Conn::Failed, "Connection failed after 3 tries");
            if (onDisconnected) onDisconnected("Connection failed after 3 tries");
            break;
        case NetClient::Ev::Packet: OnPacket(op, PacketReader(d, n)); break;
    }
}

void Manager::HandleStatus(const std::string& json) {
    Status s; if (!ParseStatus(json, s)) return;
    Status last; { std::lock_guard<std::mutex> g(mtx_); last = status_; status_ = s; }
    Changed();
    if (s.stage == Stage::Play) {
        bool wasPlay = last.stage == Stage::Play;
        if (!wasPlay || last.index != s.index) { if (onMapUpdated) onMapUpdated(s.index, s.map); }
        if (wasPlay && last.eliminated != s.eliminated && onEliminated) onEliminated();
    }
}

void Manager::OnPacket(uint8_t op, PacketReader r) {
    switch (op) {
        case C_Authenticated: {
            authenticated_ = true; authCv_.notify_all(); online_ = true;
            SetState(Conn::Online);
            if (cfg.joinChat == 1) client_.Send(PacketBuilder(S_SetChatter).Bool(true).Bytes());
            if (cfg.division >= 0) client_.Send(PacketBuilder(S_SetDivision).I32(cfg.division).Bytes());
            std::vector<std::vector<uint8_t>> q; { std::lock_guard<std::mutex> g(mtx_); q.swap(queued_); }
            for (auto& p : q) client_.Send(p);
            timeSync_.Start([this](float t) { client_.Send(PacketBuilder(S_Ping).F32(t).Bytes()); });
            break;
        }
        case C_Disconnect: {
            uint8_t code = r.U8();
            if (code == D_ListingMismatch) { std::lock_guard<std::mutex> g(mtx_); hasListing_ = false; }
            std::string reason = DisconnectReason(code);
            SetState(Conn::Failed, "Disconnected by server: " + reason);
            online_ = false;
            client_.RequestStop();
            if (onDisconnected) onDisconnected(reason);
            break;
        }
        case C_RefusedPacket: AddSystemMessage("Packet refused by server: " + r.Str()); break;
        case C_Ping: { float a = r.F32(), s = r.F32(); timeSync_.OnPong(a, s); Changed(); break; }
        case C_PlayerCount: { int a = r.U16(), b = r.U16(); { std::lock_guard<std::mutex> g(mtx_); chatters_ = a; total_ = b; } Changed(); break; }
        case C_Status: HandleStatus(r.Str()); break;
        case C_ChatMessage: {
            ChatLine l; if (!ParseChat(r.Str(), l)) break;
            { std::lock_guard<std::mutex> g(mtx_); chat_.push_back(l); while (chat_.size() > 80) chat_.pop_front(); }
            Changed(); break;
        }
        case C_UserJoin: { std::string u = r.Str(); if (cfg.showJoinLeaveMessages) AddSystemMessage(u + " joined"); break; }
        case C_UserLeave: { std::string u = r.Str(); if (cfg.showJoinLeaveMessages) AddSystemMessage(u + " left"); break; }
        case C_UserBanned: AddSystemMessage(r.Str() + " was banned", true); break;
        case C_AcknowledgeScore: { int idx = r.U8(); int sc = r.I32(); std::lock_guard<std::mutex> g(mtx_); acked_[idx] = sc; break; }
        case C_InvalidateScores: { int idx = r.U8(); std::lock_guard<std::mutex> g(mtx_); acked_.erase(idx); break; }
        case C_StopLevel: if (onStopLevel) onStopLevel(); break;
        case C_LeaderboardScores: {
            Leaderboard b; if (!ParseLeaderboard(r.Str(), b)) break;
            { std::lock_guard<std::mutex> g(mtx_); board_ = b; hasBoard_ = true; }
            Changed(); break;
        }
        default: LOGW("Unhandled opcode %d", (int)op);
    }
}

// ------------------------------------------------------------------ actions
void Manager::SendChat(const std::string& msg) {
    if (msg.empty()) return;
    if (msg[0] == '/') {
        if (msg.size() == 1) return;
        if (msg == "/ping") { char b[48]; std::snprintf(b, sizeof b, "Latency: %.0f ms", timeSync_.Latency() * 1000); AddSystemMessage(b); return; }
        Send(PacketBuilder(S_Command).Str(msg.substr(1)).Bytes());
    } else {
        if (cfg.joinChat != 1) { AddSystemMessage("Enable chat first (Join chat)"); return; }
        Send(PacketBuilder(S_ChatMessage).Str(msg).Bytes());
    }
}
void Manager::SetJoinChat(bool v) { cfg.joinChat = v ? 1 : 0; SaveConfig(); if (online_) Send(PacketBuilder(S_SetChatter).Bool(v).Bytes()); Changed(); }
void Manager::SetDivision(int d) { cfg.division = d; SaveConfig(); if (online_) Send(PacketBuilder(S_SetDivision).I32(d).Bytes()); Changed(); }
void Manager::RequestLeaderboard(int index) {
    Send(PacketBuilder(S_LeaderboardRequest).I32(index).I32(Division()).Bool(cfg.showEliminated).Bytes());
}

// Same policy as the PC mod: resend every 2 s, 4 tries, stop once the server acknowledged exactly this score.
void Manager::SubmitScore(int index, int score, float percentage) {
    int gen = ++scoreGen_;
    if (scoreThread_.joinable()) scoreThread_.join();
    auto pkt = PacketBuilder(S_ScoreSubmission).Str(SerializeScore(Division(), index, score, percentage)).Bytes();
    scoreThread_ = std::thread([this, gen, pkt, index, score] {
        for (int attempt = 0; attempt < 4 && gen == scoreGen_ && online_; attempt++) {
            client_.Send(pkt);
            for (int t = 0; t < 2000 && gen == scoreGen_; t += 50) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (AcknowledgedScore(index) == score) { LOGI("Score acknowledged (%d)", score); return; }
        }
        LOGE("Failed to submit score for map index %d", index);
    });
}

}  // namespace syn
