#include "F1BeamNGComponent.h"
#include "DrawDebugHelpers.h"

UF1BeamNGComponent::UF1BeamNGComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

void UF1BeamNGComponent::GenerateGrid(float LengthCm, float WidthCm, float HeightCm, int32 Sections, int32 Across)
{
	// Perfil desenhado à mão (fração) — mesma forma do loft em js/carModel.js:
	// frente estreita, meio largo, traseira com a cobertura do motor.
	static const float ProfileHalfWidth[7] = { 0.32f, 0.48f, 0.86f, 1.00f, 0.94f, 0.80f, 0.64f };
	static const float ProfileHeight[7]    = { 0.30f, 0.40f, 0.62f, 0.80f, 0.98f, 0.92f, 0.74f };

	BasePositions.Reset();
	PermanentOffsets.Reset();
	ElasticOffsets.Reset();
	ElasticVelocities.Reset();
	Beams.Reset();
	NodeSection.Reset();

	const int32 S = FMath::Max(2, Sections);
	const int32 A = FMath::Max(2, Across);
	SectionCount = S;
	for (int32 si = 0; si < S; ++si)
	{
		const float Ts = (S == 1) ? 0.f : (float)si / (float)(S - 1);
		const int32 Pi = FMath::Clamp(FMath::RoundToInt(Ts * 6.f), 0, 6);
		// X local: frente (+) → trás (−), como o pawn da UE (nariz em +X)
		const float X = (0.5f - Ts) * LengthCm;
		const float HalfW = ProfileHalfWidth[Pi] * WidthCm * 0.5f;
		const float TopY = FMath::Max(6.f, ProfileHeight[Pi] * HeightCm);
		for (int32 ai = 0; ai < A; ++ai)
		{
			const float Ta = (A == 1) ? 0.f : (float)ai / (float)(A - 1); // 0..1 esquerda→direita
			const float Y = FMath::Lerp(-HalfW, HalfW, Ta);
			const float Crown = 1.f - 0.28f * FMath::Abs(Ta * 2.f - 1.f);
			const float Z = (ai == A / 2) ? TopY : TopY * (0.55f + 0.45f * Crown);
			BasePositions.Add(FVector(X, Y, Z));
			PermanentOffsets.Add(FVector::ZeroVector);
			ElasticOffsets.Add(FVector::ZeroVector);
			ElasticVelocities.Add(FVector::ZeroVector);
			NodeSection.Add(si);
		}
	}
	auto Idx = [A](int32 si, int32 ai) { return si * A + ai; };
	for (int32 si = 0; si < S; ++si)
	{
		for (int32 ai = 0; ai < A; ++ai)
		{
			if (ai + 1 < A) Beams.Add(TPair<int32, int32>(Idx(si, ai), Idx(si, ai + 1)));      // lateral
			if (si + 1 < S) Beams.Add(TPair<int32, int32>(Idx(si, ai), Idx(si + 1, ai)));      // longitudinal
		}
	}
	RebuildDamageCache();
}

void UF1BeamNGComponent::ApplyImpact(FVector LocalPoint, FVector LocalDirectionInward, float Strength, float RadiusCm)
{
	if (BasePositions.Num() == 0 || Strength <= 0.f)
	{
		return;
	}
	const FVector Dir = LocalDirectionInward.GetSafeNormal();
	for (int32 i = 0; i < BasePositions.Num(); ++i)
	{
		const FVector P = BasePositions[i] + PermanentOffsets[i] + ElasticOffsets[i];
		const float D = P.DistanceTo(LocalPoint);
		const float Fall = FMath::Clamp(1.f - D / FMath::Max(1.f, RadiusCm), 0.f, 1.f);
		if (Fall <= 0.f)
		{
			continue;
		}
		const float Amt = Strength * Fall;
		ElasticVelocities[i] += Dir * Amt * 900.f; // impulso (cm/s)
		PermanentOffsets[i] += Dir * Amt * 14.f;   // deformação plástica (cm)
	}
	RebuildDamageCache();
}

