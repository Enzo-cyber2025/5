#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "F1Types.h"
#include "F1CFDComponent.generated.h"

/**
 * CFD em tempo real (UE6).
 *
 * O OpenFOAM/CFDOF (FreeCAD, ver ../cfd-opencfd) resolve o escoamento completo
 * offline e entrega Cd/Cl por ângulo de asa; este componente usa esse MAPA a
 * cada tick — mesmo modelo de js/cfd.js do jogo web:
 *   q = ½·ρ·v² · arrasto, downforce por eixo, efeito de esteira (ar sujo atrás
 *   de outro carro reduz o downforce) e penalidade de dano (BeamNG).
 * Com bDrawFlowDebug ligado, desenha linhas de corrente ao redor do carro
 * (desvio pelo corpo, sucção por cima, vórtices da asa traseira).
 */
UCLASS(ClassGroup=(F1), meta=(BlueprintSpawnableComponent))
class F1_3GHZ_API UF1CFDComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UF1CFDComponent();

	/** Calcula o aero instantâneo. SpeedMs = velocidade longitudinal (m/s). */
	UFUNCTION(BlueprintPure, Category = "F1|CFD")
	FF1AeroResult ComputeAero(const FF1VehicleSpec& Spec, float SpeedMs, bool bDRSOpen,
		float YawRate, float SlipAngleRad, float Damage01,
		float CleanAirOverride = -1.f) const;

	/** 0.45..1 — procura carros à frente e mede quanto do ar está limpo. */
	UFUNCTION(BlueprintPure, Category = "F1|CFD")
	float CalculateCleanAirFactor() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|CFD")
	bool bDrawFlowDebug = false;

	/** Último resultado (para HUD/Blueprint). */
	UPROPERTY(BlueprintReadOnly, Category = "F1|CFD")
	FF1AeroResult LastAero;

protected:
	virtual void TickComponent(float DeltaTime, ELevelTick TickType,
		FActorComponentTickFunction* ThisTickFunction) override;

private:
	void DrawStreamlines(float SpeedMs) const;
};
