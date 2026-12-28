#include "F1TrackActor.h"
#include "Components/SplineComponent.h"
#include "DrawDebugHelpers.h"

AF1TrackActor::AF1TrackActor()
{
	PrimaryActorTick.bCanEverTick = true;
	Spline = CreateDefaultSubobject<USplineComponent>(TEXT("Spline"));
	RootComponent = Spline;
	Spline->SetClosedLoop(true);
}

void AF1TrackActor::BeginPlay()
{
	Super::BeginPlay();
	if (Samples.Num() == 0 && Spline->GetSplineLength() > 0.f)
	{
		BuildSamples();
	}
}

void AF1TrackActor::BuildTrackFromPoints(const TArray<FVector>& PointsCm)
{
	if (PointsCm.Num() < 3)
	{
		return;
	}
	Spline->ClearSplinePoints(false);
	for (const FVector& P : PointsCm)
	{
		Spline->AddSplinePoint(P, ESplineCoordinateSpace::World, false);
	}
	Spline->SetClosedLoop(true, false);
	Spline->UpdateSpline();
	BuildSamples();
}

void AF1TrackActor::BuildSamples()
{
	Samples.Reset();
	LengthCm = Spline->GetSplineLength();
	if (LengthCm <= 0.f)
	{
		return;
	}
	const float StepCm = 400.f; // 4 m
	const int32 Count = FMath::Max(16, FMath::RoundToInt(LengthCm / StepCm));
	TArray<FVector> Tangents;
	Tangents.Reserve(Count);
	for (int32 i = 0; i < Count; ++i)
	{
		const float Dist = LengthCm * (float)i / (float)Count;
		FF1TrackSample S;
		S.Location = Spline->GetLocationAtDistanceAlongSpline(Dist, ESplineCoordinateSpace::World);
		S.Tangent = Spline->GetTangentAtDistanceAlongSpline(Dist, ESplineCoordinateSpace::World).GetSafeNormal();
		S.DistanceAlongCm = Dist;
		Samples.Add(S);
		Tangents.Add(S.Tangent);
	}
	// Curvatura (sinal) → linha ideal suavizada + limite de velocidade por curva
	const int32 N = Samples.Num();
	TArray<float> RawOffset;
	RawOffset.Reserve(N);
	for (int32 i = 0; i < N; ++i)
	{
		const FVector& A = Tangents[(i - 1 + N) % N];
		const FVector& B = Tangents[(i + 1) % N];
		const float CrossZ = A.X * B.Y - A.Y * B.X; // guinada (sinal)
		const float Kappa = FMath::Abs(CrossZ) / (2.f * StepCm); // 1/cm
		RawOffset.Add(FMath::Clamp(-CrossZ * 260000.f, -TrackWidthCm * 0.3f, TrackWidthCm * 0.3f));
		const float LatAccel = 3000.f; // cm/s² (~3 g a referência; IA escala pela habilidade)
		Samples[i].SpeedLimitCmS = (Kappa > 1e-7f)
			? FMath::Clamp(FMath::Sqrt(LatAccel / Kappa), 900.f, 11000.f)
			: 11000.f;
	}
	// suaviza a linha ideal (3 passes circulares)
	TArray<float> Smooth = RawOffset;
	for (int32 Pass = 0; Pass < 3; ++Pass)
	{
		TArray<float> Next = Smooth;
		const int32 R = 14;
		for (int32 i = 0; i < N; ++i)
		{
			float Sum = 0.f;
			for (int32 k = -R; k <= R; ++k)
			{
				Sum += Smooth[(i + k + N) % N];
			}
			Next[i] = Sum / (float)(2 * R + 1);
		}
		Smooth = Next;
	}
	for (int32 i = 0; i < N; ++i)
	{
		Samples[i].RaceOffsetCm = Smooth[i];
	}
}

bool AF1TrackActor::GetSampleAtDistance(float DistanceCm, FF1TrackSample& OutSample) const
{
	if (Samples.Num() == 0 || LengthCm <= 0.f)
	{
		return false;
	}
	float D = FMath::Fmod(DistanceCm, LengthCm);
	if (D < 0.f) D += LengthCm;
	const float F = D / LengthCm * (float)Samples.Num();
	const int32 I = ((int32)F) % Samples.Num();
	const int32 J = (I + 1) % Samples.Num();
	const float T = F - (float)((int32)F);
	OutSample = Samples[I];
	OutSample.Location = FVector::LerpVectors(Samples[I].Location, Samples[J].Location, T);
	OutSample.Tangent = FVector::Lerp(Samples[I].Tangent, Samples[J].Tangent, T).GetSafeNormal();
	OutSample.RaceOffsetCm = FMath::Lerp(Samples[I].RaceOffsetCm, Samples[J].RaceOffsetCm, T);
	OutSample.SpeedLimitCmS = FMath::Lerp(Samples[I].SpeedLimitCmS, Samples[J].SpeedLimitCmS, T);
	OutSample.DistanceAlongCm = D;
	return true;
}

bool AF1TrackActor::FindNearestSample(const FVector& WorldLocation, int32 LastIndex, int32 Window,
	int32& OutIndex, float& OutLateralCm, float& OutAlongCm) const
{
	if (Samples.Num() == 0)
	{
		return false;
	}
	const int32 N = Samples.Num();
	int32 Best = ((LastIndex % N) + N) % N;
	float BestD = TNumericLimits<float>::Max();
	for (int32 k = -Window; k <= Window; ++k)
	{
		const int32 I = ((Best + k) % N + N) % N;
		const float D = FVector::DistSquared(Samples[I].Location, WorldLocation);
		if (D < BestD)
		{
			BestD = D;
			OutIndex = I;
		}
	}
	const FF1TrackSample& S = Samples[OutIndex];
	const FVector Rel = WorldLocation - S.Location;
	const FVector Right = FVector(-S.Tangent.Y, S.Tangent.X, 0.f).GetSafeNormal(); // direita (UE: Y=direita)
	OutLateralCm = FVector::DotProduct(Rel, Right);
	OutAlongCm = FVector::DotProduct(Rel, S.Tangent);
	return true;
}

FString AF1TrackActor::GetCornerNameAtDistance(float DistanceCm, float& OutAheadCm) const
{
	OutAheadCm = -1.f;
	if (LengthCm <= 0.f || CornerList.Num() == 0)
	{
		return FString();
	}
	float Frac = FMath::Fmod(DistanceCm / LengthCm, 1.f);
	if (Frac < 0.f) Frac += 1.f;
	for (const FF1TrackCorner& Corner : CornerList)
	{
		float Ahead = Corner.Fraction - Frac;
		if (Ahead < 0.f) Ahead += 1.f;
		const float AheadCm = Ahead * LengthCm;
		if (OutAheadCm < 0.f || AheadCm < OutAheadCm)
		{
			OutAheadCm = AheadCm;
			if (AheadCm < 17000.f)
			{
				return Corner.Name;
			}
		}
	}
	return FString();
}

void AF1TrackActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bDrawDebugSpline && Samples.Num() > 1)
	{
		for (int32 i = 0; i < Samples.Num(); ++i)
		{
			const FVector A = Samples[i].Location + FVector(0.f, 0.f, 60.f);
			const FVector B = Samples[(i + 1) % Samples.Num()].Location + FVector(0.f, 0.f, 60.f);
			DrawDebugLine(GetWorld(), A, B, FColor::Green, false, -1.f, 0, 3.f);
		}
	}
}
