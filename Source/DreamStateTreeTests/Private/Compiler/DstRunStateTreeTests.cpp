// Copyright DreamMoon. All Rights Reserved.

#include "AIController.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "BehaviorTree/Tasks/BTTask_RunStateTree.h"
#include "Compiler/DstCompilerTestSupport.h"
#include "Engine/World.h"
#include "Fixtures/DstTestExecutionLog.h"
#include "GameFramework/Pawn.h"
#include "Misc/ScopeExit.h"
#include "StateTreeReference.h"
#include "Tests/AutomationCommon.h"
#include "UObject/UnrealType.h"

namespace UE::DreamStateTree::Tests::RunStateTree
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstRunStateTreeBatchTest, "DreamStateTree.Compiler.Portable.BehaviorTree.RunStateTree",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstRunStateTreeBatchTest::RunTest(const FString& Parameters)
	{
		const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Dir = CompilerSupport::NormalizeDirectory(FPaths::ProjectDir() / TEXT(".tmp") / (TEXT("RunStateTree_") + Id));
		const TArray<FString> Files{Dir / TEXT("BT.dtr"), Dir / TEXT("ST.dtr")};
		const FString Folder = TEXT("DreamStateTreeTests/Generated/Bridge_") + Id;
		const FString Child = TEXT("ST_") + Id;
		const FString ChildPath = Folder / Child;
		const FString Target = TEXT("/Game/") + ChildPath + TEXT(".") + Child;
		const FString Parent = TEXT("/Game/") + Folder + TEXT("/BT.BT");
		if (!TestTrue(TEXT("Create isolated source folder"), IFileManager::Get().MakeDirectory(*Dir, true))) return false;
		ON_SCOPE_EXIT
		{
			for (const FString& Path : {Parent, Target})
			{
				if (UObject* Asset = FindObject<UObject>(nullptr, *Path))
				{
					UPackage* Package = Asset->GetPackage();
					FAssetRegistryModule::AssetDeleted(Asset);
					UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
					Package->SetDirtyFlag(false);
				}
			}
			for (const FString& File : Files) IFileManager::Get().Delete(*File);
			IFileManager::Get().DeleteDirectory(*Dir, false, false);
		};

		const FString Source = FString::Printf(TEXT("BehaviorTree(Name=\"%s/BT\") { Sequence Root { ")
			TEXT("do RunStateTree(StateTree = Path(Game, \"%s\")(Range = 88)) do RunStateTree(%s) } }"),
			*Folder, *ChildPath, *Child);
		const FString State = FString::Printf(TEXT("StateTree(Name=\"%s\", Schema=AIComponent) ")
			TEXT("{ Parameters = { float Range = 4; } State Root { do Delay(0.1) } }"), *ChildPath);
		auto Write = [&](const FString& BehaviorText, const FString& StateText)
		{
			return TestTrue(TEXT("Write test source pair"),
				FFileHelper::SaveStringToFile(BehaviorText, *Files[0], FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
				&& FFileHelper::SaveStringToFile(StateText, *Files[1], FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
		};
		auto Batch = [&](bool bGenerate)
		{
			return Compiler::BuildDstFiles(Files, CompilerSupport::MakeBuildOptions(Dir, bGenerate));
		};
		auto Succeeded = [&](const TArray<Compiler::FDstFileResult>& Results)
		{
			if (!TestEqual(TEXT("Both sources processed"), Results.Num(), 2)) return false;
			for (const auto& Result : Results)
			{
				if (!Result.Succeeded()) AddError(CompilerSupport::DescribeErrors(Result.Diagnostics));
			}
			return !HasAnyErrors();
		};

		if (!Write(Source, State)) return false;
		const auto Checked = Batch(false);
		if (!Succeeded(Checked)) return false;
		TestTrue(TEXT("Cold check visits StateTree first without generating assets"),
			Checked[0].Lowered.IsSet() && !Checked[0].GetAsset() && !Checked[1].GetAsset()
			&& !FindObject<UObject>(nullptr, *Target) && !FindObject<UObject>(nullptr, *Parent));

		if (!Write(Source.Replace(TEXT("Range = 88"), TEXT("Range = \"wrong type\"")), State)) return false;
		const auto Invalid = Batch(false);
		TestTrue(TEXT("Cold check validates parameter types"), Invalid.Num() == 2 && Invalid[1].Diagnostics.FirstError()
			&& Invalid[1].Diagnostics.FirstError()->Code == TEXT("DST9307"));

		if (!Write(Source, State)) return false;
		const auto Built = Batch(true);
		if (!Succeeded(Built)) return false;
		const UStateTree* Tree = Cast<UStateTree>(Built[0].GetAsset());
		UBehaviorTree* Behavior = Built[1].BehaviorAsset;
		if (!TestTrue(TEXT("Compiled AI StateTree and its behavior parent"), Tree && Tree->IsReadyToRun() && Behavior)) return false;
		auto Verify = [&]()
		{
			const auto* Root = Behavior->RootNode.Get();
			if (!TestTrue(TEXT("Two native tasks"), Root && Root->Children.Num() == 2)) return;
			const FStructProperty* Field = FindFProperty<FStructProperty>(UBTTask_RunStateTree::StaticClass(), TEXT("StateTreeRef"));
			for (int32 Index = 0; Index < 2; ++Index)
			{
				const auto* Task = Cast<UBTTask_RunStateTree>(Root->Children[Index].ChildTask);
				if (!TestTrue(TEXT("RunStateTree task"), Task && Field)) return;
				const auto* Ref = Field->ContainerPtrToValuePtr<FStateTreeReference>(Task);
				TestTrue(TEXT("Task references generated StateTree"), Ref->GetStateTree() == Tree);
				const auto Value = Ref->GetParameters().GetValueFloat(TEXT("Range"));
				TestTrue(TEXT("Per-task override and inherited default"), Value.HasValue() && Value.GetValue() == (Index == 0 ? 88.f : 4.f));
			}
		};
		Verify();

		FString Text;
		Lang::FDstDiagnosticSink Sink;
		if (!Compiler::DecompileDstBehaviorTree(*Behavior, Text, Sink))
		{
			AddError(CompilerSupport::DescribeErrors(Sink));
			return false;
		}
		TestTrue(TEXT("Decompiled override"), Text.Contains(TEXT("Range = 88")));
		const auto Rebuilt = Compiler::BuildDstText(Files[0], Text, CompilerSupport::MakeBuildOptions(Dir, true, Parent));
		if (!TestTrue(TEXT("Rebuild in place: ") + CompilerSupport::DescribeErrors(Rebuilt.Diagnostics),
			Rebuilt.Succeeded() && Rebuilt.BehaviorAsset == Behavior)) return false;
		Verify();

		// The saved declaration changed. Do not let the previous compiled asset mask the mismatch.
		if (!Write(Source, State.Replace(TEXT("AIComponent"), TEXT("Component")))) return false;
		const auto WrongSchema = Batch(false);
		TestTrue(TEXT("Current source schema wins over an old compiled target"),
			WrongSchema.Num() == 2 && WrongSchema[1].Diagnostics.FirstError() && WrongSchema[1].Diagnostics.FirstError()->Code == TEXT("DST9305"));
		return !HasAnyErrors();
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstHybridExecutionTest, "DreamStateTree.Compiler.Portable.BehaviorTree.HybridExecution",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstHybridExecutionTest::RunTest(const FString& Parameters)
	{
		const FString Folder = TEXT("DreamStateTreeTests/Generated/Hybrid_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Sources = FPaths::ProjectDir() / TEXT("DTree");
		TArray<FString> Objects;
		FExecutionLog& Log = FExecutionLog::Get();
		ON_SCOPE_EXIT
		{
			Log.Reset();
			for (int32 Index = Objects.Num() - 1; Index >= 0; --Index)
			{
				if (UObject* Asset = FindObject<UObject>(nullptr, *Objects[Index]))
				{
					UPackage* Package = Asset->GetPackage();
					FAssetRegistryModule::AssetDeleted(Asset);
					UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
					Package->SetDirtyFlag(false);
				}
			}
		};
		FTestWorldWrapper World;
		if (!TestTrue(TEXT("Create game world"), World.CreateTestWorld(EWorldType::Game))
			|| !TestNotNull(TEXT("Create AI system"), World.GetTestWorld()->CreateAISystem())) return false;
		AAIController* Controller = World.GetTestWorld()->SpawnActor<AAIController>();
		APawn* Pawn = World.GetTestWorld()->SpawnActor<APawn>();
		if (!TestNotNull(TEXT("AI controller"), Controller) || !TestNotNull(TEXT("Pawn"), Pawn)) return false;
		Controller->Possess(Pawn);
		UBehaviorTreeComponent* Brain = NewObject<UBehaviorTreeComponent>(Controller);
		Controller->BrainComponent = Brain;
		Brain->RegisterComponent();
		if (!TestTrue(TEXT("AIComponent context"), Brain->GetAIOwner() == Controller && Controller->GetPawn() == Pawn)) return false;

		auto Build = [&](const FString& Name, const FString& Text)
		{
			Objects.Add(TEXT("/Game/") + Folder / Name + TEXT(".") + Name);
			return Compiler::BuildDstText(Sources / (Name + TEXT(".dtr")), Text,
				CompilerSupport::MakeBuildOptions(Sources, true, Objects.Last()));
		};
		for (const bool bCancel : {false, true})
		{
			const FString Child = bCancel ? TEXT("ST_Hold") : TEXT("ST_Return");
			const auto ST = Build(Child, FString::Printf(TEXT("Tree(Name=\"AI/Child\", Backend=StateTree, Schema=AIComponent) ")
				TEXT("{ Sequence Root { do Wait(0.06) do DstDualProbe(Label = \"Nested\", Outcome = %s) } }"),
				bCancel ? TEXT("Hold") : TEXT("Success")));
			if (!TestTrue(TEXT("Build AI tree: ") + CompilerSupport::DescribeErrors(ST.Diagnostics), ST.Succeeded() && ST.GetAsset())) return false;
			const auto BT = Build(bCancel ? TEXT("BT_Stop") : TEXT("BT_Return"),
				FString::Printf(TEXT("BehaviorTree(Name=\"AI/Parent\") { Sequence Parent { ")
					TEXT("do DstDualProbe(Label = \"Before\") do RunStateTree(StateTree = Path(Game, \"%s\")) ")
					TEXT("do DstDualProbe(Label = \"After\") } }"), *(Folder / Child)));
			if (!TestTrue(TEXT("Build behavior parent: ") + CompilerSupport::DescribeErrors(BT.Diagnostics),
				BT.Succeeded() && BT.BehaviorAsset)) return false;

			// Only tick the native BT. The RunStateTree task must supply both context objects,
			// tick the child's delay and propagate either its success or the parent's stop.
			Log.Reset();
			Brain->StartTree(*BT.BehaviorAsset, EBTExecutionMode::SingleRun);
			int32 Ticks = 0;
			while (Brain->IsRunning() && Ticks < 80)
			{
				Brain->TickComponent(0.01f, LEVELTICK_All, nullptr);
				++Ticks;
				if (Ticks == 3) TestEqual(TEXT("Parent waits for the child delay"), Log.ToString(), FString(TEXT("Before: Success\n")));
				if (bCancel && Log.Contains(TEXT("Nested"), TEXT("Hold"))) break;
			}
			TestTrue(TEXT("Delay crosses multiple BT ticks"), Ticks >= 5 && Ticks < 80);
			TestEqual(TEXT("Only the held child is still active"), Brain->IsRunning(), bCancel);
			if (bCancel)
			{
				TestEqual(TEXT("No parent continuation before stop"), Log.ToString(), FString(TEXT("Before: Success\nNested: Hold\n")));
			}
			if (Brain->IsRunning()) Brain->StopTree(EBTStopMode::Safe);
			TestFalse(TEXT("Behavior tree stopped"), Brain->IsRunning());
			const FString Expected = bCancel ? TEXT("Before: Success\nNested: Hold\nNested: Abort\n")
				: TEXT("Before: Success\nNested: Success\nAfter: Success\n");
			TestEqual(TEXT("Parent and child trace"), Log.ToString(), Expected);
			AddInfo(FString::Printf(TEXT("RunStateTree (%d BT ticks)\n%s"), Ticks, *Log.ToString()));
		}
		return !HasAnyErrors();
	}
}
