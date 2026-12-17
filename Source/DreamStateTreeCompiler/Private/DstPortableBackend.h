// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "DstDriver.h"
#include "Lang/DstPortable.h"

namespace UE::DreamStateTree::Compiler
{
	bool IsDstBlackboard(const Lang::FDstSourceText& Source);
	FString DstOutputPath(const FString& Name);
	bool TryBuildDstAdditional(FDstFileResult& Result, const FDstBuildOptions& Options);

	bool BuildDstPortableStateTree(const Lang::FDstPortableTree& Tree, const FString& ObjectPath,
		const FDstBuildOptions& Options, FDstFileResult& Result);
	bool BuildDstBehaviorTree(const Lang::FDstPortableTree& Tree, const FString& ObjectPath,
		const FDstBuildOptions& Options, FDstFileResult& Result);
	bool ExtractDstBehaviorTree(const UBehaviorTree& Asset, Lang::FDstPortableTree& Out, Lang::FDstDiagnosticSink& Sink);

	bool ReadDstBlackboardHeader(const Lang::FDstSourceText& Source, FString& OutName, FString& OutParent, Lang::FDstDiagnosticSink& Sink);
	bool BuildDstBlackboard(const Lang::FDstSourceText& Source, const FString& ObjectPath,
		const FDstBuildOptions& Options, FDstFileResult& Result);
	bool ExtractDstBlackboard(const UBlackboardData& Asset, FString& OutText, Lang::FDstDiagnosticSink& Sink);
	bool FormatDstBlackboard(const Lang::FDstSourceText& Source, FString& OutText, Lang::FDstDiagnosticSink& Sink);
}
