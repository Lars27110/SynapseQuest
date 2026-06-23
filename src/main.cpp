#include "main.hpp"
#include "lapiz/shared/zenject/Zenjector.hpp"

void RegisterUI(Lapiz::Zenject::Zenjector* zenjector) {
    // Injecte tes interfaces ici plus tard
}

extern "C" void load() {
    il2cpp_functions::Init();
    
    auto zenjector = Lapiz::Zenject::Zenjector::Get({MOD_ID, VERSION, 0});
    RegisterUI(zenjector);
    
    getLogger().info("Synapse chargé avec Paper sur 1.40.8 !");
}