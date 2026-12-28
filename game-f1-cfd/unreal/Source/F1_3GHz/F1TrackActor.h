#pragma once

#include "CoreMinimal.h"
#include "Containers/Map.h"
#include "GameFramework/Actor.h"
#include "F1TrackActor.generated.h"

class USplineComponent;

/** Uma amostra da linha central da pista (usada por física, IA e colisão de muro). */
USTRUCT(BlueprintType)
struct FF1TrackSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "F1|Track")
	FVector Location = FVector::ZeroVector; // cm (mundo)

	UPROPERTY(BlueprintReadOnly, Category = "F1|Track")
	FVector Tangent = FVector::ForwardVector;

	UPROPERTY(BlueprintReadOnly, Category = "F1|Track")
	float DistanceAlongCm = 0.f;

	/** Desvio lateral da linha ideal (cm, + = direita). */
	UPROPERTY(BlueprintReadOnly, Category = "F1|Track")
	float RaceOffsetCm = 0.f;

	/** Limite de velocidade sugerido pela curvatura (cm/s). */
	UPROPERTY(BlueprintReadOnly, Category = "F1|Track")
	float SpeedLimitCmS = 8000.f;
};

/**
 * Pista real modelada à mão: spline fechada com os pontos de js/data.js
 * (convertidos pelo editor Python em Content/Python/build_ue6_project.py).
 * A malha (asfalto/zebras/muros de Import/tracks_obj/*.obj) é importada como
 * StaticMeshActors separados; este ator mantém a referência de gameplay:
 * amostras ao longo da volta, linha ideal, limites de curva e o "muro"
 * lógico para a colisão BeamNG.
 */
/** Curva nomeada por fração da volta (preenchido pelo editor Python a partir de tracks.json). */
USTRUCT(BlueprintType)
struct FF1TrackCorner
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Track")
	float Fraction = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Track")
	FString Name;
};

UCLASS(ClassGroup=(F1))
class F1_3GHZ_API AF1TrackActor : public AActor
{
	GENERATED_BODY()

public:
	AF1TrackActor();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "F1|Track")
	TObjectPtr<USplineComponent> Spline;

	/** Largura do asfalto (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Track")
	float TrackWidthCm = 1300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Track")
	bool bDrawDebugSpline = false;

	/** Reconstrói a spline fechada a partir dos pontos (cm, mundo) e gera as amostras. */
	UFUNCTION(BlueprintCallable, Category = "F1|Track")
	void BuildTrackFromPoints(const TArray<FVector>& PointsCm);

	UFUNCTION(BlueprintPure, Category = "F1|Track")
	float GetTrackLengthCm() const { return LengthCm; }

	UFUNCTION(BlueprintPure, Category = "F1|Track")
	const TArray<FF1TrackSample>& GetSamples() const { return Samples; }

	/** Amostra por distância ao longo da volta (aceita distância negativa = antes da linha). */
	UFUNCTION(BlueprintPure, Category = "F1|Track")
	bool GetSampleAtDistance(float DistanceCm, FF1TrackSample& OutSample) const;

	/**
	 * Procura a amostra mais próxima de WorldLocation numa janela ao redor de
	 * LastIndex. Saída: índice, desvio lateral (cm, +direita), longitudinal (cm).
	 */
	UFUNCTION(BlueprintPure, Category = "F1|Track")
	bool FindNearestSample(const FVector& WorldLocation, int32 LastIndex, int32 Window,
		int32& OutIndex, float& OutLateralCm, float& OutAlongCm) const;

	/** Curva nomeada mais próxima à frente (ex.: "Raidillon · Eau Rouge"). */
	UFUNCTION(BlueprintPure, Category = "F1|Track")
	FString GetCornerNameAtDistance(float DistanceCm, float& OutAheadCm) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|Track")
	TArray<FF1TrackCorner> CornerList;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	TArray<FF1TrackSample> Samples;
	float LengthCm = 0.f;

	void BuildSamples();
};
