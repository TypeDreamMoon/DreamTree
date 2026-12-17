// Copyright DreamMoon. All Rights Reserved.

#include "DstSkillNodes.h"

#include "StateTreeExecutionContext.h"

void UDstSkillInput::Press(FName Input, int32 Timestamp)
{
	Command = Input;
	Pressed = Timestamp;
	Origin = Fighter->Generation;
}

bool UDstSkillInput::ReadyFor(FName Action) const
{
	const FName Required = (Action == TEXT("Dodge") || Action == TEXT("Heavy")) ? Action : FName(TEXT("Light"));
	if (Command != Required || Origin != Fighter->Generation || (Action == TEXT("Heavy") && Fighter->Stamina <= 0))
	{
		return false;
	}

	// A slow frame can cross both window edges. Only the first crossing can be sampled
	// retrospectively. On a retry, resources became available now, not on the previous step.
	const int32 Open = Action == TEXT("Dodge") ? 520 : 420;
	const int32 Close = Action == TEXT("Dodge") ? 800 : 620;
	const bool bInitial = Action == TEXT("Attack1");
	const int32 First = FMath::Max(Pressed, Fighter->Started + (bInitial ? 0 : Open));
	const int32 At = First > Previous ? First : Fighter->Now;
	return At <= Fighter->Now && At < Pressed + 180 && (bInitial || At < Fighter->Started + Close);
}

bool UDstSkillInput::Request(FName Action)
{
	if (!ReadyFor(Action)) { return false; }
	++Attempts;
	if (!Fighter->TryStart(Action)) { return false; }

	++Consumed;
	Command = NAME_None;
	OnActionCommitted.ExecuteIfBound(Action, Fighter->Generation);
	return true;
}

UDstSkillProbeSchema::UDstSkillProbeSchema()
{
	Descs.Add(FStateTreeExternalDataDesc(TEXT("Input"), UDstSkillInput::StaticClass(),
		FGuid(0x5A17B91D, 0xD3AA431D, 0xBCC6B8A7, 0x3DE08262)));
}

bool UDstSkillProbeSchema::IsStructAllowed(const UScriptStruct* Type) const
{
	return Type == FDstSkillReadyCondition::StaticStruct() || Type == FDstSkillTryTask::StaticStruct()
		|| Type == FDstSkillHoldTask::StaticStruct();
}

bool FDstSkillReadyCondition::TestCondition(FStateTreeExecutionContext& Context) const
{
	const auto& Data = Context.GetInstanceData(*this);
	return Data.Input->ReadyFor(Data.Action);
}

EStateTreeRunStatus FDstSkillTryTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const auto& Data = Context.GetInstanceData(*this);
	return Data.Input->Request(Data.Action) ? EStateTreeRunStatus::Succeeded : EStateTreeRunStatus::Failed;
}

EStateTreeRunStatus FDstSkillHoldTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const auto& Data = Context.GetInstanceData(*this);
	ADstSkillFighter& Fighter = *Data.Input->Fighter;
	if (Data.Action == TEXT("Hit") || Data.Action == TEXT("Dead") || Data.Action == TEXT("Recover"))
	{
		Fighter.Interrupt(Data.Action);
		Data.Input->Command = NAME_None;
	}

	// Rejoining the old state after rejection is safe only while the original ability is still playing.
	// Never start or stop the ability in a hold state's EnterState/ExitState.
	if (Fighter.Current != Data.Action || (Fighter.Specs.Contains(Data.Action) && !Fighter.IsActive(Data.Action)))
	{
		return EStateTreeRunStatus::Failed;
	}
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FDstSkillHoldTask::Tick(FStateTreeExecutionContext& Context, float DeltaTime) const
{
	const auto& Data = Context.GetInstanceData(*this);
	if (Data.Action == TEXT("Idle")) { return EStateTreeRunStatus::Running; }
	const ADstSkillFighter& Fighter = *Data.Input->Fighter;
	if (Fighter.Current == TEXT("Idle")) { return EStateTreeRunStatus::Succeeded; }
	if (Fighter.Specs.Contains(Data.Action) && !Fighter.IsActive(Data.Action)) { return EStateTreeRunStatus::Failed; }
	return EStateTreeRunStatus::Running;
}
