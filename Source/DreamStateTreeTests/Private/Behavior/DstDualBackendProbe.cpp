// Copyright DreamMoon. All Rights Reserved.

#include "Behavior/DstDualBackendProbe.h"

#include "Fixtures/DstTestExecutionLog.h"
#include "StateTreeExecutionContext.h"

using UE::DreamStateTree::Tests::FExecutionLog;

EBTNodeResult::Type UBTTask_DstDualProbe::ExecuteTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory)
{
	FExecutionLog::Get().Add(Label, StaticEnum<EDstDualOutcome>()->GetNameStringByValue(static_cast<int64>(Outcome)));
	if (Outcome == EDstDualOutcome::Hold)
	{
		return EBTNodeResult::InProgress;
	}
	return Outcome == EDstDualOutcome::Failure ? EBTNodeResult::Failed : EBTNodeResult::Succeeded;
}

EBTNodeResult::Type UBTTask_DstDualProbe::AbortTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory)
{
	FExecutionLog::Get().Add(Label, TEXT("Abort"));
	return EBTNodeResult::Aborted;
}

EStateTreeRunStatus FDstDualProbeTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	FExecutionLog::Get().Add(Data.Label, StaticEnum<EDstDualOutcome>()->GetNameStringByValue(static_cast<int64>(Data.Outcome)));
	if (Data.Outcome == EDstDualOutcome::Hold)
	{
		return EStateTreeRunStatus::Running;
	}
	return Data.Outcome == EDstDualOutcome::Failure ? EStateTreeRunStatus::Failed : EStateTreeRunStatus::Succeeded;
}

void FDstDualProbeTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	// A held probe never completes on its own. Ordinary successful and failed exits are not cancellations.
	if (Data.Outcome == EDstDualOutcome::Hold)
	{
		FExecutionLog::Get().Add(Data.Label, TEXT("Abort"));
	}
}
