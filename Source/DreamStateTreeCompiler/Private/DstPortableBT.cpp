// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBackend.h"
#include "DstPortableBTNodes.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode_Composite.h"
#include "BehaviorTreeGraphNode_Decorator.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "BehaviorTreeGraphNode_Service.h"
#include "BehaviorTreeGraphNode_Task.h"
#include "EdGraph/EdGraphPin.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"

namespace UE::DreamStateTree::Compiler
{
	namespace PortableBT
	{
		using namespace Lang;

		struct FPlan
		{
			const FDstPortableTree& Tree;
			FDstDiagnosticSink& Sink;
			const FDstBuildOptions& Options;
			TStrongObjectPtr<UBehaviorTree> Preview{NewObject<UBehaviorTree>()};
			TArray<TStrongObjectPtr<UBTNode>> Nodes;

			bool Validate(int32 Index, UBTCompositeNode* Parent, int32 Depth)
			{
				// The engine stores child links and depth in bytes, execution indices in uint16.
				if (!Tree.Nodes.IsValidIndex(Index) || Nodes[Index].IsValid() || Depth >= MAX_uint8)
				{
					return Sink.Error(TEXT("DST9310"), Tree.Span, TEXT("Invalid, shared or excessively deep BehaviorTree node."));
				}
				const FDstPortableNode& Source = Tree.Nodes[Index];
				Nodes[Index].Reset(MakeNode(Source, *Preview, Options, Sink));
				UBTNode* Instance = Nodes[Index].Get();
				if (!Instance) return false;

				UBTCompositeNode* Composite = Cast<UBTCompositeNode>(Instance);
				if (!Composite && Index == Tree.Root)
				{
					return Sink.Error(TEXT("DST9311"), Source.Span, TEXT("The BehaviorTree root must be a Sequence or Selector."));
				}
				if (UBTDecorator* Decorator = Cast<UBTDecorator>(Instance); Decorator && Parent)
				{
					Decorator->InitializeNode(Parent, 0, 0, static_cast<uint8>(Depth));
					if (!Decorator->IsFlowAbortModeValid())
					{
						return Sink.Error(TEXT("DST9312"), Source.Span, TEXT("The parent composite does not support this decorator's FlowAbortMode."));
					}
				}

				int32 Count = 0;
				for (int32 Child : Source.Children)
				{
					if (!Tree.Nodes.IsValidIndex(Child)) return Sink.Error(TEXT("DST9310"), Source.Span, TEXT("Invalid child index."));
					const FString& Kind = Tree.Nodes[Child].Kind;
					const bool bAuxiliary = Kind == TEXT("Service") || Kind == TEXT("Decorator");
					if (!Composite && (!Instance->IsA<UBTTaskNode>() || !bAuxiliary))
					{
						return Sink.Error(TEXT("DST9313"), Source.Span, TEXT("Only tasks and composites may own services or decorators."));
					}
					if (!bAuxiliary) ++Count;
					if (!Validate(Child, bAuxiliary ? Parent : Composite, Depth + !bAuxiliary)) return false;
				}
				if (Composite && (Count == 0 || Count > MAX_uint8))
				{
					return Sink.Error(TEXT("DST9314"), Source.Span, TEXT("A BehaviorTree composite needs 1 to 255 executable children."));
				}
				return true;
			}

			UBTNode* Instantiate(int32 Index, UBehaviorTreeGraph& Graph) const
			{
				UBTNode* Template = Nodes[Index].Get();
				return NewObject<UBTNode>(Graph.GetOuter(), Template->GetClass(), NAME_None, RF_Transactional, Template);
			}

