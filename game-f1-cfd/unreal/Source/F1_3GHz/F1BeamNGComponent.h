#pragma once

#include "CoreMinimal.h"
#include "Containers/Map.h"
#include "Components/ActorComponent.h"
#include "F1BeamNGComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FF1OnDamageChanged, float, NewDamage01);

/**
 * BeamNG em C++: rede de NÓS e VIGAS (soft-body) sob a carroceria.
 *
 * Cada nó tem posição base (gerada sobre o perfil à mão do carro, ver
 * blender/modelar_a_mao.py e js/beamng.js), um deslocamento permanente
 * (deformação plástica) e um elástico (mola que vibra e volta). Vigas são
 * molas entre nós vizinhos (longitudinais + laterais). Impactos empurram os
 * nós próximos para dentro; o dano resultante reduz o downforce e aumenta o
 * arrasto no CFD, e entorta as peças (asas) via OnDamageChanged/RegionDamage.
 */
UCLASS(ClassGroup=(F1), meta=(BlueprintSpawnableComponent))
class F1_3GHZ_API UF1BeamNGComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UF1BeamNGComponent();

	/** Gera a grade de nós sobre o corpo: seções × pontos por seção (cm, espaço local do ator). */
	UFUNCTION(BlueprintCallable, Category = "F1|BeamNG")
	void GenerateGrid(float LengthCm, float WidthCm, float HeightCm, int32 Sections = 7, int32 Across = 5);

	/** Impacto: ponto (local) e direção (local, para dentro), força 0..1, raio em cm. */
	UFUNCTION(BlueprintCallable, Category = "F1|BeamNG")
	void ApplyImpact(FVector LocalPoint, FVector LocalDirectionInward, float Strength, float RadiusCm = 140.f);

	UFUNCTION(BlueprintCallable, Category = "F1|BeamNG")
	void ResetDamage();

	UFUNCTION(BlueprintPure, Category = "F1|BeamNG")
	float GetDamage01() const;

	/** Deformação média (cm) por região: 0=frente, 1=meio, 2=trás. */
	UFUNCTION(BlueprintPure, Category = "F1|BeamNG")
	FVector GetRegionDamageCm() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "F1|BeamNG")
	bool bShowDebug = false;

	UPROPERTY(BlueprintAssignable, Category = "F1|BeamNG")
	FF1OnDamageChanged OnDamageChanged;

	/** Posição deslocada atual de um nó (local), para deformar peças vinculadas. */
	UFUNCTION(BlueprintPure, Category = "F1|BeamNG")
	FVector GetNodePosition(int32 NodeIndex) const;

	UFUNCTION(BlueprintPure, Category = "F1|BeamNG")
	int32 GetNodeCount() const { return BasePositions.Num(); }

protected:
	virtual void TickComponent(float DeltaTime, ELevelTick TickType,
		FActorComponentTickFunction* ThisTickFunction) override;

private:
	TArray<FVector> BasePositions;
	TArray<FVector> PermanentOffsets;
	TArray<FVector> ElasticOffsets;
	TArray<FVector> ElasticVelocities;
	TArray<TPair<int32, int32>> Beams; // pares de nós ligados por viga
	TArray<int32> NodeSection;         // seção de cada nó (para RegionDamage)
	int32 SectionCount = 0;
	float CachedDamage = 0.f;

	void RebuildDamageCache();
	void DrawDebug() const;
};
