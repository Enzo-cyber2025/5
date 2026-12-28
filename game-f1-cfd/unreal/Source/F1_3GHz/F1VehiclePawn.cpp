#include "F1VehiclePawn.h"

#include "F1BeamNGComponent.h"
#include "F1CFDComponent.h"
#include "F1TrackActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputCoreTypes.h"
#include "CollisionQueryParams.h"

static const float F1FixedDt = 1.f / 240.f; // passo fixo (alvo "3 GHz": substeps curtos)
static const float F1Gravity = 9.81f;

AF1VehiclePawn::AF1VehiclePawn()
{
	PrimaryActorTick.bCanEverTick = true;

	CarMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("CarMesh"));
	RootComponent = CarMesh;
	CarMesh->SetMobility(EComponentMobility::Movable);
	CarMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision); // movimento é nosso (cinemático)

	CFD = CreateDefaultSubobject<UF1CFDComponent>(TEXT("CFD"));
	BeamNG = CreateDefaultSubobject<UF1BeamNGComponent>(TEXT("BeamNG"));

	// Câmera de perseguição (SpringArm) + capô + cockpit
	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(CarMesh);
	SpringArm->TargetArmLength = 950.f;
	SpringArm->SocketOffset = FVector(0.f, 0.f, 220.f);
	SpringArm->bEnableCameraLag = true;
	SpringArm->CameraLagSpeed = 6.f;
	SpringArm->bUsePawnControlRotation = false;
	SpringArm->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	ChaseCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("ChaseCamera"));
	ChaseCamera->SetupAttachment(SpringArm, TEXT("SpringArmSocket"));
	HoodCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("HoodCamera"));
	HoodCamera->SetupAttachment(CarMesh);
	CockpitCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("CockpitCamera"));
	CockpitCamera->SetupAttachment(CarMesh);
	ChaseCamera->SetActive(true);
	HoodCamera->SetActive(false);
	CockpitCamera->SetActive(false);

	// Rodas (pivôs de direção na frente; atribuir malhas de pneu no editor se quiser)
	for (int32 i = 0; i < 4; ++i)
	{
		const bool bFront = i < 2;
		USceneComponent* Pivot = CreateDefaultSubobject<USceneComponent>(
			bFront ? (i == 0 ? TEXT("SteerFL") : TEXT("SteerFR"))
				   : (i == 2 ? TEXT("RearRL") : TEXT("RearRR")));
		Pivot->SetupAttachment(CarMesh);
		Pivot->SetMobility(EComponentMobility::Movable);
		SteerPivots.Add(Pivot);

		UStaticMeshComponent* Wheel = CreateDefaultSubobject<UStaticMeshComponent>(
			FString::Printf(TEXT("Wheel%d"), i));
		Wheel->SetupAttachment(Pivot);
		Wheel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Wheel->SetCastShadow(true);
		WheelMeshes.Add(Wheel);
	}
}

FVector AF1VehiclePawn::ForwardVec() const
{
	return FVector(FMath::Cos(HeadingRad), FMath::Sin(HeadingRad), 0.f);
}

FVector AF1VehiclePawn::RightVec() const
{
	const FVector F = ForwardVec();
	return FVector(-F.Y, F.X, 0.f);
}

FVector AF1VehiclePawn::VelocityWorldMs() const
{
	return ForwardVec() * ForwardSpeedMs + LeftVec() * LateralSpeedMs;
}

float AF1VehiclePawn::WrapDelta(float A, float B, float Length)
{
	if (Length <= 0.f) return 0.f;
	float D = A - B;
	while (D > Length * 0.5f) D -= Length;
	while (D < -Length * 0.5f) D += Length;
	return D;
}

float AF1VehiclePawn::TireForce(float SlipAngleRad, float LoadN, float Mu) const
{
	const float Cap = FMath::Max(1.f, Mu * LoadN);
	const float Lin = -17.f * LoadN * SlipAngleRad; // Pacejka simplificado (satura suave)
	return Cap * FMath::Tanh(Lin / Cap);
}

