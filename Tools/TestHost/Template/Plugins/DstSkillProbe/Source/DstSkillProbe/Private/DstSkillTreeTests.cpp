// Copyright DreamMoon. All Rights Reserved.

#include "DstSkillNodes.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "DstDriver.h"
#include "Engine/World.h"
#include "GameplayTagsManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "StateTree.h"
#include "StateTreeExecutionContext.h"
#include "StateTreeInstanceData.h"
#include "Tests/AutomationCommon.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace UE::DstSkillProbe
{
	UStateTree* CompileSword(FAutomationTestBase& Test, const FString& Folder, bool bRebuild)
	{
		using namespace UE::DreamStateTree::Compiler;
		const FString Root = IPluginManager::Get().FindPlugin(TEXT("DstSkillProbe"))->GetBaseDir() / TEXT("Tests");
		FDstBuildOptions Options;
		Options.bSave = false;
		Options.Roots.Add(Root);
		Options.OverrideAssetPath = Folder / TEXT("Sword.Sword");
		const FDstFileResult Result = BuildDstFile(Root / TEXT("Sword.dtr"), Options);
		if (!Result.Succeeded() || !Result.Generated.IsSet() || !Result.Generated->bCompiled)
		{
			Test.AddError(TEXT("Compiling Sword.dtr failed: ") + FormatDstDiagnostics(Result.Diagnostics));
			return nullptr;
		}
		if (!bRebuild) { return Result.Generated->Asset; }

		FString Text;
		DreamStateTree::Lang::FDstDiagnosticSink Sink;
		if (!DecompileDstAsset(*Result.Generated->Asset, FDstDecompileOptions(), Text, Sink) || Sink.Num() != 0)
		{
			Test.AddError(TEXT("Decompiling Sword failed: ") + FormatDstDiagnostics(Sink));
			return nullptr;
		}
		Options.OverrideAssetPath = Folder / TEXT("Rebuilt.Rebuilt");
		const FDstFileResult Rebuilt = BuildDstText(Root / TEXT("Rebuilt.dtr"), Text, Options);
		if (!Rebuilt.Succeeded() || !Rebuilt.Generated.IsSet() || !Rebuilt.Generated->bCompiled)
		{
			Test.AddError(TEXT("Rebuilding Sword failed: ") + FormatDstDiagnostics(Rebuilt.Diagnostics));
			return nullptr;
		}
		return Rebuilt.Generated->Asset;
	}
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FDstSkillTreeTest, "DreamStateTree.Behavior.Skill.Tree",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FDstSkillTreeTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	for (const TCHAR* Name : { TEXT("Combo"), TEXT("RejectAndRetry"), TEXT("LostPrevious"),
		TEXT("ExpiredInput"), TEXT("ClosedWindow"), TEXT("CrossedWindow"), TEXT("ExpiredRetry"),
		TEXT("DodgeCancel"), TEXT("HitInterrupt"), TEXT("DeathPriority") })
	{
		Names.Add(FString(TEXT("Source.")) + Name);
		Commands.Add(Name);
		Names.Add(FString(TEXT("Rebuilt.")) + Name);
		Commands.Add(FString(TEXT("Rebuilt.")) + Name);
	}
}

