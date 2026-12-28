#include "FsmInit.h"
#include "FsmActionRegistry.h"
#include "FsmGraph.h"

// In FsmComponent.cpp.
void DekiFsmRegisterGraphHostAdapters();

// Global scope, matching FsmInit.h - see the comment there.
void DekiFsmInitSystem()
{
    DekiFsm::RegisterGraphLoader();
    DekiFsm::RegisterActionLibrary();
    DekiFsm::RegisterGameActions();
    DekiFsmRegisterGraphHostAdapters();
}

void DekiFsmShutdownSystem()
{
}
