#include "F1_3GHz.h"
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY(LogF1Crew);

void FF1_3GHzModule::StartupModule()
{
	UE_LOG(LogF1Crew, Log, TEXT("F1 3GHz (UE6) carregado — física AC-style, BeamNG soft-body e CFD ao vivo."));
}

void FF1_3GHzModule::ShutdownModule()
{
}

IMPLEMENT_GAME_MODULE(FF1_3GHzModule, F1_3GHz)