void AF1VehiclePawn::PositionWheels()
{
	const float WheelbaseCm = Spec.WheelbaseM * 100.f;
	const float TrackHalfCm = Spec.WidthM * 50.f - 8.f;
	const float WheelRadiusCm = 36.f;
	// Ordem: FL, FR, RL, RR (UE: +Y = direita do carro)
	const FVector Pos[4] = {
		FVector(WheelbaseCm * 0.5f, -TrackHalfCm, WheelRadiusCm),
		FVector(WheelbaseCm * 0.5f, TrackHalfCm, WheelRadiusCm),
		FVector(-WheelbaseCm * 0.5f, -TrackHalfCm, WheelRadiusCm),
		FVector(-WheelbaseCm * 0.5f, TrackHalfCm, WheelRadiusCm)
	};
	for (int32 i = 0; i < 4 && SteerPivots.IsValidIndex(i); ++i)
	{
		SteerPivots[i]->SetRelativeLocation(Pos[i]);
		if (WheelMeshes.IsValidIndex(i))
		{
			WheelMeshes[i]->SetRelativeLocation(FVector::ZeroVector);
			WheelMeshes[i]->SetRelativeRotation(FRotator::ZeroRotator);
		}
	}
}

void AF1VehiclePawn::SetVehicleSpec(const FF1VehicleSpec& NewSpec)
{
	Spec = NewSpec;
	PositionWheels();
	if (BeamNG)
	{
		BeamNG->GenerateGrid(Spec.LengthM * 100.f, Spec.WidthM * 100.f, Spec.HeightM * 88.f);
	}
}

void AF1VehiclePawn::BeginPlay()
{
	Super::BeginPlay();

	if (!AssignedTrack)
	{
		for (TActorIterator<AF1TrackActor> It(GetWorld()); It; ++It)
		{
			AssignedTrack = *It;
			break;
		}
	}

	HeadingRad = FMath::DegreesToRadians(GetActorRotation().Yaw);
	PositionWheels();
	if (BeamNG && BeamNG->GetNodeCount() == 0)
	{
		BeamNG->GenerateGrid(Spec.LengthM * 100.f, Spec.WidthM * 100.f, Spec.HeightM * 88.f);
	}

	if (AssignedTrack)
	{
		UpdateTrackRelation(FMath::Max(1, AssignedTrack->GetSamples().Num()));
		const TArray<FF1TrackSample>& Samples = AssignedTrack->GetSamples();
		if (Samples.IsValidIndex(NearestSampleIdx))
		{
			PrevArcContCm = Samples[NearestSampleIdx].DistanceAlongCm + AlongCm;
			TotalDistCm = PrevArcContCm;
		}
	}
	UpdateCameraViews();
}

void AF1VehiclePawn::UpdateCameraViews()
{
	if (ChaseCamera) ChaseCamera->SetActive(CameraMode == 0);
	if (HoodCamera) HoodCamera->SetActive(CameraMode == 1);
	if (CockpitCamera) CockpitCamera->SetActive(CameraMode == 2);

	if (HoodCamera)
	{
		HoodCamera->SetRelativeLocation(FVector(Spec.LengthM * 30.f, 0.f, Spec.HeightM * 78.f));
		HoodCamera->SetRelativeRotation(FRotator(-4.f, 0.f, 0.f));
	}
	if (CockpitCamera)
	{
		CockpitCamera->SetRelativeLocation(FVector(10.f, 0.f, Spec.HeightM * 84.f));
		CockpitCamera->SetRelativeRotation(FRotator(-2.f, 0.f, 0.f));
	}
	if (SpringArm)
	{
		SpringArm->TargetArmLength = Spec.LengthM * 150.f + 300.f;
	}
}

FF1DrivingInput AF1VehiclePawn::ReadPlayerInput()
{
	FF1DrivingInput In;
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return In;
	}
	auto Pressed = [PC](const FKey& Key) { return PC->IsInputKeyPressed(Key); };

	if (Pressed(EKeys::W) || Pressed(EKeys::UpArrow)) In.Throttle = 1.f;
	if (Pressed(EKeys::S) || Pressed(EKeys::DownArrow)) In.Brake = 1.f;
	if (Pressed(EKeys::A) || Pressed(EKeys::LeftArrow)) In.Steer += 1.f;
	if (Pressed(EKeys::D) || Pressed(EKeys::RightArrow)) In.Steer -= 1.f;
	In.bHandbrake = Pressed(EKeys::SpaceBar);
	In.bDRS = Pressed(EKeys::E);

	const bool bCam = Pressed(EKeys::C);
	if (bCam && !bPrevCamKey)
	{
		CameraMode = (CameraMode + 1) % 3;
		UpdateCameraViews();
	}
	bPrevCamKey = bCam;

	const bool bReset = Pressed(EKeys::R);
	if (bReset && !bPrevResetKey && ResetCooldown <= 0.f)
	{
		ResetCooldown = 0.6f;
		ResetToTrack();
	}
	bPrevResetKey = bReset;
	return In;
}