void UF1BeamNGComponent::RebuildDamageCache()
{
	float Sum = 0.f;
	for (const FVector& P : PermanentOffsets)
	{
		Sum += P.Size();
	}
	const float Avg = PermanentOffsets.Num() ? (Sum / (float)PermanentOffsets.Num()) : 0.f;
	const float NewDamage = FMath::Clamp(Avg / 9.f, 0.f, 1.f); // ~9 cm médios = destruído
	if (!FMath::IsNearlyEqual(NewDamage, CachedDamage, 0.001f))
	{
		CachedDamage = NewDamage;
		OnDamageChanged.Broadcast(CachedDamage);
	}
}

float UF1BeamNGComponent::GetDamage01() const
{
	return CachedDamage;
}

FVector UF1BeamNGComponent::GetRegionDamageCm() const
{
	if (SectionCount == 0)
	{
		return FVector::ZeroVector;
	}
	TArray<float> Sums;
	TArray<int32> Counts;
	Sums.Init(0.f, 3);
	Counts.Init(0, 3);
	for (int32 i = 0; i < BasePositions.Num(); ++i)
	{
		const int32 Region = (NodeSection[i] < SectionCount / 3) ? 0
			: (NodeSection[i] >= (SectionCount * 2) / 3) ? 2 : 1;
		Sums[Region] += PermanentOffsets[i].Size();
		Counts[Region]++;
	}
	FVector Out;
	Out.X = Counts[0] ? Sums[0] / Counts[0] : 0.f;
	Out.Y = Counts[1] ? Sums[1] / Counts[1] : 0.f;
	Out.Z = Counts[2] ? Sums[2] / Counts[2] : 0.f;
	return Out;
}

FVector UF1BeamNGComponent::GetNodePosition(int32 NodeIndex) const
{
	if (!BasePositions.IsValidIndex(NodeIndex))
	{
		return FVector::ZeroVector;
	}
	return BasePositions[NodeIndex] + PermanentOffsets[NodeIndex] + ElasticOffsets[NodeIndex];
}

void UF1BeamNGComponent::ResetDamage()
{
	for (int32 i = 0; i < PermanentOffsets.Num(); ++i)
	{
		PermanentOffsets[i] = FVector::ZeroVector;
		ElasticOffsets[i] = FVector::ZeroVector;
		ElasticVelocities[i] = FVector::ZeroVector;
	}
	RebuildDamageCache();
}

void UF1BeamNGComponent::DrawDebug() const
{
	UWorld* World = GetWorld();
	const AActor* Owner = GetOwner();
	if (!World || !Owner)
	{
		return;
	}
	const FTransform Xf = Owner->GetActorTransform();
	for (const TPair<int32, int32>& Beam : Beams)
	{
		const FVector A = Xf.TransformPosition(GetNodePosition(Beam.Key));
		const FVector B = Xf.TransformPosition(GetNodePosition(Beam.Value));
		DrawDebugLine(World, A, B, FColor::Cyan, false, -1.f, 0, 1.6f);
	}
	for (int32 i = 0; i < BasePositions.Num(); ++i)
	{
		const float Stress = PermanentOffsets[i].Size() / 25.f + ElasticOffsets[i].Size() / 40.f;
		const FColor C = FColor::MakeFromHSV8((uint8)FMath::Clamp(45.f - Stress * 45.f, 0.f, 45.f), 255, 255);
		DrawDebugSphere(World, Xf.TransformPosition(GetNodePosition(i)), 5.f, 8, C, false, -1.f);
	}
}

void UF1BeamNGComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (BasePositions.Num() == 0)
	{
		return;
	}
	// mola-amortecedor de cada nó rumo à posição permanente (com overshoot)
	const float K = 140.f, C = 11.f;
	for (int32 i = 0; i < BasePositions.Num(); ++i)
	{
		const FVector Force = ElasticOffsets[i] * (-K) + ElasticVelocities[i] * (-C);
		ElasticVelocities[i] += Force * DeltaTime;
		ElasticOffsets[i] += ElasticVelocities[i] * DeltaTime;
		ElasticOffsets[i] *= FMath::Max(0.f, 1.f - 0.6f * DeltaTime);
	}
	if (bShowDebug)
	{
		DrawDebug();
	}
}
