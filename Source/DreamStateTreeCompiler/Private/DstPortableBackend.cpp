// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBackend.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "DstDriverPrivate.h"
#include "Lang/DstToken.h"
#include "Misc/PackageName.h"
#include "StateTree.h"

namespace UE::DreamStateTree::Compiler
{
	UObject* FDstFileResult::GetAsset() const
	{
		if (BehaviorAsset) { return BehaviorAsset; }
		if (BlackboardAsset) { return BlackboardAsset; }
		return Generated.IsSet() ? Generated->Asset : nullptr;
	}

	bool IsDstBlackboard(const Lang::FDstSourceText& Source)
	{
		if (!Source.GetText().Contains(TEXT("Blackboard"), ESearchCase::CaseSensitive)) { return false; }
		Lang::FDstDiagnosticSink Ignore;
		return Lang::LexDst(Source, Ignore)[0].IsIdentifier(TEXT("Blackboard"));
	}

	FString DstOutputPath(const FString& Name)
	{
		return Name.StartsWith(TEXT("/")) ? DriverPrivate::ToDstObjectPath(Name) : DriverPrivate::MakeDstDocumentAssetPath(Name, {});
	}

	// true means the document was handled, including any errors. Never retry a broken tree as a legacy document.
	bool TryBuildDstAdditional(FDstFileResult& Result, const FDstBuildOptions& Options)
	{
		const Lang::FDstSourceText& Source = Result.Unit->MainSource;
		const bool bBoard = IsDstBlackboard(Source);
		if (!bBoard && !Lang::IsDstPortable(Source.GetText())) { return false; }
		auto& Sink = Result.Diagnostics;
		Lang::FDstPortableTree Tree;
		if (bBoard)
		{
			FString Parent;
			if (!ReadDstBlackboardHeader(Source, Tree.Name, Parent, Sink)) { return true; }
		}
		else if (!Lang::ParseDstPortable(Source, Tree, Sink)) { return true; }

		const FString Path = Options.OverrideAssetPath.IsEmpty() ? DstOutputPath(Tree.Name) : DriverPrivate::ToDstObjectPath(Options.OverrideAssetPath);
		const FString Package = FPackageName::ObjectPathToPackageName(Path);
		if (Path.IsEmpty() || (!FPackageName::IsValidLongPackageName(Package) && !Package.StartsWith(TEXT("/Temp/")))
			|| FPackageName::GetShortName(Package) != FPackageName::ObjectPathToObjectName(Path))
		{
			Sink.Error(TEXT("DST9101"), {}, FString::Printf(TEXT("Invalid tree asset path '%s'."), *Path));
			return true;
		}
		if (Sink.HasErrors()) { return true; }

		bool bOk = false;
		if (bBoard) { bOk = BuildDstBlackboard(Source, Path, Options, Result); }
		else if (Tree.Backend == TEXT("StateTree")) { bOk = BuildDstPortableStateTree(Tree, Path, Options, Result); }
		else if (Tree.Backend == TEXT("BehaviorTree")) { bOk = BuildDstBehaviorTree(Tree, Path, Options, Result); }
		if ((!bOk || (Options.bGenerate && !Result.GetAsset())) && !Sink.HasErrors())
		{
			Sink.Error(TEXT("DST9102"), {}, FString::Printf(TEXT("Could not build '%s'."), *Path));
		}
		return true;
	}

	bool DecompileDstBlackboard(const UBlackboardData& Asset, FString& OutText, Lang::FDstDiagnosticSink& Sink)
	{
		OutText.Reset();
		return ExtractDstBlackboard(Asset, OutText, Sink);
	}

	bool DecompileDstBehaviorTree(const UBehaviorTree& Asset, FString& OutText, Lang::FDstDiagnosticSink& Sink)
	{
		OutText.Reset();
		Lang::FDstPortableTree Tree;
		if (!ExtractDstBehaviorTree(Asset, Tree, Sink)) { return false; }
		OutText = Lang::PrintDstPortable(Tree);
		return !OutText.IsEmpty();
	}
}
