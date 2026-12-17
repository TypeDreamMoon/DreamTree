// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "Lang/DstDiagnostic.h"

namespace UE::DreamStateTree::Compiler::BlackboardPrivate
{
	struct FKeyDecl
	{
		FString Type;
		FString TypePath;
		FString Name;
		FString Category;
		FString Description;
		bool bSynced = false;
		Lang::FDstSpan Span;
	};

	struct FBoard
	{
		FString Name;
		FString Parent;
		Lang::FDstSpan Span;
		TArray<FKeyDecl> Keys;
	};

	bool Parse(const Lang::FDstSourceText& Source, FBoard& Board, Lang::FDstDiagnosticSink& Sink, bool bHeaderOnly = false);
	FString Print(const FBoard& Board);
}
