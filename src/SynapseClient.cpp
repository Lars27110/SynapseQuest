#include "SynapseClient.hpp"
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "main.hpp"

SynapseClient::SynapseClient() : socket_fd(-1), connected(false) {}

bool SynapseClient::Connect(std::string ip, int port) {
    socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (socket_fd < 0) return false;

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    inet_pton(AF_INET, ip.c_str(), &server_addr.sin_addr);

    if (connect(socket_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        return false;
    }

    connected = true;
    // On lance la réception dans un thread séparé pour ne pas faire ramer le jeu
    receiveThread = std::thread(&SynapseClient::ReceiveLoop, this);
    return true;
}

void SynapseClient::ReceiveLoop() {
    char buffer[16384]; // MAXIMUM_MESSAGE_LENGTH du code C#
    while (connected) {
        int bytesRead = recv(socket_fd, buffer, sizeof(buffer), 0);
        if (bytesRead <= 0) {
            connected = false;
            break;
        }
        // TODO: Ici, on ajoutera le "PacketHandler" pour interpréter les messages du serveur
        getLogger().info("Message reçu du serveur Synapse !");
    }
}

void SynapseClient::SendPacket(std::vector<char> data) {
    if (connected) {
        send(socket_fd, data.data(), data.size(), 0);
    }
}

void SynapseClient::Disconnect() {
    connected = false;
    if (socket_fd != -1) close(socket_fd);
    if (receiveThread.joinable()) receiveThread.join();
}