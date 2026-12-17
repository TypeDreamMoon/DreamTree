// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Lang/DstAst.h"
#include "Lang/DstDiagnostic.h"

namespace UE::DreamStateTree::Lang
{
	struct FDstPortableNode
	{
		/** Sequence, Selector, Task, Decorator or Service. */
		FString Kind;
		/** Composite label or short engine node name. */
		FString Name;
		/** Source between the parentheses, without the delimiters. */
		FString Arguments;
		/** Indices into the tree's Nodes, in source order, including decorators and services. */
		TArray<int32> Children;
		FDstSpan Span;
		FDstSpan ArgumentsSpan;
	};

	struct FDstPortableTree
	{
		FString Name;
		FString Backend;
		FString Schema = TEXT("Component");
		FString Blackboard;
		TArray<FDstPortableNode> Nodes;
		int32 Root = INDEX_NONE;
		/** Keep BehaviorTree(...) distinct from Tree(..., Backend=BehaviorTree). */
		bool bNativeBehaviorTree = false;
		FDstSpan Span;
		/** In source order. Comments inside calls are already part of Arguments. */
		TArray<FDstComment> Comments;
	};

	/** Dispatch by document keyword, including malformed portable documents. */
	DREAMSTATETREELANG_API bool IsDstPortable(const FString& Text);
	DREAMSTATETREELANG_API bool ParseDstPortable(const FDstSourceText& Source, FDstPortableTree& OutTree, FDstDiagnosticSink& Sink);
	DREAMSTATETREELANG_API FString PrintDstPortable(const FDstPortableTree& Tree);
}