bool FDstSkillTreeTest::RunTest(const FString& Command)
{
	using namespace UE::DstSkillProbe;
	// Tags in this uncooked module follow the test fixture convention in DstTestTags.
	static const FGameplayTag Hit = UGameplayTagsManager::Get().AddNativeGameplayTag(TEXT("DstSkillProbe.Event.HitTaken"), TEXT("Test hit"));
	static const FGameplayTag Death = UGameplayTagsManager::Get().AddNativeGameplayTag(TEXT("DstSkillProbe.Event.Death"), TEXT("Test death"));
	FString Parameters = Command;
	const bool bRebuild = Parameters.RemoveFromStart(TEXT("Rebuilt."));
	const FString Folder = TEXT("/Game/DstSkillProbe/Run_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	ON_SCOPE_EXIT
	{
		// The driver registers and dirties new assets even for memory-only builds.
		for (const TCHAR* Object : { TEXT("Rebuilt.Rebuilt"), TEXT("Sword.Sword") })
		{
			if (UStateTree* Asset = FindObject<UStateTree>(nullptr, *(Folder / Object)))
			{
				UPackage* Package = Asset->GetOutermost();
				FAssetRegistryModule::AssetDeleted(Asset);
				UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
				Package->SetDirtyFlag(false);
			}
		}
	};
	TStrongObjectPtr<UStateTree> Tree(CompileSword(*this, Folder, bRebuild));
	if (!Tree.IsValid() || !TestTrue(TEXT("Engine compiled a runnable tree"), Tree->IsReadyToRun())) { return false; }

	FTestWorldWrapper World;
	if (!TestTrue(TEXT("Create test world"), World.CreateTestWorld(EWorldType::Game))) { return false; }
	ADstSkillFighter* Fighter = World.GetTestWorld()->SpawnActor<ADstSkillFighter>();
	if (!TestNotNull(TEXT("Spawn fighter"), Fighter)) { return false; }
	Fighter->GrantActions();
	TStrongObjectPtr<UDstSkillInput> Input(NewObject<UDstSkillInput>(Fighter));
	Input->Fighter = Fighter;
	TArray<FName> Cues;
	Input->OnActionCommitted.BindLambda([&](FName Action, int32 Instance)
	{
		Cues.Add(Action);
		TestEqual(TEXT("Cue belongs to current action instance"), Instance, Fighter->Generation);
		TestTrue(TEXT("Ability active before cue"), Fighter->IsActive(Action));
		TestTrue(TEXT("Input consumed before cue"), Input->Command.IsNone() && Input->Consumed == Cues.Num());
	});
	FStateTreeInstanceData Storage;
	FStateTreeExecutionContext Context(*Fighter, *Tree, Storage);
	Context.SetContextDataByName(TEXT("Input"), FStateTreeDataView(Input.Get()));
	if (!TestTrue(TEXT("Context bound"), Context.IsValid() && Context.AreContextDataViewsValid())) { return false; }
	if (!TestTrue(TEXT("Tree started"), Context.Start() == EStateTreeRunStatus::Running)) { return false; }

	// Check the actual engine leaf, the action owner and the live GAS specs independently.
	auto Expect = [&](FName Expected)
	{
		const TArray<FName> Active = Context.GetActiveStateNames();
		const FName Leaf = Active.IsEmpty() ? NAME_None : Active.Last();
		const FString Sample = FString::Printf(TEXT("%d ms | tree=%s action=%s #%d | attempts=%d consumed=%d commits=%d rejected=%d charges=%d cues=%d"),
			Fighter->Now, *Leaf.ToString(), *Fighter->Current.ToString(), Fighter->Generation, Input->Attempts, Input->Consumed,
			Fighter->Commits, Fighter->Rejections, Fighter->Charges, Cues.Num());
		AddInfo(Sample);
		TestEqual(Sample + TEXT(" one cue per commit"), Cues.Num(), Fighter->Commits);
		TestEqual(Sample + TEXT(" leaf"), Leaf, Expected);
		TestEqual(Sample + TEXT(" action"), Fighter->Current, Expected);
		for (const auto& Spec : Fighter->Specs)
		{
			TestEqual(Sample + TEXT(" active spec ") + Spec.Key.ToString(), Fighter->IsActive(Spec.Key), Spec.Key == Expected);
		}
	};

	auto Step = [&](int32 Now, FName Expected)
	{
		Input->Previous = Fighter->Now;
		Fighter->Now = Now;
		TestTrue(TEXT("Tree remains live"), Context.Tick((Now - Input->Previous) / 1000.f) == EStateTreeRunStatus::Running);
		Expect(Expected);
	};

	Expect(TEXT("Idle"));
	Input->Press(TEXT("Light"), 0);
	Step(1, TEXT("Attack1"));
	const int32 First = Fighter->Generation;
	TestEqual(TEXT("First press consumed"), Input->Consumed, 1);

	if (Parameters == TEXT("Combo"))
	{
		Input->Press(TEXT("Light"), 301);
		Step(301, TEXT("Attack1"));
		Step(420, TEXT("Attack1"));
		Step(421, TEXT("Attack2"));
		TestFalse(TEXT("Ignore late completion of first swing"), Fighter->Complete(First));
		Input->Press(TEXT("Light"), 861);
		Step(861, TEXT("Attack3"));
		TestEqual(TEXT("Three commands"), Input->Consumed, 3);
		TestEqual(TEXT("Three ability commits"), Fighter->Commits, 3);
		TestTrue(TEXT("Finish third attack"), Fighter->Complete(Fighter->Generation));
		Step(900, TEXT("Idle"));
	}
	else if (Parameters == TEXT("ExpiredInput"))
	{
		// The 180 ms lifetime ends exactly when the combo window opens.
		Input->Press(TEXT("Light"), 241);
		Step(241, TEXT("Attack1"));
		Step(421, TEXT("Attack1"));
		Step(570, TEXT("Attack1"));
		TestEqual(TEXT("Expired input never submitted"), Input->Attempts, 1);
		TestTrue(TEXT("First attack completes"), Fighter->Complete(First));
		Step(800, TEXT("Idle"));
	}
	else if (Parameters == TEXT("ClosedWindow"))
	{
		Input->Press(TEXT("Heavy"), 621);
		Step(621, TEXT("Attack1"));
		Input->Press(TEXT("Dodge"), 801);
		Step(801, TEXT("Attack1"));
		TestEqual(TEXT("Neither window accepts its end point"), Input->Attempts, 1);
		TestEqual(TEXT("No charge for late heavy"), Fighter->Charges, 0);
	}
	else if (Parameters == TEXT("CrossedWindow"))
	{
		Input->Press(TEXT("Light"), 351);
		Step(351, TEXT("Attack1"));
		Step(750, TEXT("Attack2"));
		Step(760, TEXT("Attack2"));
		TestEqual(TEXT("A frame spanning the whole window chains once"), Input->Consumed, 2);
	}
	else if (Parameters == TEXT("ExpiredRetry"))
	{
		Input->Press(TEXT("Heavy"), 421);
		Fighter->bDrainOnHeavy = true;
		Step(421, TEXT("Attack1"));
		Step(590, TEXT("Attack1"));
		Fighter->Stamina = 1;
		Step(601, TEXT("Attack1"));
		TestEqual(TEXT("Stamina returned too late for this command"), Input->Attempts, 2);
		TestEqual(TEXT("Expired retry cannot charge"), Fighter->Charges, 0);
	}
	else if (Parameters == TEXT("DodgeCancel"))
	{
		Input->Press(TEXT("Dodge"), 451);
		Step(451, TEXT("Attack1"));
		Step(520, TEXT("Attack1"));
		Step(521, TEXT("Dodge"));
		TestFalse(TEXT("Cancelled attack cannot end dodge"), Fighter->Complete(First));
		Step(540, TEXT("Dodge"));
		TestTrue(TEXT("Finish dodge"), Fighter->Complete(Fighter->Generation));
		Step(710, TEXT("Idle"));
		TestEqual(TEXT("Exactly two commits"), Fighter->Commits, 2);
	}
	else if (Parameters == TEXT("HitInterrupt"))
	{
		Input->Press(TEXT("Heavy"), 421);
		Context.SendEvent(Hit);
		Step(421, TEXT("Hit"));
		TestEqual(TEXT("Hit wins before submitting heavy"), Input->Attempts, 1);
		TestTrue(TEXT("Hit clears buffered command"), Input->Command.IsNone());
		TestTrue(TEXT("Finish hit"), Fighter->Complete(Fighter->Generation));
		Step(500, TEXT("Idle"));
		Input->Press(TEXT("Light"), 510);
		Step(510, TEXT("Attack1"));
		TestFalse(TEXT("Same named action, stale instance"), Fighter->Complete(First));
		Step(520, TEXT("Attack1"));
	}
	else if (Parameters == TEXT("DeathPriority"))
	{
		Input->Press(TEXT("Dodge"), 521);
		Context.SendEvent(Hit);
		Context.SendEvent(Death);
		Step(521, TEXT("Dead"));
		TestFalse(TEXT("Death invalidates previous instance"), Fighter->Complete(First));
		TestFalse(TEXT("No normal completion for death"), Fighter->Complete(Fighter->Generation));
		Input->Press(TEXT("Light"), 531);
		Context.SendEvent(Hit);
		Step(531, TEXT("Dead"));
		TestEqual(TEXT("Neither dodge nor restart committed"), Fighter->Commits, 1);
		TestEqual(TEXT("Death won without entering hit first"), Fighter->Generation, First + 1);
	}
	else if (Parameters == TEXT("RejectAndRetry"))
	{
		Input->Press(TEXT("Heavy"), 421);
		Fighter->bDrainOnHeavy = true;
		Step(421, TEXT("Attack1"));
		TestEqual(TEXT("Rejected during GAS commit"), Fighter->Rejections, 1);
		TestEqual(TEXT("No restart"), Fighter->Generation, First);
		TestEqual(TEXT("Action time did not reset"), Fighter->Started, 1);
		TestEqual(TEXT("Heavy still buffered"), Input->Command, FName("Heavy"));
		TestEqual(TEXT("Not consumed on rejection"), Input->Consumed, 1);
		TestEqual(TEXT("No stamina charged on rejection"), Fighter->Charges, 0);
		TestFalse(TEXT("No early presentation on rejected heavy"), Cues.Contains(TEXT("Heavy")));
		Step(430, TEXT("Attack1"));
		TestEqual(TEXT("Do not retry without resources"), Input->Attempts, 2);
		Fighter->Stamina = 1;
		Step(450, TEXT("Heavy"));
		TestEqual(TEXT("One charge on successful retry"), Fighter->Charges, 1);
		TestEqual(TEXT("No double activation"), Fighter->Commits, 2);
		TestEqual(TEXT("Consume only on success"), Input->Consumed, 2);
		TestTrue(TEXT("Heavy presentation only after successful retry"), Cues.Num() == 2 && Cues.Last() == TEXT("Heavy"));
	}
	else if (Parameters == TEXT("LostPrevious"))
	{
		Input->Press(TEXT("Heavy"), 421);
		Fighter->bDrainOnHeavy = true;
		Fighter->bLosePrevious = true;
		Step(421, TEXT("Recover"));
		TestEqual(TEXT("Commit rejected"), Fighter->Rejections, 1);
		TestEqual(TEXT("No phantom new command"), Input->Consumed, 1);
		TestFalse(TEXT("Cancelled swing cannot finish recovery"), Fighter->Complete(First));
		TestTrue(TEXT("Recovery finished"), Fighter->Complete(Fighter->Generation));
		Step(500, TEXT("Idle"));
	}
	else
	{
		AddError(TEXT("Unknown skill replay: ") + Parameters);
	}
	Context.Stop();
	Input->OnActionCommitted.Unbind();
	Fighter->Interrupt(TEXT("Idle"));
	return !HasAnyErrors();
}
