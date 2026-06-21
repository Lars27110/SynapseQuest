cmake_minimum_required(VERSION 3.24)

# 1. Définition du nom du projet (récupéré depuis ton qpm.json)
project(SynapseQuest CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Options de compilation indispensables pour le NDK Android et le Quest
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fms-extensions -fomit-frame-pointer -ffunction-sections -fdata-sections")

# 2. Inclusion des scripts de build de QPM / QuestModding
# C'est ce qui gère automatiquement le NDK, Paper, Lapiz, etc.
include(cmake/targets/quest.cmake)

# 3. Liste de TOUS tes fichiers de code (.cpp)
# C'est ici qu'on déclare main, ton vrai client, et ton client de TEST local.
set(RESRC
    src/main.cpp
    src/SynapseClient.cpp
    src/LocalTestClient.cpp # <-- Ton fichier de test local est bien là !
)

# 4. Création du mod (le fichier .so final)
add_library(${COMPILE_ID} SHARED ${RESRC})

# 5. Inclusion des dossiers contenant tes headers (.hpp)
target_include_directories(${COMPILE_ID} PRIVATE 
    include
    src
)

# 6. Liaison avec les dépendances (Paper, Lapiz, BS-Hook, etc.)
target_link_libraries(${COMPILE_ID} PRIVATE
    ${LINK_LIBRARIES}
)

# <-- Plus rien ici ! La ligne problématique est supprimée.