FF1DrivingInput AF1VehiclePawn::ComputeAIInput(float DeltaSeconds)
{
	FF1DrivingInput In;
	if (!AssignedTrack)
	{
		return In;
	}
	const float TopCmS = Spec.TopSpeedKmh / 3.6f * 100.f;
	const float BrakeDecelCmS2 = Spec.BrakeG * 981.f * 0.55f;
	const float LatScale = FMath::Clamp(0.55f + (Spec.ClFront + Spec.ClRear) * 0.22f, 0.55f, 1.35f);
	const float LimitScale = FMath::Sqrt(LatScale) * AISkill;

	float TargetCmS = TopCmS;
	bool bStraight = true;
	for (float Ahead = 0.f; Ahead <= 6000.f; Ahead += 400.f)
	{
		FF1TrackSample S;
		if (!AssignedTrack->GetSampleAtDistance(TotalDistCm + Ahead, S))
		{
			continue;
		}
		const float Limit = S.SpeedLimitCmS * LimitScale;
		const float Allowed = FMath::Sqrt(Limit * Limit + 2.f * BrakeDecelCmS2 * Ahead);
		TargetCmS = FMath::Min(TargetCmS, Allowed);
		if (Ahead > 1500.f && Limit < TopCmS * 0.85f)
		{
			bStraight = false;
		}
	}

	// Ponto alvo sobre a linha ideal (+ desvio para ultrapassar)
	FF1TrackSample Aim;
	const float AimDist = FMath::Clamp(FMath::Abs(ForwardSpeedMs) * 100.f * 0.9f, 900.f, 5000.f);
	float DesiredRightCm = 0.f;
	if (AssignedTrack->GetSampleAtDistance(TotalDistCm + AimDist, Aim))
	{
		DesiredRightCm = Aim.RaceOffsetCm * 0.72f;
	}

	const FVector Fwd = ForwardVec();
	const FVector Right = RightVec();
	for (TActorIterator<AF1VehiclePawn> It(GetWorld()); It; ++It)
	{
		AF1VehiclePawn* Other = *It;
		if (!Other || Other == this)
		{
			continue;
		}
		const FVector Rel = Other->GetActorLocation() - GetActorLocation();
		const float AheadCm = FVector::DotProduct(Rel, Fwd);
		const float RightCm = FVector::DotProduct(Rel, Right);
		if (AheadCm > 0.f && AheadCm < 2200.f && FMath::Abs(RightCm) < 260.f)
		{
			DesiredRightCm += (RightCm > DesiredRightCm) ? -300.f : 300.f;
			TargetCmS = FMath::Min(TargetCmS, FMath::Abs(Other->ForwardSpeedMs) * 100.f * 1.02f);
			if (FMath::Abs(RightCm - DesiredRightCm) < 220.f)
			{
				TargetCmS = FMath::Min(TargetCmS, FMath::Abs(Other->ForwardSpeedMs) * 100.f * 0.97f);
			}
		}
	}

	if (Aim.Location != FVector::ZeroVector)
	{
		const FVector AimRight = FVector(-Aim.Tangent.Y, Aim.Tangent.X, 0.f).GetSafeNormal();
		const FVector AimPoint = Aim.Location + AimRight * DesiredRightCm;
		const FVector Rel = AimPoint - GetActorLocation();
		const float FwdDist = FVector::DotProduct(Rel, Fwd);
		const float RightDist = FVector::DotProduct(Rel, Right);
		// +Steer = esquerda; direita positiva no UE ⇒ esquerda = −RightDist
		In.Steer = FMath::Clamp(FMath::Atan2(-RightDist, FMath::Max(FwdDist, 1.f)) * 1.7f, -1.f, 1.f);
	}

	const float TargetMs = TargetCmS / 100.f;
	In.Throttle = (ForwardSpeedMs < TargetMs * 0.98f) ? 1.f : 0.f;
	In.Brake = (ForwardSpeedMs > TargetMs + 3.f) ? FMath::Clamp((ForwardSpeedMs - TargetMs) / 8.f, 0.f, 1.f) : 0.f;
	In.bDRS = bStraight && Spec.bHasDRS && ForwardSpeedMs > 30.f;
	In.bHandbrake = false;
	return In;
}

