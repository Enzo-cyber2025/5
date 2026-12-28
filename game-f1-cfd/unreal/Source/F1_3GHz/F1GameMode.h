#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "F1GameMode.generated.h"

/**
 * GameMode do F1 3GHz (UE6): o pawn padrão é o veículo com física própria.
 * Coloque-o como GameMode Override nos World Settings do mapa montado pelo
 * script Content/Python/build_ue6_project.py (ou rode o script, que já faz).
 */
UCLASS(ClassGroup=(F1))
class F1_3GHZ_API AF1GameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AF1GameMode();
};