			UBehaviorTreeGraphNode* Place(int32 Index, UBehaviorTreeGraph& Graph, int32& NextX, int32 Y) const
			{
				UBTNode* Instance = Instantiate(Index, Graph);
				FGraphNodeCreator<UBehaviorTreeGraphNode> Creator(Graph);
				UBehaviorTreeGraphNode* Node = Creator.CreateNode(false, Instance->IsA<UBTCompositeNode>()
					? UBehaviorTreeGraphNode_Composite::StaticClass() : UBehaviorTreeGraphNode_Task::StaticClass());
				Node->NodeInstance = Instance;
				Creator.Finalize();

				const int32 StartX = NextX;
				int32 ChildY = Y + 220;
				for (int32 Child : Tree.Nodes[Index].Children)
				{
					const bool bDecorator = Nodes[Child]->IsA<UBTDecorator>();
					if (bDecorator || Nodes[Child]->IsA<UBTService>())
					{
						UBehaviorTreeGraphNode* Sub = NewObject<UBehaviorTreeGraphNode>(&Graph, bDecorator
							? UBehaviorTreeGraphNode_Decorator::StaticClass() : UBehaviorTreeGraphNode_Service::StaticClass());
						Sub->NodeInstance = Instantiate(Child, Graph);
						Node->AddSubNode(Sub, &Graph);
						ChildY += 100;
					}
				}
				for (int32 Child : Tree.Nodes[Index].Children)
				{
					if (Nodes[Child]->IsA<UBTCompositeNode>() || Nodes[Child]->IsA<UBTTaskNode>())
					{
						UBehaviorTreeGraphNode* Branch = Place(Child, Graph, NextX, ChildY);
						Node->GetOutputPin()->MakeLinkTo(Branch->GetInputPin());
					}
				}
				// UpdateAsset sorts links by NodePosX. Assign disjoint subtree widths in source order.
				if (NextX == StartX) NextX += 440;
				Node->NodePosX = (StartX + NextX - 440) / 2;
				Node->NodePosY = Y;
				return Node;
			}

			void Generate(UBehaviorTree& Asset) const
			{
				Asset.Modify();
				UBehaviorTreeGraph* Graph = Cast<UBehaviorTreeGraph>(Asset.BTGraph);
				if (!Graph)
				{
					Graph = NewObject<UBehaviorTreeGraph>(&Asset, TEXT("Behavior Tree"), RF_Transactional);
					Asset.BTGraph = Graph;
				}
				// Preserve the graph object held by the editor. Defer AddSubNode's implicit rebuilds
				// until the entire new tree is connected, so orphan cleanup cannot discard new nodes.
				Graph->Modify();
				Graph->LockUpdates();
				Graph->Nodes.Reset();
				Graph->SubGraphs.Reset();
				Graph->MarkVersion();
				Asset.LastEditedDocuments.Reset();

				FGraphNodeCreator<UBehaviorTreeGraphNode_Root> Creator(*Graph);
				UBehaviorTreeGraphNode_Root* Root = Creator.CreateNode(false);
				Creator.Finalize();
				// The engine's root constructor picks any loaded blackboard, including unrelated ones.
				Root->BlackboardAsset = Preview->BlackboardAsset;
				Asset.BlackboardAsset = Preview->BlackboardAsset;
				int32 NextX = 0;
				UBehaviorTreeGraphNode* First = Place(Tree.Root, *Graph, NextX, 180);
				Root->NodePosX = First->NodePosX;
				Root->GetOutputPin()->MakeLinkTo(First->GetInputPin());
				Graph->UpdateClassData();
				Graph->UnlockUpdates();
				Graph->NotifyGraphChanged();
				Asset.PostEditChange();
				Asset.MarkPackageDirty();
			}
		};
	}

