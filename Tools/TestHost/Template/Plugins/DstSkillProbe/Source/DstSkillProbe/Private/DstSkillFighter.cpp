// Copyright DreamMoon. All Rights Reserved.

#include "DstSkillFighter.h"

#include "AbilitySystemComponent.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, DstSkillProbe)

UDstProbeAbility::UDstProbeAbility()
{
	InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerActor;
	NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerOnly;
}

bool UDstProbeAbility::CheckCost(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
	FGameplayTagContainer* RelevantTags) const
{
	const ADstSkillFighter* Fighter = CastChecked<ADstSkillFighter>(Info->AvatarActor.Get());
	return Fighter->Specs.FindRef(TEXT("Heavy")) != Handle || Fighter->Stamina > 0;
}

void UDstProbeAbility::ApplyCost(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
	FGameplayAbilityActivationInfo Activation) const
{
	ADstSkillFighter* Fighter = CastChecked<ADstSkillFighter>(Info->AvatarActor.Get());
	if (Fighter->Specs.FindRef(TEXT("Heavy")) == Handle)
	{
		--Fighter->Stamina;
		++Fighter->Charges;
	}
}

void UDstProbeAbility::ActivateAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
	FGameplayAbilityActivationInfo Activation, const FGameplayEventData* Event)
{
	ADstSkillFighter* Fighter = CastChecked<ADstSkillFighter>(Info->AvatarActor.Get());
	if (Fighter->bDrainOnHeavy && Fighter->Specs.FindRef(TEXT("Heavy")) == Handle)
	{
		Fighter->Stamina = 0;
		Fighter->bDrainOnHeavy = false;
		if (Fighter->bLosePrevious)
		{
			Fighter->Abilities->CancelAbilityHandle(Fighter->Specs.FindChecked(Fighter->Current));
		}
	}
	if (!CommitAbility(Handle, Info, Activation))
	{
		++Fighter->Rejections;
		EndAbility(Handle, Info, Activation, false, true);
		return;
	}
	++Fighter->Commits;
	// Remain active until the animation completion signal or an interrupt.
}

void UDstProbeAbility::FinishNormally()
{
	EndAbility(GetCurrentAbilitySpecHandle(), GetCurrentActorInfo(), GetCurrentActivationInfo(), false, false);
}

ADstSkillFighter::ADstSkillFighter()
{
	Abilities = CreateDefaultSubobject<UAbilitySystemComponent>(TEXT("Abilities"));
}

void ADstSkillFighter::GrantActions()
{
	Abilities->InitAbilityActorInfo(this, this);
	for (const FName Action : { FName("Attack1"), FName("Attack2"), FName("Attack3"), FName("Heavy"), FName("Dodge") })
	{
		Specs.Add(Action, Abilities->GiveAbility(FGameplayAbilitySpec(UDstProbeAbility::StaticClass(), 1)));
	}
}

bool ADstSkillFighter::IsActive(FName Action) const
{
	const FGameplayAbilitySpecHandle* Handle = Specs.Find(Action);
	const FGameplayAbilitySpec* Spec = Handle ? Abilities->FindAbilitySpecFromHandle(*Handle) : nullptr;
	return Spec && Spec->IsActive();
}

bool ADstSkillFighter::TryStart(FName Action)
{
	const FGameplayAbilitySpecHandle* Handle = Specs.Find(Action);
	// TryActivateAbility can enter ActivateAbility and still fail CommitAbility synchronously.
	if (!Handle || IsActive(Action) || !Abilities->TryActivateAbility(*Handle, false) || !IsActive(Action))
	{
		return false;
	}
	Replace(Action);
	return true;
}

void ADstSkillFighter::Replace(FName Next, bool bCompleted)
{
	const FName Previous = Current;
	Current = Next;
	Started = Now;
	++Generation;
	// Invalidate callbacks before cancellation can call back into the actor.
	if (IsActive(Previous))
	{
		const FGameplayAbilitySpecHandle Handle = Specs.FindChecked(Previous);
		if (bCompleted)
		{
			CastChecked<UDstProbeAbility>(Abilities->FindAbilitySpecFromHandle(Handle)->GetPrimaryInstance())->FinishNormally();
		}
		else
		{
			Abilities->CancelAbilityHandle(Handle);
		}
	}
}

void ADstSkillFighter::Interrupt(FName Reaction)
{
	Replace(Reaction);
}

bool ADstSkillFighter::Complete(int32 Instance)
{
	if (Instance != Generation || Current == TEXT("Dead") || Current == TEXT("Idle"))
	{
		return false;
	}
	Replace(TEXT("Idle"), /*bCompleted*/ true);
	return true;
}
