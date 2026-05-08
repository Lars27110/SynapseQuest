#include "lapiz/shared/zenject/Zenjector.hpp"
#include "paper/shared/View.hpp"

// On enregistre le menu Synapse dans le jeu
void RegisterUI(Lapiz::Zenject::Zenjector* zenjector) {
    // C'est ici qu'on dira à Paper de charger ton fichier .bsml (ou l'équivalent)
    // zenjector->Install<Synapse::UI::MainFlowCoordinator*>(...);
}

extern "C" void load() {
    il2cpp_functions::Init();
    
    // On utilise Lapiz pour injecter le mod dans les menus du jeu
    auto zenjector = Lapiz::Zenject::Zenjector::Get();
    RegisterUI(zenjector);
    
    getLogger().info("Synapse chargé avec Paper sur 1.40.8 !");
}