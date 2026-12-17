// Copyright DreamMoon. All Rights Reserved.

#include "Compiler/DstCompilerTestSupport.h"
#include "BehaviorTree/BehaviorTree.h"
#include "Misc/ScopeExit.h"

namespace UE::DreamStateTree::Tests::DualDriver
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOverride, "DreamStateTree.Compiler.Portable.Driver.Override",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FOverride::RunTest(const FString& Parameters)
	{
		const FString Root = CompilerSupport::GetReportDir(TEXT("DualDriver"));
		const FString File = Root / TEXT("One.dtr");
		const FString Name = TEXT("DreamTreeTests/One_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Source = FString::Printf(TEXT("Tree(Name=\"%s\", Backend=StateTree) { Sequence Run { do Wait(0.2) } }"), *Name);
		const FString Package = TEXT("/Game/") + Name;
		CompilerSupport::FGeneratedAssets StateAssets;
		StateAssets.Track(Package + TEXT("_ST"));
		auto Options = CompilerSupport::MakeBuildOptions(Root, true);
		Options.BackendOverride = TEXT("StateTree");
		const auto ST = Compiler::BuildDstText(File, Source, Options);
		Options.BackendOverride = TEXT("BehaviorTree");
		const auto BT = Compiler::BuildDstText(File, Source, Options);
		ON_SCOPE_EXIT
		{
			if (UBehaviorTree* Asset = BT.BehaviorAsset)
			{
				UPackage* Owner = Asset->GetPackage();
				FAssetRegistryModule::AssetDeleted(Asset);
				UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
				Owner->SetDirtyFlag(false);
			}
		};
		TestTrue(TEXT("ST override has its own output"), ST.Succeeded() && ST.Generated.IsSet() && ST.GetAsset()
			&& ST.GetAsset()->GetPackage()->GetName() == Package + TEXT("_ST"));
		TestTrue(TEXT("BT override has its own output"), BT.Succeeded() && BT.BehaviorAsset
			&& BT.GetAsset()->GetPackage()->GetName() == Package + TEXT("_BT"));
		TestNull(TEXT("No output at original name"), FindPackage(nullptr, *Package));
		Options.bGenerate = false;
		TestFalse(TEXT("Native document is not portable"), Compiler::BuildDstText(File,
			TEXT("StateTree(Name=\"AI/Example\", Schema=Component) { State Root { do Delay(0.1) } }"), Options).Succeeded());
		Options.BackendOverride = TEXT("StateTree");
		TestFalse(TEXT("Blackboard cannot silently disappear"), Compiler::BuildDstText(File,
			TEXT("Tree(Name=\"AI/BT\", Backend=BehaviorTree, Blackboard=BB) { Sequence Run { do Wait(1) } }"), Options).Succeeded());
		return !HasAnyErrors();
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBatch, "DreamStateTree.Compiler.Portable.Driver.Batch",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FBatch::RunTest(const FString& Parameters)
	{
		const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Root = CompilerSupport::GetReportDir(TEXT("DualDriver")) / Id;
		IFileManager::Get().MakeDirectory(*Root, true);
		TArray<FString> Files;
		ON_SCOPE_EXIT
		{
			for (const FString& File : Files) { IFileManager::Get().Delete(*File); }
			IFileManager::Get().DeleteDirectory(*Root, false, false);
		};
		auto Add = [&](const TCHAR* Filename, FString Source)
		{
			Files.Add(Root / Filename);
			Source.ReplaceInline(TEXT("@"), *Id);
			return FFileHelper::SaveStringToFile(Source, *Files.Last(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		};
		if (!Add(TEXT("A.dtr"), TEXT("BehaviorTree(Name=\"@/Tree\", Blackboard=Child) { Sequence Root { do MoveTo(Key=Target, AcceptableRadius=BB.Radius) } }"))
			|| !Add(TEXT("B.dtr"), TEXT("Blackboard(Name=\"@/Child\", Parent=\"Base\") { Float Radius; }"))
			|| !Add(TEXT("C.dtr"), TEXT("Blackboard(Name=\"@/Base\") { Actor Target; }"))) { return false; }

		Compiler::FDstBuildOptions Options = CompilerSupport::MakeBuildOptions(Root, false);
		Compiler::FDstSourceIndex Index;
		Index.Scan(Options.Roots);
		TestEqual(TEXT("Changing a parent reaches both the child and the tree"), Index.FindDependents(Files.Last()).Num(), 2);
		const auto Results = Compiler::BuildDstFiles(Files, Options);
		if (!TestEqual(TEXT("All sources checked"), Results.Num(), 3)) { return false; }
		for (int32 I = 0; I < Results.Num(); ++I)
		{
			const auto& Result = Results[I];
			TestTrue(*CompilerSupport::DescribeErrors(Result.Diagnostics), Result.Succeeded());
			TestEqual(TEXT("Checks providers first"), FPaths::GetCleanFilename(Result.FilePath), FPaths::GetCleanFilename(Files[2 - I]));
			TestNull(TEXT("Check publishes nothing"), Result.GetAsset());
		}
		const FString Base = TEXT("/Game/") + Id + TEXT("/Base");
		TestNull(TEXT("No package created"), FindPackage(nullptr, *Base));
		if (!Add(TEXT("D.dtr"), TEXT("Blackboard(Name=\"@/Base\") { Vector Other; }"))) { return false; }
		Options.bGenerate = true;
		const auto Blocked = Compiler::BuildDstFiles(Files, Options);
		TestEqual(TEXT("Every affected document gets an error"), Blocked.Num(), 4);
		for (const auto& Result : Blocked)
		{
			TestTrue(TEXT("Duplicate outputs cannot overwrite one another or feed a consumer"), !Result.Succeeded() && !Result.GetAsset());
		}
		TestNull(TEXT("Conflict creates no asset package"), FindPackage(nullptr, *Base));
		return !HasAnyErrors();
	}
}
