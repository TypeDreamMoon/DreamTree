// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBackend.h"
#include "DstPortableBTNodes.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "UObject/Package.h"

namespace UE::DreamStateTree::Compiler
{
	namespace PortableBT
	{
		struct FReader
		{
			Lang::FDstPortableTree& Tree;
			Lang::FDstDiagnosticSink& Sink;
			TSet<const UBTNode*> Seen;

			int32 Add(const UBTNode* Node, int32 Parent)
			{
				if (!Node || Seen.Contains(Node))
				{
					Sink.Error(TEXT("DST9324"), {}, TEXT("The BehaviorTree contains a missing or shared node."));
					return INDEX_NONE;
				}
				Seen.Add(Node);
				const int32 Index = Tree.Nodes.AddDefaulted();
				if (!ReadNode(*Node, Tree.Nodes[Index], Sink)) return INDEX_NONE;
				if (Parent == INDEX_NONE) Tree.Root = Index;
				else Tree.Nodes[Parent].Children.Add(Index);
				return Index;
			}

			bool Branch(const UBTNode* Node, const TArray<TObjectPtr<UBTDecorator>>& Decorators,
				const TArray<FBTDecoratorLogic>& Ops, int32 Parent, int32 Depth)
			{
				if (!Ops.IsEmpty())
				{
					return Sink.Error(TEXT("DST9325"), {}, TEXT("Composite decorator expressions cannot be written as a flat list of decorators."));
				}
				const int32 Index = Add(Node, Parent);
				if (Index == INDEX_NONE) return false;

				const UBTCompositeNode* Composite = Cast<UBTCompositeNode>(Node);
				const auto& Services = Composite ? Composite->Services : CastChecked<UBTTaskNode>(Node)->Services;
				if (Depth > 128 || (Depth == 128 && (!Services.IsEmpty() || !Decorators.IsEmpty())))
				{
					return Sink.Error(TEXT("DST9326"), {}, TEXT("BehaviorTree exceeds the language depth limit."));
				}
				for (const UBTDecorator* Decorator : Decorators)
				{
					if (Add(Decorator, Index) == INDEX_NONE) return false;
				}
				for (const UBTService* Service : Services)
				{
					if (Add(Service, Index) == INDEX_NONE) return false;
				}

				// Walk the compiled children, not the graph's storage order or the editor's selection.
				if (Composite)
				{
					if (Composite->Children.IsEmpty())
					{
						return Sink.Error(TEXT("DST9327"), {}, TEXT("An empty BehaviorTree composite cannot be decompiled."));
					}
					for (const FBTCompositeChild& Child : Composite->Children)
					{
						if (Child.ChildComposite && Child.ChildTask)
						{
							return Sink.Error(TEXT("DST9328"), {}, TEXT("Invalid BehaviorTree child containing both a task and a composite."));
						}
						const UBTNode* Next = Child.ChildComposite ? static_cast<UBTNode*>(Child.ChildComposite.Get()) : Child.ChildTask.Get();
						if (!Branch(Next, Child.Decorators, Child.DecoratorOps, Index, Depth + 1)) return false;
					}
				}
				return true;
			}
		};
	}

	bool ExtractDstBehaviorTree(const UBehaviorTree& Asset, Lang::FDstPortableTree& Out, Lang::FDstDiagnosticSink& Sink)
	{
		Out = {};
		Out.Name = Asset.GetPackage()->GetName();
		Out.Name.RemoveFromStart(TEXT("/Game/"));
		Out.bNativeBehaviorTree = true;
		Out.Backend = TEXT("BehaviorTree");
		if (Asset.BlackboardAsset) Out.Blackboard = Asset.BlackboardAsset->GetPathName();
		PortableBT::FReader Reader{Out, Sink};
		return Reader.Branch(Asset.RootNode, Asset.RootDecorators, Asset.RootDecoratorOps, INDEX_NONE, 0);
	}
}