void AF1VehiclePawn::UpdateTrackRelation(int32 Window)
{
	if (!AssignedTrack)
	{
		return;
	}
	const int32 N = AssignedTrack->GetSamples().Num();
	if (N == 0)
	{
		return;
	}
	int32 Idx = NearestSampleIdx;
	float Lat = 0.f, Along = 0.f;
	if (AssignedTrack->FindNearestSample(GetActorLocation(), NearestSampleIdx, Window, Idx, Lat, Along))
	{
		NearestSampleIdx = Idx;
		LateralRightCm = Lat;
		AlongCm = Along;
		const FF1TrackSample& S = AssignedTrack->GetSamples()[Idx];
		const float Cont = S.DistanceAlongCm + Along;
		const float Len = AssignedTrack->GetTrackLengthCm();
		TotalDistCm += WrapDelta(Cont, PrevArcContCm, Len);
		PrevArcContCm = Cont;
		LapIndexSnapshot = (Len > 0.f) ? (int32)FMath::Floor(TotalDistCm / Len) : 0;
	}
}

void AF1VehiclePawn::StepPhysics(float Dt, const FF1DrivingInput& Input)
{
	const float Mass = FMath::Max(1.f, Spec.MassKg);
	const float WB = FMath::Max(0.1f, Spec.WheelbaseM);
	const float A = WB * 0.58f; // CG → eixo dianteiro
	const float B = WB * 0.42f; // CG → eixo traseiro

	UpdateTrackRelation(34);
	const float HalfWidthCm = AssignedTrack ? AssignedTrack->TrackWidthCm * 0.5f : 650.f;
	const float LatAbsCm = FMath::Abs(LateralRightCm);
	float SurfaceMu = 1.f;
	bool bOnGrass = false;
	if (LatAbsCm > HalfWidthCm + 115.f)
	{
		SurfaceMu = 0.48f;
		bOnGrass = true;
	}
	else if (LatAbsCm > HalfWidthCm)
	{
		SurfaceMu = 0.92f; // zebra
	}
	const float Mu = SurfaceMu;

	// --- marchas / rpm ---
	const float TopMs = Spec.TopSpeedKmh / 3.6f;
	auto GearTop = [this, TopMs](int32 GearIndex0) -> float {
		if (GearIndex0 >= Spec.GearCount - 1) return TopMs;
		const float T = (Spec.GearCount <= 1) ? 0.f : (float)GearIndex0 / (float)(Spec.GearCount - 1);
		return TopMs * (0.30f + 0.70f * FMath::Pow(T, 1.25f));
	};
	const float SpeedAbs = FMath::Abs(ForwardSpeedMs);
	int32 Gear = 1;
	if (ForwardSpeedMs < -0.5f)
	{
		Gear = 0; // R
	}
	else if (SpeedAbs >= 0.4f)
	{
		for (int32 i = 0; i < Spec.GearCount; ++i)
		{
			if (SpeedAbs > GearTop(i)) Gear = i + 2;
		}
		Gear = FMath::Clamp(Gear, 1, Spec.GearCount);
	}
	CurrentGear = Gear;
	float RpmTarget;
	if (Gear == 0)
	{
		RpmTarget = 0.35f + 0.4f * Input.Brake;
	}
	else
	{
		const float Hi = GearTop(Gear - 1);
		const float Lo = (Gear > 1 ? GearTop(Gear - 2) : 2.5f) * 0.62f;
		RpmTarget = 0.42f + 0.58f * FMath::Clamp((SpeedAbs - Lo) / FMath::Max(1.f, Hi - Lo), 0.f, 1.f);
	}
	RpmFrac = FMath::Lerp(RpmFrac, RpmTarget, 1.f - FMath::Exp(-Dt * 14.f));

	// --- direção (relação velocidade-dependente) ---
	const float MaxSteer = ((Spec.ClFront + Spec.ClRear) > 3.f ? 0.52f : 0.62f) / (1.f + SpeedAbs / 55.f);
	const float SteerTarget = Input.Steer * MaxSteer;
	SteerAngleRad += FMath::Clamp(SteerTarget - SteerAngleRad, -4.5f * Dt, 4.5f * Dt);
	const float SteerEff = SteerAngleRad * (ForwardSpeedMs < -0.5f ? -1.f : 1.f);

	bDRSOpen = Input.bDRS && Spec.bHasDRS && SpeedAbs > 12.f;

	// --- aerodinâmica / CFD ---
	const float Damage = BeamNG ? BeamNG->GetDamage01() : 0.f;
	FF1AeroResult Aero;
	if (CFD)
	{
		Aero = CFD->ComputeAero(Spec, ForwardSpeedMs, bDRSOpen, YawRateRadS,
			LateralSpeedMs / FMath::Max(6.f, SpeedAbs), Damage, CleanAirFactor);
		CFD->LastAero = Aero;
	}
	else
	{
		Aero.DragN = 0.5f * 1.225f * ForwardSpeedMs * ForwardSpeedMs * Spec.CdBase * Spec.WidthM * Spec.HeightM * 0.8f;
	}
	// cargas por eixo: estática + transferência longitudinal + downforce
	const float LongTransfer = Mass * AxPrevMs2 * (Spec.HeightM > 1.05f ? 0.46f : 0.28f) / WB;
	const float FzF = FMath::Max(900.f, Mass * F1Gravity * (B / WB) - LongTransfer + Aero.DownforceFrontN);
	const float FzR = FMath::Max(900.f, Mass * F1Gravity * (A / WB) + LongTransfer + Aero.DownforceRearN);

	// --- forças longitudinais pedidas ---
	const bool bReversing = Input.Brake > 0.01f && ForwardSpeedMs < 0.6f;
	float EngineForce = 0.f;
	if (Gear > 0 && Input.Throttle > 0.f)
	{
		const float PowerW = Spec.PowerHp * 745.f * 0.84f;
		const float GearFactor = FMath::Lerp(1.30f, 0.80f, (float)(Gear - 1) / FMath::Max(1, Spec.GearCount - 1));
		EngineForce = Input.Throttle * PowerW * GearFactor / FMath::Max(4.f, SpeedAbs);
		if (Spec.bHybridERS && Input.Throttle > 0.5f && SpeedAbs > 25.f) EngineForce *= 1.10f;
		if (Spec.bHasPushToPass && Input.bDRS) EngineForce *= 1.16f;
		EngineForce *= (1.f - FMath::Pow(FMath::Clamp(SpeedAbs / TopMs, 0.f, 1.f), 6.f) * 0.18f);
		EngineForce *= (1.f + Spec.WingAngleAdjustDeg * 0.004f);
	}
	float BrakeForce = 0.f;
	if (Input.Brake > 0.01f && !bReversing)
	{
		BrakeForce = Input.Brake * Mass * Spec.BrakeG * F1Gravity * (0.42f + 0.58f * FMath::Min(1.f, SpeedAbs / 65.f));
	}
	const float DriveFrontShare = (Spec.Driven == TEXT("AWD")) ? 0.42f : 0.f;
	float FxF = EngineForce * DriveFrontShare - BrakeForce * BrakeBias;
	float FxR = EngineForce * (1.f - DriveFrontShare) - BrakeForce * (1.f - BrakeBias);
	if (bReversing)
	{
		const float RevF = Input.Brake * Mass * F1Gravity * 0.32f;
		FxF = -RevF * DriveFrontShare;
		FxR = -RevF * (1.f - DriveFrontShare);
	}
	if (Input.bHandbrake)
	{
		FxR -= FMath::Sign(ForwardSpeedMs == 0.f ? 1.f : ForwardSpeedMs) * Mass * F1Gravity * 0.4f;
	}
	if (Input.Throttle < 0.03f && !bReversing && SpeedAbs > 1.f)
	{
		FxR -= FMath::Sign(ForwardSpeedMs) * Mass * 0.8f; // freio-motor
	}

	// --- forças laterais Pacejka ---
	const float Denom = FMath::Max(2.5f, SpeedAbs);
	const float AlphaF = FMath::Atan2(LateralSpeedMs + A * YawRateRadS, Denom) - SteerEff;
	const float AlphaR = FMath::Atan2(LateralSpeedMs - B * YawRateRadS, Denom);
	float Fyf = TireForce(AlphaF, FzF, Mu);
	float Fyr = TireForce(AlphaR, FzR, Mu);
	if (Input.bHandbrake) Fyr *= 0.18f;

	// --- círculo de tração + TC/ABS ---
	const float CapF = Mu * FzF;
	const float CapR = Mu * FzR;
	if (bTCEnabled && FxR > 0.f)
	{
		const float Remain = FMath::Sqrt(FMath::Max(0.f, CapR * CapR - Fyr * Fyr));
		if (FxR > Remain) FxR = Remain;
	}
	const float TimeNow = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	auto AbsLimit = [&](float& Fx, float Fy, float Cap, float Phase) {
		const float Remain = FMath::Sqrt(FMath::Max(0.f, Cap * Cap - Fy * Fy));
		const float Demand = FMath::Abs(Fx);
		if (Demand > Remain && Demand > 1.f)
		{
			const float Mod = (0.72f + 0.20f * FMath::Sin(TimeNow * 36.f + Phase)) * (Remain / Demand);
			Fx *= Mod;
		}
	};
	if (bABSEnabled && BrakeForce > 0.f)
	{
		AbsLimit(FxF, Fyf, CapF, 0.f);
		AbsLimit(FxR, Fyr, CapR, 1.7f);
	}
	auto CircleClamp = [](float& Fx, float& Fy, float Cap) {
		const float Mag = FMath::Sqrt(Fx * Fx + Fy * Fy);
		if (Mag > Cap && Mag > 0.f)
		{
			const float S = Cap / Mag;
			Fx *= S; Fy *= S;
		}
	};
	CircleClamp(FxF, Fyf, CapF);
	CircleClamp(FxR, Fyr, CapR);

	// --- arrasto / rolamento / grama ---
	const float DragForce = Aero.DragN * FMath::Sign(ForwardSpeedMs);
	const float RollForce = FMath::Sign(ForwardSpeedMs) * Mass * F1Gravity * 0.012f * (bOnGrass ? 4.f : 1.f);
	const float GrassForce = bOnGrass ? -FMath::Sign(ForwardSpeedMs) * Mass * 0.55f * 3.2f : 0.f;
	const float Fx = FxF + FxR - DragForce - RollForce + GrassForce;
	const float Fy = Fyf + Fyr;

	// --- integra no referencial girante ---
	const float Iz = Mass * WB * WB * 0.115f;
	const float UDOT = Fx / Mass + LateralSpeedMs * YawRateRadS;
	const float VDot = Fy / Mass - ForwardSpeedMs * YawRateRadS;
	const float RDOT = (A * Fyf - B * Fyr) / Iz;
	float U2 = ForwardSpeedMs + UDOT * Dt;
	float V2 = LateralSpeedMs + VDot * Dt;
	float R2 = FMath::Clamp(YawRateRadS + RDOT * Dt, -2.6f, 2.6f);
	if (SpeedAbs < 0.35f && Input.Throttle < 0.03f && !bReversing)
	{
		U2 *= 0.6f; V2 *= 0.6f; R2 *= 0.5f;
	}
	ForwardSpeedMs = U2;
	LateralSpeedMs = V2;
	YawRateRadS = R2;
	AxPrevMs2 = FMath::Lerp(AxPrevMs2, UDOT, 1.f - FMath::Exp(-Dt * 8.f));
	LatPrevMs2 = FMath::Lerp(LatPrevMs2, VDot, 1.f - FMath::Exp(-Dt * 8.f));

	HeadingRad -= YawRateRadS * Dt; // +r = esquerda ⇒ atan2(F) diminui
	const FVector VelWorld = VelocityWorldMs();
	FVector NewLoc = GetActorLocation() + VelWorld * 100.f * Dt;

	// carroceria: picada ao acelerar / rotação lateral
	BodyPitchDeg = FMath::Lerp(BodyPitchDeg, FMath::Clamp(AxPrevMs2 * 0.26f, -2.6f, 3.4f), 1.f - FMath::Exp(-Dt * 9.f));
	BodyRollDeg = FMath::Lerp(BodyRollDeg, FMath::Clamp(-LatPrevMs2 * 0.22f, -2.9f, 2.9f), 1.f - FMath::Exp(-Dt * 9.f));
	SetActorLocation(NewLoc, false, nullptr, ETeleportType::None);
	SetActorRotation(FRotator(BodyPitchDeg, FMath::RadiansToDegrees(HeadingRad), BodyRollDeg), ETeleportType::None);

	// altura pelo terreno (trace para baixo)
	if (GetWorld())
	{
		const FVector Start = GetActorLocation() + FVector(0.f, 0.f, 300.f);
		const FVector End = GetActorLocation() + FVector(0.f, 0.f, -1500.f);
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(F1GroundTrace), false, this);
		if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
		{
			FVector Loc2 = GetActorLocation();
			Loc2.Z = Hit.Location.Z + Spec.HeightM * 8.f;
			SetActorLocation(Loc2, false, nullptr, ETeleportType::None);
		}
	}

	UpdateTrackRelation(20);
	HandleBarrierCollision(Dt);
	HandleVehicleCollisions(Dt);
}

