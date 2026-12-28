#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "F1Types.h"
#include "F1VehiclePawn.generated.h"

class UStaticMeshComponent;
class USceneComponent;
class USpringArmComponent;
class UCameraComponent;
class UF1CFDComponent;
class UF1BeamNGComponent;
class AF1TrackActor;

UENUM(BlueprintType)
enum class EF1ControlMode : uint8
{
	Player UMETA(DisplayName = "Jogador"),
	AI UMETA(DisplayName = "IA (segue a spline)")
};

/**
 * Veículo jogável da UE6 — física de condução estilo Assetto Corsa escrita em C++:
 * bicycle model + Pacejka (círculo de tração), transferência de carga, TC/ABS,
 * freio-motor, marchas/rpm, downforce do CFD (UF1CFDComponent) e deformação
 * BeamNG (UF1BeamNGComponent) nas colisões com muro e adversários.
 *
 * Unidades internas de física: m/s (conversão cm apenas na posição do ator).
 * Frente do ator = +X (convenção UE), como a malha importada do Blender.
 */
UCLASS(ClassGroup=(F1))
class F1_3GHZ_API AF1VehiclePawn : public APawn
{
	GENERATED_BODY()

public:
	AF1VehiclePawn();

	/** Malha do carro (atribuir no editor: um dos .glb de blender/exportados). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "F1|Vehicle")
	TObjectPtr<UStaticMeshComponent> CarMesh;

	/** Asa traseira opcional — entorta com o dano BeamNG e abre com o DRS. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	TObjectPtr<UStaticMeshComponent> RearWingMesh;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	TObjectPtr<UF1CFDComponent> CFD;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	TObjectPtr<UF1BeamNGComponent> BeamNG;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Vehicle")
	FF1VehicleSpec Spec;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Control")
	EF1ControlMode ControlMode = EF1ControlMode::Player;

	/** Pista a seguir (IA) / referência de muros (jogador). Se vazio, usa a primeira da cena. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Control")
	TObjectPtr<AF1TrackActor> AssignedTrack;

	/** Habilidade da IA (0.85..1.05) — multiplica os limites de curva. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Control")
	float AISkill = 0.97f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Setup")
	float BrakeBias = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Setup")
	bool bTCEnabled = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Setup")
	bool bABSEnabled = true;

	/** 0=perseguição, 1=capô, 2=cockpit (tecla C no modo Jogador). */
	UPROPERTY(BlueprintReadOnly, Category = "F1|Camera")
	int32 CameraMode = 0;

	UFUNCTION(BlueprintCallable, Category = "F1|Vehicle")
	void SetVehicleSpec(const FF1VehicleSpec& NewSpec);

	UFUNCTION(BlueprintCallable, Category = "F1|Vehicle")
	void ResetToTrack();

	/** Impacto externo (ex.: Blueprint de colisão): deforma a rede BeamNG. */
	UFUNCTION(BlueprintCallable, Category = "F1|Vehicle")
	void ApplyBeamImpact(FVector WorldPoint, FVector WorldDirectionInward, float Strength, float RadiusCm = 140.f);

	UFUNCTION(BlueprintPure, Category = "F1|Vehicle")
	float GetForwardSpeedMs() const { return ForwardSpeedMs; }

	UFUNCTION(BlueprintPure, Category = "F1|Vehicle")
	float GetSpeedKmh() const { return FMath::Abs(ForwardSpeedMs) * 3.6f; }

	UFUNCTION(BlueprintPure, Category = "F1|Vehicle")
	float GetRpmFrac() const { return RpmFrac; }

	UFUNCTION(BlueprintPure, Category = "F1|Vehicle")
	int32 GetGear() const { return CurrentGear; }

	UFUNCTION(BlueprintPure, Category = "F1|Vehicle")
	float GetDamage01() const { return BeamNG ? BeamNG->GetDamage01() : 0.f; }

	UFUNCTION(BlueprintPure, Category = "F1|Vehicle")
	bool IsDRSOpen() const { return bDRSOpen; }

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	// ---- câmeras ----
	UPROPERTY()
	TObjectPtr<USpringArmComponent> SpringArm;
	UPROPERTY()
	TObjectPtr<UCameraComponent> ChaseCamera;
	UPROPERTY()
	TObjectPtr<UCameraComponent> HoodCamera;
	UPROPERTY()
	TObjectPtr<UCameraComponent> CockpitCamera;

	// ---- rodas ----
	UPROPERTY()
	TArray<UStaticMeshComponent*> WheelMeshes; // FL, FR, RL, RR
	UPROPERTY()
	TArray<USceneComponent*> SteerPivots;      // só FL/FR têm pivô útil

	// ---- estado de física ----
	float HeadingRad = 0.f;          // atan2(F.Y,F.X); girar p/ esquerda DECREASE este ângulo
	float ForwardSpeedMs = 0.f;      // u
	float LateralSpeedMs = 0.f;      // v (+ = esquerda)
	float YawRateRadS = 0.f;         // r (+ = esquerda)
	float SteerAngleRad = 0.f;
	float RpmFrac = 0.f;
	int32 CurrentGear = 1;
	bool bDRSOpen = false;
	float AxPrevMs2 = 0.f;
	float LatPrevMs2 = 0.f;
	float BodyPitchDeg = 0.f;
	float BodyRollDeg = 0.f;
	float WheelSpinRad = 0.f;
	float PhysicsAccumulator = 0.f;
	float CleanAirFactor = 1.f;

	// ---- relação com a pista ----
	int32 NearestSampleIdx = 0;
	float LateralRightCm = 0.f;
	float AlongCm = 0.f;
	float PrevArcContCm = 0.f;
	float TotalDistCm = 0.f;         // progresso contínuo (cm) desde a linha de chegada
	int32 LapIndexSnapshot = 0;
	bool bPrevResetKey = false;
	bool bPrevCamKey = false;
	float ImpactCooldown = 0.f;
	float ResetCooldown = 0.f;

	FVector ForwardVec() const;
	FVector RightVec() const;
	FVector LeftVec() const { return -RightVec(); }
	FVector VelocityWorldMs() const;

	FF1DrivingInput ReadPlayerInput();
	FF1DrivingInput ComputeAIInput(float DeltaSeconds);

	void StepPhysics(float Dt, const FF1DrivingInput& Input);
	void UpdateTrackRelation(int32 Window = 40);
	void HandleBarrierCollision(float Dt);
	void HandleVehicleCollisions(float Dt);
	void UpdateWheelVisuals(float Dt);
	void UpdateCameraViews();
	void PositionWheels();
	float TireForce(float SlipAngleRad, float LoadN, float Mu) const;

	static float WrapDelta(float A, float B, float Length);
};
