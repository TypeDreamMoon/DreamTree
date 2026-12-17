// Copyright DreamMoon. All Rights Reserved.

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/Tasks/BTTask_RunStateTree.h"
#include "Compiler/DstCompilerTestSupport.h"
#include "Misc/ScopeExit.h"
#include "StateTreeReference.h"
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
}
