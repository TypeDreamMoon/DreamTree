// Copyright DreamMoon. All Rights Reserved.

#include "Compiler/DstCompilerTestSupport.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Bool.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Object.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Struct.h"
#include "BehaviorTree/BlackboardData.h"
#include "GameFramework/Pawn.h"

namespace UE::DreamStateTree::Tests::Blackboard
{
	// FGeneratedAssets cleans up StateTrees only. Keep these unsaved packages unique even on a rerun.
	struct FBoards
	{
		const FString Root = TEXT("/Temp/DreamStateTreeTests/") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Folder = CompilerSupport::GetReportDir(TEXT("Blackboard"));
		TArray<UBlackboardData*> Created;

		Compiler::FDstFileResult Build(const FString& Name, const FString& Source, TMap<FString, UBlackboardData*>* Check = nullptr)
		{
			Compiler::FDstBuildOptions Options = CompilerSupport::MakeBuildOptions(Folder, !Check, Root / Name);
			Options.CheckBlackboards = Check;
			Compiler::FDstFileResult Result = Compiler::BuildDstText(Folder / (Name + TEXT(".dtr")), Source, Options);
			if (Result.BlackboardAsset)
			{
				Created.AddUnique(Result.BlackboardAsset);
			}
			return Result;
		}

		~FBoards()
		{
			while (!Created.IsEmpty())
			{
				UBlackboardData* Asset = Created.Pop();
				UPackage* Package = Asset->GetPackage();
				FAssetRegistryModule::AssetDeleted(Asset);
				UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
				Package->SetDirtyFlag(false);
			}
		}
	};

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstBlackboardRoundTrip, "DreamStateTree.Compiler.Blackboard.RoundTrip",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstBlackboardRoundTrip::RunTest(const FString& Parameters)
	{
		FBoards Boards;
		const FString Source = TEXT("Blackboard(Name=\"AI/BB_Test\"){Object Target; Actor Enemy; Object(\"/Script/Engine.Pawn\") PawnTarget;")
			TEXT("Class(\"/Script/Engine.Actor\") Type; Vector Goal; Rotator Facing; Int Count; Float Radius; String Label; Name `Target ID`;")
			TEXT("Enum(\"/Script/Engine.ECollisionChannel\") Channel; Struct(\"/Script/CoreUObject.Vector\") Offset;")
			TEXT("Synced Bool Alert [Category=\"Signals\", Description=\"Team's \\\"alert\\\"\\nflag\"];}");
		FString Formatted, Again;
		Lang::FDstDiagnosticSink Sink;
		const FString File = Boards.Folder / TEXT("BB_Test.dtr");
		TestTrue(TEXT("Format"), Compiler::FormatDstText(File, Source, Formatted, Sink));
		TestTrue(TEXT("One line per key"), Formatted.Contains(TEXT("\n    Vector Goal;\n")));
		TestTrue(TEXT("Format again"), Compiler::FormatDstText(File, Formatted, Again, Sink));
		TestEqual(TEXT("Stable formatting"), Again, Formatted);

		const auto Built = Boards.Build(TEXT("BB_Test"), Formatted);
		UBlackboardData* Board = Built.BlackboardAsset;
		if (!TestTrue(*CompilerSupport::DescribeErrors(Built.Diagnostics), Built.Succeeded() && Board && Built.GetAsset() == Board))
		{
			return false;
		}
		const FBlackboardEntry* Pawn = Board->GetKey(Board->GetKeyID(TEXT("PawnTarget")));
		const auto* Object = Pawn ? Cast<UBlackboardKeyType_Object>(Pawn->KeyType) : nullptr;
		TestTrue(TEXT("Object base class"), Object && Object->BaseClass == APawn::StaticClass());
		const FBlackboardEntry* Offset = Board->GetKey(Board->GetKeyID(TEXT("Offset")));
		TestTrue(TEXT("Struct memory initialized"), Offset && Offset->KeyType && Offset->KeyType->GetValueSize() == sizeof(FVector));
		TestTrue(TEXT("Instance synchronization"), Board->HasSynchronizedKeys() && Board->IsKeyInstanceSynced(Board->GetKeyID(TEXT("Alert"))));

		FString Extracted;
		if (!TestTrue(TEXT("Decompile"), Compiler::DecompileDstBlackboard(*Board, Extracted, Sink)))
		{
			AddError(CompilerSupport::DescribeErrors(Sink));
			return false;
		}
		TestTrue(TEXT("Preserve escaped metadata"), Extracted.Contains(TEXT("Description=\"Team's \\\"alert\\\"\\nflag\"")));
		const auto Rebuilt = Boards.Build(TEXT("BB_Test"), Extracted);
		TestTrue(TEXT("Rebuild the same object"), Rebuilt.Succeeded() && Rebuilt.BlackboardAsset == Board);
		TestTrue(TEXT("Decompile again"), Compiler::DecompileDstBlackboard(*Board, Again, Sink));
		TestEqual(TEXT("Stable decompilation"), Again, Extracted);

		const FBlackboardEntry* Alert = Board->GetKey(Board->GetKeyID(TEXT("Alert")));
		auto* Flag = Alert ? Cast<UBlackboardKeyType_Bool>(Alert->KeyType) : nullptr;
		if (!TestNotNull(TEXT("Alert is a Bool"), Flag))
		{
			return false;
		}
		Flag->bDefaultValue = true;
		TestFalse(TEXT("Never silently reset a custom default"), Compiler::DecompileDstBlackboard(*Board, Again, Sink));
		TestTrue(TEXT("No partial output"), Again.IsEmpty() && Sink.HasErrors());
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstBlackboardInheritance, "DreamStateTree.Compiler.Blackboard.Inheritance",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstBlackboardInheritance::RunTest(const FString& Parameters)
	{
		FBoards Boards;
		const FString Base = TEXT("Blackboard(Name=\"BB_Base\"){ Synced Actor Enemy; }");
		const FString Child = TEXT("Blackboard(Name=\"BB_Child\", Parent=\"BB_Base\"){ Vector Goal; }");
		TMap<FString, UBlackboardData*> Check;
		const auto Preview = Boards.Build(TEXT("BB_Base"), Base, &Check);
		const auto Derived = Boards.Build(TEXT("BB_Child"), Child, &Check);
		TestTrue(TEXT("Batch preview supports inheritance"), Preview.Succeeded() && Derived.Succeeded() && Check.Num() == 2);
		TestTrue(TEXT("Check has no generated assets"), !Preview.GetAsset() && !Derived.GetAsset() && Boards.Created.IsEmpty());
		TestNull(TEXT("Check never creates the target package"), FindPackage(nullptr, *(Boards.Root / TEXT("BB_Base"))));

		const auto Parent = Boards.Build(TEXT("BB_Base"), Base);
		const auto Result = Boards.Build(TEXT("BB_Child"), Child);
		UBlackboardData* Board = Result.BlackboardAsset;
		if (!TestTrue(*CompilerSupport::DescribeErrors(Result.Diagnostics), Parent.Succeeded() && Result.Succeeded()
			&& Board && Board->Parent && Board->Parent == Parent.BlackboardAsset))
		{
			return false;
		}
		TestTrue(TEXT("Inherited key IDs and sync state"), Board->Keys.Num() == 1 && Board->HasSynchronizedKeys()
			&& Board->GetKeyID(TEXT("Enemy")) != FBlackboard::InvalidKey
			&& Board->GetKeyID(TEXT("Goal")) == Board->GetFirstKeyID());
		FString Text;
		Lang::FDstDiagnosticSink Sink;
		TestTrue(TEXT("Decompile child"), Compiler::DecompileDstBlackboard(*Board, Text, Sink));
		TestTrue(TEXT("Print parent path and local keys only"), Text.Contains(Parent.BlackboardAsset->GetPathName())
			&& Text.Contains(TEXT("Vector Goal;")) && !Text.Contains(TEXT("Enemy;")));
		TestTrue(TEXT("Rebuild child"), Boards.Build(TEXT("BB_Child"), Text).BlackboardAsset == Board);

		const auto Duplicate = Boards.Build(TEXT("BB_Child"), Child.Replace(TEXT("Goal"), TEXT("enemy")));
		TestTrue(TEXT("Reject inherited duplicate before changing the asset"), !Duplicate.Succeeded() && !Duplicate.BlackboardAsset
			&& Board->Keys.Num() == 1 && Board->Keys[0].EntryName == TEXT("Goal"));
		const auto Cycle = Boards.Build(TEXT("BB_Base"), TEXT("Blackboard(Name=\"BB_Base\", Parent=\"BB_Child\"){}"));
		TestTrue(TEXT("Reject indirect parent cycle"), !Cycle.Succeeded() && !Parent.BlackboardAsset->Parent);
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstBlackboardErrors, "DreamStateTree.Compiler.Blackboard.Errors",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstBlackboardErrors::RunTest(const FString& Parameters)
	{
		FBoards Boards;
		TMap<FString, UBlackboardData*> Check;
		for (const TCHAR* Bad : { TEXT("Int X; Bool x;"), TEXT("Bool None;"), TEXT("Enum E;"), TEXT("Float Missing"),
			TEXT("Unknown Value;"), TEXT("Int(\"/Script/Engine.Pawn\") Id;"), TEXT("Object(\"/Script/CoreUObject.Vector\") Target;") })
		{
			const FString Text = FString::Printf(TEXT("Blackboard(Name=\"Invalid\")\n{\n    %s\n}"), Bad);
			const auto Result = Boards.Build(TEXT("Invalid"), Text, &Check);
			const Lang::FDstDiagnostic* Error = Result.Diagnostics.FirstError();
			TestTrue(Bad, !Result.Succeeded() && Error && Error->Code.StartsWith(TEXT("DST94")) && Error->Span.Line >= 3);
		}
		TestTrue(TEXT("No preview for invalid documents"), Check.IsEmpty());
		return true;
	}
}
