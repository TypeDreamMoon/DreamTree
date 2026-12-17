// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "StateTreeConditionBase.h"
#include "StateTreeSchema.h"
#include "StateTreeTaskBase.h"
#include "DstSkillFighter.h"

#include "DstSkillNodes.generated.h"

/** One buffered input per fighter. The most recent input wins, tied to the originating action. */
UCLASS()
class UDstSkillInput : public UObject
{
	GENERATED_BODY()

public:
	UPROPERTY()
	TObjectPtr<ADstSkillFighter> Fighter;

	FName Command;
	int32 Pressed = 0;
	int32 Origin = 0;
	int32 Previous = 0;
	int32 Consumed = 0;
	int32 Attempts = 0;
	// Presentation listens at this boundary, after both the ability and the input are committed.
	DECLARE_DELEGATE_TwoParams(FActionCommitted, FName, int32);
	FActionCommitted OnActionCommitted;

	void Press(FName Input, int32 Timestamp);
	bool ReadyFor(FName Action) const;
	bool Request(FName Action);
};

UCLASS(HideDropdown, meta = (DreamStateTree = "SkillProbe", DreamStateTreeNamespace = "SkillProbe"))
class UDstSkillProbeSchema : public UStateTreeSchema
{
	GENERATED_BODY()

public:
	UDstSkillProbeSchema();
	virtual bool IsStructAllowed(const UScriptStruct* Type) const override;
	virtual TConstArrayView<FStateTreeExternalDataDesc> GetContextDataDescs() const override { return Descs; }

private:
	UPROPERTY()
	TArray<FStateTreeExternalDataDesc> Descs;
};

USTRUCT()
struct FDstSkillNodeData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<UDstSkillInput> Input;

	UPROPERTY(EditAnywhere, Category = "Parameter")
	FName Action;
};

USTRUCT(meta = (DreamStateTree = "SkillProbe.ReadyFor", DreamStateTreeArgs = "Action"))
struct FDstSkillReadyCondition : public FStateTreeConditionCommonBase
{
	GENERATED_BODY()
	using FInstanceDataType = FDstSkillNodeData;
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

USTRUCT(meta = (DreamStateTree = "SkillProbe.TryAction", DreamStateTreeArgs = "Action"))
struct FDstSkillTryTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()
	using FInstanceDataType = FDstSkillNodeData;
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT(meta = (DreamStateTree = "SkillProbe.HoldAction", DreamStateTreeArgs = "Action"))
struct FDstSkillHoldTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()
	using FInstanceDataType = FDstSkillNodeData;
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
};
