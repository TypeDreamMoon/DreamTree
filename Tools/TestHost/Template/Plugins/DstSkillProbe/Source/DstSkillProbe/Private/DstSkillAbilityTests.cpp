// Copyright DreamMoon. All Rights Reserved.

#include "DstSkillFighter.h"

#include "AbilitySystemComponent.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstSkillAbilityTest, "DreamStateTree.Behavior.Skill.GasCommit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDstSkillAbilityTest::RunTest(const FString& Parameters)
{
	FTestWorldWrapper World;
	if (!TestTrue(TEXT("Create game world"), World.CreateTestWorld(EWorldType::Game))) { return false; }
	ADstSkillFighter* Fighter = World.GetTestWorld()->SpawnActor<ADstSkillFighter>();
	if (!TestNotNull(TEXT("Spawn fighter"), Fighter)) { return false; }
	Fighter->GrantActions();
	TArray<FGameplayAbilitySpecHandle> Finished;
	const FDelegateHandle Listener = Fighter->Abilities->OnAbilityEnded.AddLambda([&Finished](const FAbilityEndedData& Data)
	{
		if (!Data.bWasCancelled) { Finished.Add(Data.AbilitySpecHandle); }
	});
	TestTrue(TEXT("Start light"), Fighter->TryStart(TEXT("Attack1")));
	const int32 First = Fighter->Generation;
	Fighter->bDrainOnHeavy = true;
	TestFalse(TEXT("Reject heavy during commit"), Fighter->TryStart(TEXT("Heavy")));
	TestEqual(TEXT("Reached GAS CommitAbility"), Fighter->Rejections, 1);
	TestTrue(TEXT("Old spec stayed active"), Fighter->IsActive(TEXT("Attack1")));
	TestFalse(TEXT("Rejected spec ended"), Fighter->IsActive(TEXT("Heavy")));
	TestEqual(TEXT("Generation unchanged"), Fighter->Generation, First);
	TestEqual(TEXT("No charge"), Fighter->Charges, 0);
	Fighter->Stamina = 1;
	TestTrue(TEXT("Retry heavy"), Fighter->TryStart(TEXT("Heavy")));
	TestEqual(TEXT("Charge exactly once"), Fighter->Charges, 1);
	TestFalse(TEXT("Old spec stopped"), Fighter->IsActive(TEXT("Attack1")));
	TestFalse(TEXT("Late completion ignored"), Fighter->Complete(First));
	TestTrue(TEXT("New spec still active"), Fighter->IsActive(TEXT("Heavy")));
	TestTrue(TEXT("Finish heavy"), Fighter->Complete(Fighter->Generation));
	Fighter->Abilities->OnAbilityEnded.Remove(Listener);
	TestEqual(TEXT("Only the final action ended normally"), Finished.Num(), 1);
	TestTrue(TEXT("GAS reported heavy completion"), Finished.Contains(Fighter->Specs.FindChecked(TEXT("Heavy"))));
	return true;
}
