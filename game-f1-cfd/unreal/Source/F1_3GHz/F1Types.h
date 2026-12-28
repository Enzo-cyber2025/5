#pragma once

#include "CoreMinimal.h"
#include "F1Types.generated.h"

/**
 * F1 3GHz — tipos compartilhados (UE6).
 * Mesmos dados de js/data.js / js/cfd.js do jogo web: a física, o CFD e o
 * BeamNG da versão Unreal leem exatamente esta estrutura.
 */

/** Especificações de um carro real (preencher por Blueprint/editor ou pelo script Python). */
USTRUCT(BlueprintType)
struct FF1VehicleSpec
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	FString DisplayName = TEXT("Ferrari SF-25");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	FString TeamName = TEXT("Scuderia Ferrari");

	/** Potência total (cv, combustão + híbrido) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float PowerHp = 1020.f;

	/** Massa total com piloto (kg) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float MassKg = 798.f;

	/** Velocidade máxima (km/h) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float TopSpeedKmh = 352.f;

	/** Freio máximo (g, em alta com downforce) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float BrakeG = 5.2f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float WheelbaseM = 3.60f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float WidthM = 2.00f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float LengthM = 5.63f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	float HeightM = 0.95f;

	/** RWD / FWD / AWD (AWD = 0.42 na frente) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	FName Driven = TEXT("RWD");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	int32 GearCount = 8;

	// ---- Aerodinâmica (mapa CFDOF/OpenFOAM, ver cfd-opencfd/) ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	float CdBase = 0.92f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	float ClFront = 1.15f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	float ClRear = 2.55f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	float WingRearAngleDeg = 38.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	bool bHasDRS = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	bool bHasPushToPass = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	bool bHybridERS = true;

	/** Ângulo ajustado manualmente no setup (graus, somado à asa) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Aero (CFD)")
	float WingAngleAdjustDeg = 0.f;
};

/** Entrada de pilotagem (jogador ou IA preenchem a mesma estrutura). */
USTRUCT(BlueprintType)
struct FF1DrivingInput
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, Category = "F1|Input")
	float Throttle = 0.f; // 0..1

	UPROPERTY(BlueprintReadWrite, Category = "F1|Input")
	float Brake = 0.f; // 0..1

	/** -1 (direita) .. +1 (esquerda) */
	UPROPERTY(BlueprintReadWrite, Category = "F1|Input")
	float Steer = 0.f;

	UPROPERTY(BlueprintReadWrite, Category = "F1|Input")
	bool bHandbrake = false;

	UPROPERTY(BlueprintReadWrite, Category = "F1|Input")
	bool bDRS = false;
};

/** Resultado do CFD rápido (computeAero de js/cfd.js, em C++). */
USTRUCT(BlueprintType)
struct FF1AeroResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "F1|Aero")
	float DragN = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "F1|Aero")
	float DownforceFrontN = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "F1|Aero")
	float DownforceRearN = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "F1|Aero")
	float CdEffective = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "F1|Aero")
	float DynamicPressurePa = 0.f;

	/** 0.45..1 — quanto do ar está limpo (esteira reduz) */
	UPROPERTY(BlueprintReadOnly, Category = "F1|Aero")
	float CleanAirFactor = 1.f;
};
