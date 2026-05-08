#pragma once
#include <string>
#include <vector>
#include <thread>
#include <atomic>

class SynapseClient {
private:
    int socket_fd;
    std::atomic<bool> connected;
    std::thread receiveThread;
    void ReceiveLoop();

public:
    SynapseClient();
    bool Connect(std::string ip, int port);
    void Disconnect();
    void SendPacket(std::vector<char> data);
    bool IsConnected() { return connected; }
};