void AF1VehiclePawn::HandleBarrierCollision(float Dt)
{
	if (!AssignedTrack || !BeamNG)
	{
		return;
	}
	const TArray<FF1TrackSample>& Samples = AssignedTrack->GetSamples();
	if (!Samples.IsValidIndex(NearestSampleIdx))
	{
		return;
	}
	const float HalfCm = AssignedTrack->TrackWidthCm * 0.5f;
	const float WallCm = HalfCm + 235.f;
	if (FMath::Abs(LateralRightCm) <= WallCm)
	{
		return;
	}
	const FF1TrackSample& S = Samples[NearestSampleIdx];
	const FVector Right = FVector(-S.Tangent.Y, S.Tangent.X, 0.f).GetSafeNormal();
	const float Sign = FMath::Sign(LateralRightCm);
	FVector NewLoc = S.Location + Right * (Sign * WallCm) + S.Tangent * AlongCm;
	NewLoc.Z = GetActorLocation().Z;
	SetActorLocation(NewLoc, false, nullptr, ETeleportType::None);

	FVector Vel = VelocityWorldMs();
	const FVector NOut = Right * Sign;
	const float Vn = FVector::DotProduct(Vel, NOut);
	if (Vn > 0.f)
	{
		Vel += NOut * (-Vn * 1.30f);
		Vel *= 0.86f;
		ForwardSpeedMs = FVector::DotProduct(Vel, ForwardVec());
		LateralSpeedMs = FVector::DotProduct(Vel, LeftVec());

		if (ImpactCooldown <= 0.f)
		{
			ImpactCooldown = 0.25f;
			const FVector InwardWorld = -NOut;
			FVector LocalDir(FVector::DotProduct(InwardWorld, ForwardVec()),
				FVector::DotProduct(InwardWorld, RightVec()), 0.15f);
			LocalDir.Normalize();
			const FVector ContactWorld = NewLoc + ForwardVec() * (Spec.LengthM * 50.f);
			const FVector Rel = ContactWorld - GetActorLocation();
			const FVector LocalPoint(FVector::DotProduct(Rel, ForwardVec()),
				FVector::DotProduct(Rel, RightVec()), Rel.Z);
			const float Strength = FMath::Clamp((Vn - 1.f) / 11.f, 0.08f, 1.f);
			BeamNG->ApplyImpact(LocalPoint, LocalDir, Strength, 150.f);
		}
	}
	YawRateRadS *= 0.55f;
	UpdateTrackRelation(10);
}

