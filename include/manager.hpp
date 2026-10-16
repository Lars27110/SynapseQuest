#pragma once
// Connection + state manager (port of NetworkManager / ListingManager / TimeSyncManager / MessageManager).
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "config.hpp"
#include "models.hpp"
#include "net.hpp"
#include "protocol.hpp"

namespace syn {

enum class Conn { Idle, FetchingListing, NoEvent, Connecting, Authenticating, Online, Failed };

// Copy of everything the UI needs, taken under the lock.
struct Snapshot {
    Conn conn = Conn::Idle; int retry = 0; std::string error;
    bool hasListing = false; Listing listing;
    Status status;
    int chatters = 0, total = 0;
    std::vector<ChatLine> chat;
    Leaderboard board; bool hasBoard = false;
    float latencyMs = 0, syncTime = 0; bool synced = false;
};

class Manager {
public:
    static Manager& I();

    // ---- observers (invoked from ANY thread; marshal to main thread if you touch Unity)
    std::function<void()> onChanged;                              // any state change
    std::function<void(int index, const Map&)> onMapUpdated;      // play index changed
    std::function<void(const std::string& reason)> onDisconnected;
    std::function<void()> onStopLevel;                            // host asked us to stop the level
    std::function<void()> onEliminated;

    // ---- listing / connection
    void FetchListing(std::function<void(bool found)> cb = nullptr);   // main thread
    void Connect();
    void Disconnect(DisconnectCode code = D_DisconnectedByUser, bool notifyServer = true);
    bool Online() const { return online_; }

    // ---- actions
    void SendChat(const std::string& msg);
    void SetJoinChat(bool v);
    void SetDivision(int d);
    void RequestLeaderboard(int index);
    void SubmitScore(int index, int score, float percentage);
    void AddSystemMessage(const std::string& text, bool priority = false);
    int AcknowledgedScore(int index);                             // -1 if none

    Snapshot Take();
    float SyncTime() { return timeSync_.SyncTime(); }
    bool Synced() const { return timeSync_.Synced(); }
    int Division() const { return cfg.division >= 0 ? cfg.division : 0; }
    Listing CurrentListing();
    Status CurrentStatus();
    static std::string GameVersion();

private:
    Manager() = default;
    void Changed() { if (onChanged) onChanged(); }
    void SetState(Conn c, const std::string& err = "");
    void Send(const std::vector<uint8_t>& d);
    void OnNet(NetClient::Ev ev, int retry, uint8_t op, const uint8_t* data, size_t len);
    void OnPacket(uint8_t op, PacketReader r);
    void SubmitAuth();
    void StopAuthThread();
    void HandleStatus(const std::string& json);

    std::mutex mtx_;
    Conn conn_ = Conn::Idle; int retry_ = 0; std::string error_;
    Listing listing_; bool hasListing_ = false;
    Status status_; Leaderboard board_; bool hasBoard_ = false;
    int chatters_ = 0, total_ = 0;
    std::deque<ChatLine> chat_;
    std::map<int, int> acked_;
    std::vector<std::vector<uint8_t>> queued_;

    NetClient client_; TimeSync timeSync_;
    std::atomic<bool> authenticated_{false}, online_{false};
    std::thread authThread_; std::mutex authMtx_; std::condition_variable authCv_; std::atomic<bool> authStop_{false};
    std::thread scoreThread_; std::atomic<int> scoreGen_{0};
};

}  // namespace syn
