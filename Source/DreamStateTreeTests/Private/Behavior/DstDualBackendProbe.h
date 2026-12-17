// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTTaskNode.h"
#include "StateTreeTaskBase.h"

#include "DstDualBackendProbe.generated.h"

// Both registries resolve DstDualProbe(Label = "...", Outcome = ...) to a native task.
UENUM()
enum class EDstDualOutcome : uint8
{
	Success,
	Failure,
	Hold,
};

UCLASS()
class UBTTask_DstDualProbe : public UBTTaskNode
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Parameter")
	FName Label;

	UPROPERTY(EditAnywhere, Category = "Parameter")
	EDstDualOutcome Outcome = EDstDualOutcome::Success;

	virtual EBTNodeResult::Type ExecuteTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) override;
	virtual EBTNodeResult::Type AbortTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) override;
};

USTRUCT()
struct FDstDualProbeInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Parameter")
	FName Label;

	UPROPERTY(EditAnywhere, Category = "Parameter")
	EDstDualOutcome Outcome = EDstDualOutcome::Success;
};

USTRUCT()
struct FDstDualProbeTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FDstDualProbeInstanceData;

	FDstDualProbeTask() { bShouldCallTick = false; }

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};