	bool BuildDstBehaviorTree(const Lang::FDstPortableTree& Tree, const FString& ObjectPath,
		const FDstBuildOptions& Options, FDstFileResult& Result)
	{
		Lang::FDstDiagnosticSink& Sink = Result.Diagnostics;
		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		const FString Name = FPackageName::ObjectPathToObjectName(ObjectPath);
		FString Filename;
		if (ObjectPath.Len() >= NAME_SIZE || !FPackageName::IsValidObjectPath(ObjectPath) || Name != FPackageName::GetLongPackageAssetName(PackageName) ||
			(Options.bSave && Options.bGenerate && !FPackageName::TryConvertLongPackageNameToFilename(
				PackageName, Filename, FPackageName::GetAssetPackageExtension())))
		{
			return Sink.Error(TEXT("DST9315"), Tree.Span, FString::Printf(TEXT("Invalid BehaviorTree asset path '%s'."), *ObjectPath));
		}

		PortableBT::FPlan Plan{Tree, Sink, Options};
		if (!Tree.Blackboard.IsEmpty())
		{
			const FString Ref = DstOutputPath(Tree.Blackboard.Contains(TEXT("/"))
				? Tree.Blackboard : FPackageName::GetLongPackagePath(PackageName) / Tree.Blackboard);
			UBlackboardData* Blackboard = !Options.bGenerate && Options.CheckBlackboards
				? Options.CheckBlackboards->FindRef(Ref.ToLower()) : nullptr;
			if (!Blackboard && Ref.Len() < NAME_SIZE && FPackageName::IsValidObjectPath(Ref))
			{
				Blackboard = LoadObject<UBlackboardData>(nullptr, *Ref, nullptr, LOAD_NoWarn | LOAD_Quiet);
			}
			if (!Blackboard)
			{
				return Sink.Error(TEXT("DST9316"), Tree.Span, FString::Printf(TEXT("Cannot load BlackboardData '%s'."), *Ref));
			}
			Plan.Preview->BlackboardAsset = Blackboard;
		}
		if (Tree.Nodes.Num() >= MAX_uint16)
		{
			return Sink.Error(TEXT("DST9310"), Tree.Span, TEXT("BehaviorTree exceeds the engine execution index limit."));
		}
		Plan.Nodes.SetNum(Tree.Nodes.Num());
		if (!Plan.Validate(Tree.Root, nullptr, 0) || Sink.HasErrors()) return false;
		if (!Options.bGenerate) return true;

		UObject* Existing = FindObject<UObject>(nullptr, *ObjectPath);
		if (!Existing && FPackageName::DoesPackageExist(PackageName))
		{
			LoadPackage(nullptr, *PackageName, LOAD_NoWarn | LOAD_Quiet);
			Existing = FindObject<UObject>(nullptr, *ObjectPath);
			if (!Existing)
			{
				return Sink.Error(TEXT("DST9317"), Tree.Span, FString::Printf(TEXT("Cannot safely replace the package at '%s'."), *PackageName));
			}
		}
		UBehaviorTree* Asset = Cast<UBehaviorTree>(Existing);
		if (Existing && (!Asset || Asset->GetClass() != UBehaviorTree::StaticClass() ||
			(Asset->BTGraph && Asset->BTGraph->GetClass() != UBehaviorTreeGraph::StaticClass())))
		{
			return Sink.Error(TEXT("DST9318"), Tree.Span, FString::Printf(TEXT("'%s' already exists with an incompatible asset or graph class."), *ObjectPath));
		}
		if (!Asset)
		{
			UPackage* Package = CreatePackage(*PackageName);
			if (!Package) return Sink.Error(TEXT("DST9319"), Tree.Span, TEXT("Cannot create BehaviorTree package."));
			Asset = NewObject<UBehaviorTree>(Package, FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
		}
		Plan.Generate(*Asset);
		Result.BehaviorAsset = Asset;
		if (!Existing) FAssetRegistryModule::AssetCreated(Asset);
		if (Options.bSave)
		{
			FSavePackageArgs Args;
			Args.TopLevelFlags = RF_Public | RF_Standalone;
			Args.SaveFlags = SAVE_NoError;
			Args.bSlowTask = false;
			if (!UPackage::Save(Asset->GetPackage(), Asset, *Filename, Args).IsSuccessful())
			{
				return Sink.Error(TEXT("DST9320"), Tree.Span, FString::Printf(TEXT("Cannot save BehaviorTree to '%s'."), *Filename));
			}
		}
		return true;
	}
}
