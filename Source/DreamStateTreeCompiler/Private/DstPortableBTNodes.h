// Copyright DreamMoon. All Rights Reserved.

#pragma once

#include "Lang/DstPortable.h"

class UBehaviorTree;
class UBTNode;

namespace UE::DreamStateTree::Compiler
{
	struct FDstBuildOptions;
}

namespace UE::DreamStateTree::Compiler::PortableBT
{
	/** Construct and check a node on the preview tree before replacing any persistent data. */
	UBTNode* MakeNode(const Lang::FDstPortableNode& Source, UBehaviorTree& Preview,
		const FDstBuildOptions& Options, Lang::FDstDiagnosticSink& Sink);
	bool ReadNode(const UBTNode& Instance, Lang::FDstPortableNode& Out, Lang::FDstDiagnosticSink& Sink);
}
