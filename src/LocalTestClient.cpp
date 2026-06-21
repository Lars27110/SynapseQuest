#include "LocalTestClient.hpp" // Correction du ##include
#include "main.hpp" // Pour pouvoir utiliser getLogger()
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <thread>
#include <string>

namespace Synapse::Test {
    void StartLocalTestListener() {
        std::thread([]() {
            // 1. Création du socket UDP (SOCK_DGRAM)
            int socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
            if (socket_fd < 0) {
                getLogger().error("[TestClient] Échec de la création du socket");
                return;
            }
            
            // 2. Configuration de l'adresse (écoute sur le port 12345)
            sockaddr_in server_addr{};
            server_addr.sin_family = AF_INET;
            server_addr.sin_port = htons(12345);
            server_addr.sin_addr.s_addr = INADDR_ANY;

            // 3. Liaison (Bind) du socket au port
            if (bind(socket_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
                getLogger().error("[TestClient] Échec du bind sur le port 12345");
                close(socket_fd);
                return;
            }
            
            char buffer[1024];
            getLogger().info("[TestClient] Écouteur de test démarré sur le port 12345...");

            // 4. Boucle d'écoute
            while (true) {
                int bytes_received = recvfrom(socket_fd, buffer, sizeof(buffer) - 1, 0, nullptr, nullptr);
                
                if (bytes_received > 0) {
                    buffer[bytes_received] = '\0';
                    std::string message(buffer);
                    
                    // Utilisation du formatage moderne {} de Paper/Fmt au lieu de %s
                    getLogger().info("[TestClient] Événement PC reçu : {}", message);

                    if (message == "TRIGGER_EVENT_VIVIFY") {
                        getLogger().info("[TestClient] Déclenchement de l'effet Vivify !");
                    }
                }
            }
            close(socket_fd);
        }).detach();
    }
}