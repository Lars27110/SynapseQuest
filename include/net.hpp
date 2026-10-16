#pragma once
// Time synchronisation and the TCP client (header-only, no game dependencies).
#include "protocol.hpp"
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
