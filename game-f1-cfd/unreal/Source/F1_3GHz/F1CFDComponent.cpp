#include "F1CFDComponent.h"
#include "F1VehiclePawn.h"
#include "Components/SkeletalMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/EngineUtils.h"

static const float F1AirDensity = 1.225f;

UF1CFDComponent::UF1CFDComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

float UF1CFDComponent::CalculateCleanAirFactor() const
{
	const AActor* Owner = GetOwner();
	if (!Owner || !Owner->GetWorld())
	{
		return 1.f;
	}
	const FVector Loc = Owner->GetActorLocation();
	const FVector Fwd = Owner->GetActorForwardVector();
	const FVector Right = Owner->GetActorRightVector();

	float Best = 1.f;
	for (TActorIterator<AF1VehiclePawn> It(Owner->GetWorld()); It; ++It)
	{
		AF1VehiclePawn* Other = *It;
		if (!Other || Other == Owner)
		{
			continue;
		}
		const FVector ToOther = Other->GetActorLocation() - Loc;
		const float Ahead = FVector::DotProduct(ToOther, Fwd);
		const float Lateral = FMath::Abs(FVector::DotProduct(ToOther, Right));
		if (Ahead > 0.f && Ahead < 3800.f && Lateral < 500.f) // 38 m à frente
		{
			float Factor = FMath::Clamp(1.f - (Ahead / 3800.f) * 0.5f, 0.42f, 1.f);
			if (Lateral < 200.f)
			{
				Factor *= 0.75f;
			}
			Best = FMath::Min(Best, FMath::Max(0.45f, Factor));
		}
	}
	return Best;
}

FF1AeroResult UF1CFDComponent::ComputeAero(const FF1VehicleSpec& Spec, float SpeedMs, bool bDRSOpen,
	float YawRate, float SlipAngleRad, float Damage01, float CleanAirOverride) const
{
	FF1AeroResult R;
	const float V = FMath::Abs(SpeedMs);
	float Cd = Spec.CdBase;
	float ClF = Spec.ClFront;
	float ClR = Spec.ClRear;
	if (bDRSOpen)
	{
		Cd *= 0.62f;
		ClR *= 0.55f;
	}
	// Área frontal aproximada a partir das dimensões reais (fator por carro aberto/fechado)
	const float Area = Spec.WidthM * Spec.HeightM * 0.80f;
	const float Q = 0.5f * F1AirDensity * V * V;
	const float YawFactor = 1.f + FMath::Min(0.6f, FMath::Abs(YawRate) * 0.25f + FMath::Abs(SlipAngleRad) * 0.8f);
	const float Wake = (CleanAirOverride >= 0.f) ? CleanAirOverride : CalculateCleanAirFactor();
	const float Dmg = FMath::Clamp(Damage01, 0.f, 1.f);

	R.CdEffective = Cd * YawFactor * (1.f + Dmg * 0.35f);
	R.DragN = Q * R.CdEffective * Area;
	R.DownforceFrontN = Q * ClF * Area * Wake * (1.f - FMath::Min(0.3f, Dmg * 0.3f));
	R.DownforceRearN = Q * ClR * Area * Wake * (1.f - FMath::Min(0.45f, Dmg * 0.5f));
	R.DynamicPressurePa = Q;
	R.CleanAirFactor = Wake;
	return R;
}

void UF1CFDComponent::DrawStreamlines(float SpeedMs) const
{
	const AActor* Owner = GetOwner();
	if (!Owner || !Owner->GetWorld())
	{
		return;
	}
	const float Len = 1400.f;   // 14 m à frente / atrás (cm)
	const float Back = 2200.f;
	const FTransform Xf = Owner->GetActorTransform();
	UPrimitiveComponent* Prim = nullptr;
	TArray<UPrimitiveComponent*> Comps;
	Owner->GetComponents(Comps);
	for (UPrimitiveComponent* C : Comps)
	{
		if (C->IsVisible()) { Prim = C; break; }
	}
	FVector BoundsExt = Prim ? Prim->Bounds.BoxExtent : FVector(280.f, 100.f, 50.f);
	const float Width = FMath::Max(BoundsExt.Y, 60.f);
	const float Height = FMath::Max(BoundsExt.Z, 30.f);

	// 9 linhas de corrente: 3 alturas × (esquerda/centro/direita)
	for (int32 Row = 0; Row < 3; ++Row)
	{
		for (int32 Col = -1; Col <= 1; ++Col)
		{
			const float Y0 = Col * Width * 0.9f;
			const float Z0 = BoundsExt.Z + 20.f + Row * Height * 0.8f;
			// pontos ao longo do carro (X local: frente +), desviando pelo corpo
			TArray<FVector> LocalPts;
			for (int32 i = 0; i <= 10; ++i)
			{
				const float T = i / 10.f;
				const float X = FMath::Lerp(Len, -Back, T);
				const float BodyHalf = Width * (1.f - 0.55f * FMath::Abs(T - 0.42f) * 2.f);
				FVector P(X, Y0, Z0);
				if (FMath::Abs(P.Y) < BodyHalf && P.Z < BoundsExt.Z + Height)
				{
					if (FMath::Abs(P.Y) > BodyHalf * 0.45f)
					{
						P.Y = FMath::Sign(P.Y == 0.f ? 1.f : P.Y) * (BodyHalf + 30.f); // contorna o lado
					}
					else
					{
						P.Z = BoundsExt.Z + Height * 0.85f + (float)Row * 22.f;          // sobe sobre o topo (sucção)
					}
				}
				if (X < -BoundsExt.X) // esteira: desce atrás da asa (downwash)
				{
					P.Z -= (-X - BoundsExt.X) * 0.12f;
				}
				LocalPts.Add(P);
			}
			const FColor Colr = (Row == 1 && Col == 0) ? FColor::Purple : FColor::Cyan;
			for (int32 i = 0; i + 1 < LocalPts.Num(); ++i)
			{
				DrawDebugLine(Owner->GetWorld(),
					Xf.TransformPosition(LocalPts[i]),
					Xf.TransformPosition(LocalPts[i + 1]),
					Colr, false, -1.f, 0, 2.2f);
			}
		}
	}
}

void UF1CFDComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (bDrawFlowDebug)
	{
		if (const AF1VehiclePawn* Pawn = Cast<AF1VehiclePawn>(GetOwner()))
		{
			DrawStreamlines(Pawn->GetForwardSpeedMs());
		}
	}
}
