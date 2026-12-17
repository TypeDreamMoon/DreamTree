// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Abilities/GameplayAbility.h"
#include "GameFramework/Actor.h"

#include "DstSkillFighter.generated.h"

/** Each action has its own GAS spec. Heavy costs one unit of the test actor's stamina. */
UCLASS()
class UDstProbeAbility : public UGameplayAbility
{
	GENERATED_BODY()

public:
	UDstProbeAbility();
	void FinishNormally();
	virtual bool CheckCost(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
		FGameplayTagContainer* RelevantTags) const override;
	virtual void ApplyCost(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
		FGameplayAbilityActivationInfo Activation) const override;
	virtual void ActivateAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
		FGameplayAbilityActivationInfo Activation, const FGameplayEventData* Event) override;
};

/** The actor owns playback across tree state changes. All times are in integer milliseconds. */
UCLASS()
class ADstSkillFighter : public AActor
{
	GENERATED_BODY()

public:
	ADstSkillFighter();
	void GrantActions();
	bool IsActive(FName Action) const;
	bool TryStart(FName Action);
	void Interrupt(FName Reaction);
	bool Complete(int32 Instance);

	UPROPERTY()
	TObjectPtr<UAbilitySystemComponent> Abilities;

	TMap<FName, FGameplayAbilitySpecHandle> Specs;
	FName Current = TEXT("Idle");
	int32 Generation = 0;
	int32 Now = 0;
	int32 Started = 0;
	int32 Stamina = 1;
	int32 Commits = 0;
	int32 Rejections = 0;
	int32 Charges = 0;

	// Inject a race *after* GAS CanActivateAbility and before its final CommitCheck.
	bool bDrainOnHeavy = false;
	bool bLosePrevious = false;

private:
	void Replace(FName Next, bool bCompleted = false);
};
