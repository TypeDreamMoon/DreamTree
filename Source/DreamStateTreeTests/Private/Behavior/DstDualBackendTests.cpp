// Copyright DreamMoon. All Rights Reserved.

#include "Algo/Find.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "Compiler/DstCompilerTestSupport.h"
#include "Engine/World.h"
#include "Fixtures/DstTestExecutionLog.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "StateTreeExecutionContext.h"
#include "StateTreeInstanceData.h"
#include "Tests/AutomationCommon.h"

namespace UE::DreamStateTree::Tests::Dual
{
	struct FScenario
	{
		const TCHAR* Name;
		const TCHAR* Body;
		const TCHAR* ExpectedTrace;
		EStateTreeRunStatus ExpectedStatus;
	};

	// SingleRun stops the BT without exposing a root result. The trailing probe observes whether
	// the selector propagated success to its enclosing sequence. Check ST's return value as well.
	static constexpr FScenario Scenarios[] = {
		{
			TEXT("Sequence"),
			TEXT(R"DST(Selector Root {
				Sequence Patrol {
					do DstDualProbe(Label = "Start")
					do DstDualProbe(Label = "Finish")
				}
				do DstDualProbe(Label = "Skipped")
			})DST"),
			TEXT("Start: Success\nFinish: Success\n"), EStateTreeRunStatus::Succeeded
		},
		{
			TEXT("Fallback"),
			TEXT(R"DST(Sequence Root {
				Selector Choose {
					Sequence Patrol {
						do DstDualProbe(Label = "Start")
						do DstDualProbe(Label = "Blocked", Outcome = Failure)
						do DstDualProbe(Label = "Skipped")
					}
					do DstDualProbe(Label = "Recover")
				}
				do DstDualProbe(Label = "Finish")
			})DST"),
			TEXT("Start: Success\nBlocked: Failure\nRecover: Success\nFinish: Success\n"), EStateTreeRunStatus::Succeeded
		},
		{
			TEXT("AllFailed"),
			TEXT(R"DST(Sequence Root {
				Selector Choose {
					do DstDualProbe(Label = "First", Outcome = Failure)
					do DstDualProbe(Label = "Second", Outcome = Failure)
				}
				do DstDualProbe(Label = "Skipped")
			})DST"),
			TEXT("First: Failure\nSecond: Failure\n"), EStateTreeRunStatus::Failed
		},
		{
			TEXT("Cancel"),
			TEXT(R"DST(Selector Root {
				Sequence Patrol {
					do DstDualProbe(Label = "Start")
					do DstDualProbe(Label = "Pending", Outcome = Hold)
					do DstDualProbe(Label = "Skipped")
				}
				do DstDualProbe(Label = "SkippedFallback")
			})DST"),
			TEXT("Start: Success\nPending: Hold\nPending: Abort\n"), EStateTreeRunStatus::Stopped
		},
		{
			TEXT("Wait"),
			TEXT(R"DST(Selector Root {
				Sequence Patrol {
					do Wait(0.3)
					do Wait(Duration = 0.5)
				}
				do Wait(1)
			})DST"),
			TEXT(""), EStateTreeRunStatus::Succeeded
		},
	};

	IMPLEMENT_COMPLEX_AUTOMATION_TEST(FDstDualBackendTest, "DreamStateTree.Behavior.Dual",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	void FDstDualBackendTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
	{
		for (const FScenario& Scenario : Scenarios)
		{
			Names.Add(Scenario.Name);
			Commands.Add(Scenario.Name);
		}
	}

	bool FDstDualBackendTest::RunTest(const FString& Command)
	{
		const FScenario* Scenario = Algo::FindBy(Scenarios, Command, &FScenario::Name);
		if (!TestNotNull(TEXT("Known replay"), Scenario))
		{
			return false;
		}

		const FString Folder = CompilerSupport::GetGeneratedPackagePath(TEXT("Dual_") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
		const FString Root = FPaths::ProjectDir() / TEXT("DTree");
		auto Build = [&](const TCHAR* Backend)
		{
			const FString Text = FString::Printf(TEXT("Tree(Name=\"AI/T\", Backend=%s)\n{\n%s\n}\n"), Backend, Scenario->Body);
			const FString Path = Folder / FString::Printf(TEXT("%s.%s"), Backend, Backend);
			return Compiler::BuildDstText(Root / TEXT("T.dtr"), Text, CompilerSupport::MakeBuildOptions(Root, true, Path));
		};

		// Both builds are memory-only. Release the registered assets after the test world has shut down.
		ON_SCOPE_EXIT
		{
			for (const TCHAR* Object : { TEXT("BehaviorTree.BehaviorTree"), TEXT("StateTree.StateTree") })
			{
				if (UObject* Asset = FindObject<UObject>(nullptr, *(Folder / Object)))
				{
					UPackage* Package = Asset->GetOutermost();
					FAssetRegistryModule::AssetDeleted(Asset);
					UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
					Package->SetDirtyFlag(false);
				}
			}
		};
		const Compiler::FDstFileResult BT = Build(TEXT("BehaviorTree"));
		const Compiler::FDstFileResult ST = Build(TEXT("StateTree"));
		if (!BT.Succeeded() || !BT.BehaviorAsset)
		{
			AddError(TEXT("BehaviorTree build failed: ") + CompilerSupport::DescribeErrors(BT.Diagnostics));
		}
		if (!ST.Succeeded() || !ST.Generated.IsSet() || !ST.Generated->Asset || !ST.Generated->Asset->IsReadyToRun())
		{
			AddError(TEXT("StateTree build failed or is not runnable: ") + CompilerSupport::DescribeErrors(ST.Diagnostics));
		}
		if (HasAnyErrors())
		{
			return false;
		}

		FTestWorldWrapper World;
		if (!TestTrue(TEXT("Create game world"), World.CreateTestWorld(EWorldType::Game))
			|| !TestTrue(TEXT("Create AI system"), World.GetTestWorld()->CreateAISystem() != nullptr))
		{
			return false;
		}
		AActor* Owner = World.GetTestWorld()->SpawnActor<AActor>();
		if (!TestNotNull(TEXT("Spawn owner"), Owner))
		{
			return false;
		}

		constexpr float Step = 0.01f;
		const bool bCancel = Scenario->ExpectedStatus == EStateTreeRunStatus::Stopped;
		const int32 Limit = bCancel ? 8 : 150;
		FExecutionLog& Log = FExecutionLog::Get();
		Log.Reset();
		UBehaviorTreeComponent* Brain = NewObject<UBehaviorTreeComponent>(Owner);
		Brain->RegisterComponent();
		Brain->StartTree(*BT.BehaviorAsset, EBTExecutionMode::SingleRun);
		TestTrue(TEXT("BT started"), Brain->IsRunning());
		int32 BTTicks = 0;
		while (Brain->IsRunning() && BTTicks < Limit)
		{
			Brain->TickComponent(Step, LEVELTICK_All, nullptr);
			++BTTicks;
		}
		TestEqual(TEXT("BT running before stop only for cancellation"), Brain->IsRunning(), bCancel);
		if (bCancel)
		{
			TestEqual(TEXT("BT task still pending"), Log.ToString(), FString(TEXT("Start: Success\nPending: Hold\n")));
		}
		if (Brain->IsRunning())
		{
			Brain->StopTree(EBTStopMode::Safe);
			TestFalse(TEXT("BT stopped"), Brain->IsRunning());
		}
		const FString BTTrace = Log.ToString();
		TestEqual(TEXT("BT task order"), BTTrace, FString(Scenario->ExpectedTrace));

		Log.Reset();
		FStateTreeInstanceData Storage;
		FStateTreeExecutionContext Context(*Owner, *ST.Generated->Asset, Storage);
		Context.SetContextDataByName(TEXT("Actor"), FStateTreeDataView(Owner));
		if (!TestTrue(TEXT("ST component context bound"), Context.IsValid() && Context.AreContextDataViewsValid()))
		{
			return false;
		}
		EStateTreeRunStatus Status = Context.Start();
		int32 STTicks = 0;
		while (Status == EStateTreeRunStatus::Running && STTicks < Limit)
		{
			Status = Context.Tick(Step);
			++STTicks;
		}
		TestEqual(TEXT("ST running before stop only for cancellation"), Status == EStateTreeRunStatus::Running, bCancel);
		if (bCancel)
		{
			TestEqual(TEXT("ST task still pending"), Log.ToString(), FString(TEXT("Start: Success\nPending: Hold\n")));
		}
		if (Status == EStateTreeRunStatus::Running)
		{
			Status = Context.Stop();
		}
		TestEqual(TEXT("ST terminal result"), Status, Scenario->ExpectedStatus);
		const FString STTrace = Log.ToString();
		TestEqual(TEXT("ST task order"), STTrace, FString(Scenario->ExpectedTrace));
		TestEqual(TEXT("Same observable actions on both backends"), STTrace, BTTrace);
		AddInfo(FString::Printf(TEXT("BT (%d ticks)\n%sST (%d ticks)\n%s"), BTTicks, *BTTrace, STTicks, *STTrace));

		if (Command == TEXT("Wait"))
		{
			// Allow discrete tick rounding and branch changes. Neither a single wait nor the fallback fits this window.
			TestTrue(TEXT("BT waits for 0.3 + 0.5 seconds"), FMath::IsNearlyEqual(BTTicks * Step, 0.8f, 0.08f));
			TestTrue(TEXT("ST waits for 0.3 + 0.5 seconds"), FMath::IsNearlyEqual(STTicks * Step, 0.8f, 0.08f));
		}
		return !HasAnyErrors();
	}
}