void AF1VehiclePawn::HandleVehicleCollisions(float Dt)
{
	if (!BeamNG)
	{
		return;
	}
	const FVector Fwd = ForwardVec();
	const FVector Right = RightVec();
	for (TActorIterator<AF1VehiclePawn> It(GetWorld()); It; ++It)
	{
		AF1VehiclePawn* Other = *It;
		if (!Other || Other == this)
		{
			continue;
		}
		const FVector Rel = Other->GetActorLocation() - GetActorLocation();
		const float AlongCm = FVector::DotProduct(Rel, Fwd);
		const float LatCm = FVector::DotProduct(Rel, Right);
		const float HalfLenCm = (Spec.LengthM + Other->Spec.LengthM) * 50.f * 0.92f;
		const float HalfWidCm = (Spec.WidthM + Other->Spec.WidthM) * 50.f * 0.92f;
		if (FMath::Abs(AlongCm) >= HalfLenCm || FMath::Abs(LatCm) >= HalfWidCm)
		{
			continue;
		}
		FVector DirAway = -Rel;
		DirAway.Z = 0.f;
		if (DirAway.IsNearlyZero())
		{
			DirAway = -Fwd;
		}
		DirAway.Normalize();
		const float Push = (HalfLenCm - FMath::Abs(AlongCm)) + 15.f;
		SetActorLocation(GetActorLocation() + DirAway * Push * 0.7f, false, nullptr, ETeleportType::None);

		FVector Vel = VelocityWorldMs();
		const FVector OtherVel = Other->VelocityWorldMs();
		const float Closing = FVector::DotProduct(Vel - OtherVel, DirAway * -1.f);
		Vel += DirAway * FMath::Max(1.5f, Closing * 0.75f);
		Vel *= 0.92f;
		ForwardSpeedMs = FVector::DotProduct(Vel, ForwardVec());
		LateralSpeedMs = FVector::DotProduct(Vel, LeftVec());
		Other->ForwardSpeedMs *= 0.55f;

		if (ImpactCooldown <= 0.f)
		{
			ImpactCooldown = 0.35f;
			const FVector InwardWorld = DirAway * -1.f;
			FVector LocalDir(FVector::DotProduct(InwardWorld, ForwardVec()),
				FVector::DotProduct(InwardWorld, RightVec()), 0.15f);
			LocalDir.Normalize();
			const FVector RelL = Other->GetActorLocation() - GetActorLocation();
			const FVector LocalPoint(FVector::DotProduct(RelL, ForwardVec()),
				FVector::DotProduct(RelL, RightVec()), RelL.Z);
			BeamNG->ApplyImpact(LocalPoint, LocalDir, FMath::Clamp(FMath::Abs(Closing) / 13.f + 0.25f, 0.15f, 1.f), 140.f);
		}
	}
}

