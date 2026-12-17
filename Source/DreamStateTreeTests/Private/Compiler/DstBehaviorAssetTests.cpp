// Copyright DreamMoon. All Rights Reserved.

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/Blackboard/BlackboardKeyEnums.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/Composites/BTComposite_Sequence.h"
#include "BehaviorTree/Decorators/BTDecorator_Blackboard.h"
#include "BehaviorTree/Services/BTService_DefaultFocus.h"
#include "BehaviorTree/Tasks/BTTask_MoveTo.h"
#include "BehaviorTree/Tasks/BTTask_Wait.h"
#include "Compiler/DstCompilerTestSupport.h"
#include "EdGraph/EdGraph.h"
#include "UObject/UnrealType.h"

namespace UE::DreamStateTree::Tests::BehaviorAssets
{
	static constexpr const TCHAR* Source = TEXT(R"DST(BehaviorTree(Name="AI/BT_Test", Blackboard=BB_Test) {
		Sequence Patrol {
			service DefaultFocus(Key = Target)
			do MoveTo(Key = Target, AcceptableRadius = BB.Range) {
				decorator Blackboard(Key = Disabled, BasicOperation = NotSet)
			}
			do Wait(0.25)
		}
	})DST");

	/** The output override keeps relative blackboard references local to this test. */
	struct FAssets
	{
		const FString Folder = CompilerSupport::GetGeneratedPackagePath(TEXT("Behavior_") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
		TArray<FString> Paths;
		UBlackboardData* Board = nullptr;
		UBehaviorTree* Tree = nullptr;

		~FAssets()
		{
			for (int32 Index = Paths.Num() - 1; Index >= 0; --Index)
			{
				if (UObject* Asset = FindObject<UObject>(nullptr, *Paths[Index]))
				{
					UPackage* Package = Asset->GetOutermost();
					FAssetRegistryModule::AssetDeleted(Asset);
					UE::StateTree::Compiler::RenameObjectToTransientPackage(Asset);
					Package->SetDirtyFlag(false);
				}
			}
		}

		Compiler::FDstFileResult Build(const FString& Name, const FString& Text, bool bGenerate = true)
		{
			const FString Root = FPaths::ProjectDir() / TEXT("DTree");
			const FString Path = Folder / (Name + TEXT(".") + Name);
			Paths.AddUnique(Path);
			return Compiler::BuildDstText(Root / (Name + TEXT(".dtr")), Text, CompilerSupport::MakeBuildOptions(Root, bGenerate, Path));
		}

		bool Create(FAutomationTestBase& Test)
		{
			const auto BB = Build(TEXT("BB_Test"), TEXT("Blackboard(Name=\"AI/BB_Test\") { Actor Target; Float Range; Bool Disabled; }"));
			Board = BB.BlackboardAsset;
			if (!Test.TestTrue(TEXT("Native blackboard: ") + CompilerSupport::DescribeErrors(BB.Diagnostics), BB.Succeeded() && Board))
			{
				return false;
			}
			const auto BT = Build(TEXT("BT_Test"), Source);
			Tree = BT.BehaviorAsset;
			return Test.TestTrue(TEXT("Native behavior tree: ") + CompilerSupport::DescribeErrors(BT.Diagnostics),
				BT.Succeeded() && Tree && Tree->RootNode && Tree->BTGraph);
		}
	};

	static void CheckPatrol(FAutomationTestBase& Test, const UBehaviorTree& Tree, const UBlackboardData* Board)
	{
		Test.TestTrue(TEXT("Uses the generated blackboard"), Tree.BlackboardAsset == Board);
		Test.TestTrue(TEXT("Has an editor graph"), Tree.BTGraph && !Tree.BTGraph->Nodes.IsEmpty());
		const UBTComposite_Sequence* Root = Cast<UBTComposite_Sequence>(Tree.RootNode);
		if (!Test.TestTrue(TEXT("Sequence with two children and one service"), Root && Root->Children.Num() == 2 && Root->Services.Num() == 1))
		{
			return;
		}
		Test.TestEqual(TEXT("Composite label"), Root->GetNodeName(), FString(TEXT("Patrol")));
		const auto* Focus = Cast<UBTService_DefaultFocus>(Root->Services[0]);
		Test.TestTrue(TEXT("Focus tracks Target"), Focus && Focus->GetSelectedBlackboardKey() == TEXT("Target"));

		const FBTCompositeChild& First = Root->Children[0];
		const auto* Move = Cast<UBTTask_MoveTo>(First.ChildTask);
		Test.TestTrue(TEXT("MoveTo targets the Actor key"), Move && Move->GetSelectedBlackboardKey() == TEXT("Target"));
		Test.TestTrue(TEXT("MoveTo radius binds the Float key"), Move && Move->AcceptableRadius.GetKey() == TEXT("Range"));
		const auto* Gate = First.Decorators.Num() == 1 ? Cast<UBTDecorator_Blackboard>(First.Decorators[0]) : nullptr;
		Test.TestTrue(TEXT("MoveTo observes Disabled"), Gate && Gate->GetSelectedBlackboardKey() == TEXT("Disabled"));
		// The editor enum is translated into a separate byte consumed by CalculateRawConditionValue.
		const FByteProperty* Op = FindFProperty<FByteProperty>(UBTDecorator_Blackboard::StaticClass(), TEXT("OperationType"));
		Test.TestTrue(TEXT("Runtime decorator checks NotSet"), Gate && Op && Op->GetPropertyValue_InContainer(Gate) == EBasicKeyOperation::NotSet);

		const auto* Wait = Cast<UBTTask_Wait>(Root->Children[1].ChildTask);
		Test.TestTrue(TEXT("Wait is unguarded and keeps its duration"), Wait && Root->Children[1].Decorators.IsEmpty()
			&& Wait->WaitTime.GetKey().IsNone() && Wait->WaitTime.GetValue(static_cast<const UBlackboardComponent*>(nullptr)) == 0.25f);
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstBehaviorAssetRoundTripTest, "DreamStateTree.Compiler.Portable.BehaviorTree.RoundTrip",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstBehaviorAssetRoundTripTest::RunTest(const FString& Parameters)
	{
		FAssets Assets;
		if (!Assets.Create(*this))
		{
			return false;
		}
		CheckPatrol(*this, *Assets.Tree, Assets.Board);

		FString Text;
		Lang::FDstDiagnosticSink Sink;
		if (!Compiler::DecompileDstBehaviorTree(*Assets.Tree, Text, Sink) || Sink.HasErrors())
		{
			AddError(TEXT("Cannot decompile native tree: ") + CompilerSupport::DescribeErrors(Sink));
			return false;
		}
		TestTrue(TEXT("Native document"), Text.StartsWith(TEXT("BehaviorTree(")));
		const auto Rebuilt = Assets.Build(TEXT("BT_Rebuilt"), Text);
		if (!TestTrue(TEXT("Rebuild: ") + CompilerSupport::DescribeErrors(Rebuilt.Diagnostics), Rebuilt.Succeeded() && Rebuilt.BehaviorAsset))
		{
			return false;
		}
		TestTrue(TEXT("Rebuild creates independent nodes"), Rebuilt.BehaviorAsset != Assets.Tree && Rebuilt.BehaviorAsset->RootNode != Assets.Tree->RootNode);
		CheckPatrol(*this, *Rebuilt.BehaviorAsset, Assets.Board);
		return !HasAnyErrors();
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstBehaviorAssetProtectionTest, "DreamStateTree.Compiler.Portable.BehaviorTree.RebuildProtection",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstBehaviorAssetProtectionTest::RunTest(const FString& Parameters)
	{
		FAssets Assets;
		if (!Assets.Create(*this))
		{
			return false;
		}
		UBehaviorTree* Tree = Assets.Tree;
		UEdGraph* Graph = Tree->BTGraph;
		UBTCompositeNode* Root = Tree->RootNode;
		const auto Nodes = Graph->Nodes;
		Tree->GetOutermost()->SetDirtyFlag(false);

		const FString Prefix = TEXT("BehaviorTree(Name=\"AI/BT_Test\", Blackboard=BB_Test) { Sequence Replacement { do Wait(2) ");
		const auto Check = Assets.Build(TEXT("BT_Test"), Prefix + TEXT("} }"), false);
		TestTrue(TEXT("Check only"), Check.Succeeded() && !Check.GetAsset());

		struct FInvalidCall { const TCHAR* Call; const TCHAR* Code; };
		const FInvalidCall Invalid[] = {
			{ TEXT("do UnknownDstTestTask()"), TEXT("DST9300") },
			{ TEXT("do Wait(Duraton = 1)"), TEXT("DST9302") },
			{ TEXT("do Wait(Duration = 1, WaitTime = 2)"), TEXT("DST9302") },
			{ TEXT("do Wait(-1)"), TEXT("DST9303") },
			{ TEXT("do MoveTo(Key = Target, AcceptableRadius = BB.Disabled)"), TEXT("DST9303") },
			{ TEXT("do MoveTo(Key = Missing)"), TEXT("DST9304") },
			{ TEXT("do MoveTo(Key = Range)"), TEXT("DST9304") },
		};
		for (const FInvalidCall& Case : Invalid)
		{
			const auto Bad = Assets.Build(TEXT("BT_Test"), Prefix + Case.Call + TEXT("} }"));
			const Lang::FDstDiagnostic* Error = Bad.Diagnostics.FirstError();
			TestTrue(FString(Case.Call) + TEXT(": ") + CompilerSupport::DescribeErrors(Bad.Diagnostics),
				Error && Error->Code == Case.Code && !Bad.GetAsset());
			TestTrue(TEXT("Retain original graph and nodes"), Tree->RootNode == Root && Tree->BTGraph == Graph && Graph->Nodes == Nodes);
			TestFalse(TEXT("Validation does not dirty the package"), Tree->GetOutermost()->IsDirty());
		}
		CheckPatrol(*this, *Tree, Assets.Board);

		const auto Collision = Assets.Build(TEXT("BB_Test"), Source);
		TestTrue(TEXT("Do not overwrite another asset type"), Collision.Diagnostics.FirstError()
			&& Collision.Diagnostics.FirstError()->Code == TEXT("DST9318") && !Collision.GetAsset());
		TestTrue(TEXT("Blackboard still exists"), FindObject<UBlackboardData>(nullptr, *(Assets.Folder / TEXT("BB_Test.BB_Test"))) == Assets.Board);

		const auto Valid = Assets.Build(TEXT("BT_Test"), Prefix + TEXT("} }"));
		TestTrue(TEXT("Valid replacement preserves the editor's graph object"), Valid.Succeeded() && Valid.BehaviorAsset == Tree && Tree->BTGraph == Graph);
		TestTrue(TEXT("Replacement removes old services and decorators"), Tree->RootNode && Tree->RootNode->Services.IsEmpty()
			&& Tree->RootNode->Children.Num() == 1 && Tree->RootNode->Children[0].Decorators.IsEmpty()
			&& Cast<UBTTask_Wait>(Tree->RootNode->Children[0].ChildTask));
		return !HasAnyErrors();
	}
}