void AF1VehiclePawn::ApplyBeamImpact(FVector WorldPoint, FVector WorldDirectionInward, float Strength, float RadiusCm)
{
	if (!BeamNG)
	{
		return;
	}
	const FVector Rel = WorldPoint - GetActorLocation();
	const FVector LocalPoint(FVector::DotProduct(Rel, ForwardVec()),
		FVector::DotProduct(Rel, RightVec()), Rel.Z);
	FVector LocalDir(FVector::DotProduct(WorldDirectionInward, ForwardVec()),
		FVector::DotProduct(WorldDirectionInward, RightVec()), WorldDirectionInward.Z);
	LocalDir.Normalize();
	BeamNG->ApplyImpact(LocalPoint, LocalDir, Strength, RadiusCm);
}

void AF1VehiclePawn::ResetToTrack()
{
	if (!AssignedTrack)
	{
		return;
	}
	UpdateTrackRelation(80);
	const TArray<FF1TrackSample>& Samples = AssignedTrack->GetSamples();
	if (!Samples.IsValidIndex(NearestSampleIdx))
	{
		return;
	}
	const FF1TrackSample& S = Samples[NearestSampleIdx];
	const FVector Right = FVector(-S.Tangent.Y, S.Tangent.X, 0.f).GetSafeNormal();
	HeadingRad = FMath::Atan2(S.Tangent.Y, S.Tangent.X);
	FVector Loc = S.Location + Right * (S.RaceOffsetCm * 0.8f);
	Loc.Z = GetActorLocation().Z;
	SetActorLocation(Loc, false, nullptr, ETeleportType::None);
	SetActorRotation(FRotator(0.f, FMath::RadiansToDegrees(HeadingRad), 0.f), ETeleportType::None);
	ForwardSpeedMs = FMath::Max(6.f, FMath::Abs(ForwardSpeedMs) * 0.4f);
	LateralSpeedMs = 0.f;
	YawRateRadS = 0.f;
	UpdateTrackRelation(80);
}

void AF1VehiclePawn::UpdateWheelVisuals(float Dt)
{
	WheelSpinRad += (ForwardSpeedMs / 0.36f) * Dt;
	for (int32 i = 0; i < WheelMeshes.Num(); ++i)
	{
		if (WheelMeshes[i])
		{
			WheelMeshes[i]->SetRelativeRotation(FRotator(-FMath::RadiansToDegrees(WheelSpinRad), 0.f, 0.f));
		}
	}
	// pivôs dianteiros: +Steer = esquerda ⇒ yaw negativo no UE (cinco graus-esquerda)
	const float SteerYawDeg = -FMath::RadiansToDegrees(SteerAngleRad);
	if (SteerPivots.IsValidIndex(0)) SteerPivots[0]->SetRelativeRotation(FRotator(0.f, SteerYawDeg, 0.f));
	if (SteerPivots.IsValidIndex(1)) SteerPivots[1]->SetRelativeRotation(FRotator(0.f, SteerYawDeg, 0.f));

	// DRS + dano na asa traseira
	if (RearWingMesh)
	{
		float Pitch = bDRSOpen ? -6.f : 10.f;
		float Roll = 0.f;
		if (BeamNG)
		{
			Roll = FMath::Clamp(BeamNG->GetRegionDamageCm().Z * 0.35f, -8.f, 8.f);
		}
		RearWingMesh->SetRelativeRotation(FRotator(Pitch, 0.f, Roll));
	}
}

void AF1VehiclePawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	ImpactCooldown = FMath::Max(0.f, ImpactCooldown - DeltaSeconds);
	ResetCooldown = FMath::Max(0.f, ResetCooldown - DeltaSeconds);

	const FF1DrivingInput Input = (ControlMode == EF1ControlMode::AI)
		? ComputeAIInput(DeltaSeconds)
		: ReadPlayerInput();

	if (CFD)
	{
		CleanAirFactor = CFD->CalculateCleanAirFactor();
	}

	PhysicsAccumulator += FMath::Min(DeltaSeconds, 0.05f);
	int32 Steps = 0;
	while (PhysicsAccumulator >= F1FixedDt && Steps < 30)
	{
		StepPhysics(F1FixedDt, Input);
		PhysicsAccumulator -= F1FixedDt;
		++Steps;
	}
	if (Steps >= 30)
	{
		PhysicsAccumulator = 0.f;
	}

	UpdateWheelVisuals(DeltaSeconds);
}
