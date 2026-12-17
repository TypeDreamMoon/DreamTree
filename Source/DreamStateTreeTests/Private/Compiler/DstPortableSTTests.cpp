// Copyright DreamMoon. All Rights Reserved.

#include "Compiler/DstCompilerTestSupport.h"
#include "DstWriteBack.h"

namespace UE::DreamStateTree::Tests::PortableST
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstPortableSTBuildTest, "DreamStateTree.Compiler.Portable.StateTree.Build",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstPortableSTBuildTest::RunTest(const FString& Parameters)
	{
		using namespace Model;
		const FString Dir = CompilerSupport::GetReportDir(TEXT("PortableST"));
		const FString Source = TEXT("// Keep this comment in the package metadata.\n")
			TEXT("Tree(Name=\"AI/Portable\", Backend=StateTree) {\n")
			TEXT("  Selector Root {\n")
			TEXT("    Sequence Patrol { do Wait(0.3) do Wait(Duration = 0.5) }\n")
			TEXT("    do Delay(1)\n")
			TEXT("  }\n")
			TEXT("}\n");
		const FString Package = CompilerSupport::GetGeneratedPackagePath(TEXT("PortableST"));
		CompilerSupport::FGeneratedAssets Assets;
		Assets.Track(Package);
		const Compiler::FDstFileResult Result = Compiler::BuildDstText(FPaths::Combine(Dir, TEXT("Portable.dtr")),
			Source, CompilerSupport::MakeBuildOptions(Dir, true, Package));
		if (!TestTrue(*CompilerSupport::DescribeErrors(Result.Diagnostics), Result.Succeeded())
			|| !TestTrue(TEXT("Compiled a StateTree"), Result.Lowered.IsSet() && Result.Generated.IsSet()
				&& Result.Generated->Asset && Result.Generated->bCompiled))
		{
			return false;
		}

		const UStateTree& Asset = *Result.Generated->Asset;
		TestEqual(TEXT("Override takes precedence"), Asset.GetOutermost()->GetName(), Package);
		FString StoredText, StoredPath;
		TestTrue(TEXT("Source metadata present"), Compiler::GetDstGeneratedText(Asset, StoredText, StoredPath));
		TestEqual(TEXT("Original portable text"), StoredText, Source);
		TestEqual(TEXT("Relative source path"), StoredPath, FString(TEXT("Portable.dtr")));

		const FDstTree& Tree = Result.Lowered->Tree;
		const FDstState* Root = Tree.FindState(TEXT("Root"));
		const FDstState* Patrol = Tree.FindState(TEXT("Root/Patrol"));
		if (!TestTrue(TEXT("Preserve hierarchy"), Root && Root->Children.Num() == 2 && Patrol && Patrol->Children.Num() == 2))
		{
			return false;
		}

		TestTrue(TEXT("Root returns the tree result"), Root->Transitions.Num() == 2
			&& Root->Transitions[0].Trigger == EDstTransitionTrigger::OnStateSucceeded
			&& Root->Transitions[0].TargetKind == EDstTransitionTarget::Succeeded
			&& Root->Transitions[1].Trigger == EDstTransitionTrigger::OnStateFailed
			&& Root->Transitions[1].TargetKind == EDstTransitionTarget::Failed);
		TestTrue(TEXT("Selector tries the fallback on failure"), Patrol->Transitions.Num() == 1
			&& Patrol->Transitions[0].Trigger == EDstTransitionTrigger::OnStateFailed
			&& Patrol->Transitions[0].TargetKind == EDstTransitionTarget::NextState);
		const FDstState& First = Patrol->Children[0];
		const FDstState& Second = Patrol->Children[1];
		TestTrue(TEXT("Sequence advances on success"), First.Transitions.Num() == 1
			&& First.Transitions[0].Trigger == EDstTransitionTrigger::OnStateSucceeded
			&& First.Transitions[0].TargetKind == EDstTransitionTarget::NextState);
		TestTrue(TEXT("Last children propagate both outcomes"), Second.Transitions.IsEmpty() && Root->Children[1].Transitions.IsEmpty());
		TestTrue(TEXT("Repeated tasks are distinct"), First.Path != Second.Path);
		const auto IsDelay = [](const FDstState& State, float Seconds)
		{
			return State.Tasks.Num() == 1 && State.Tasks[0].StructType.EndsWith(TEXT(".StateTreeDelayTask"))
				&& State.Tasks[0].Args.Num() == 1 && State.Tasks[0].Args[0].Property.ToString() == TEXT("Duration")
				&& FMath::IsNearlyEqual(FCString::Atof(*State.Tasks[0].Args[0].ConstantText), Seconds);
		};
		TestTrue(TEXT("Positional Wait"), IsDelay(First, 0.3f));
		TestTrue(TEXT("Named Wait"), IsDelay(Second, 0.5f));
		TestTrue(TEXT("Task placement uses source offsets"),
			Result.Lowered->Places.Find(Second.Path + TEXT("/Task[0]")).Offset == Source.Find(TEXT("do Wait(Duration")));
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstPortableSTCheckTest, "DreamStateTree.Compiler.Portable.StateTree.Check",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstPortableSTCheckTest::RunTest(const FString& Parameters)
	{
		const FString Prefix = TEXT("Tree(Name=\"AI/Portable\", Backend=StateTree, Schema=Component) {\n  Sequence Root {\n    ");
		const FString Suffix = TEXT("\n  }\n}");
		const auto Check = [&](const FString& Body)
		{
			return Compiler::BuildDstText(TEXT("Portable.dtr"), Prefix + Body + Suffix, CompilerSupport::MakeBuildOptions(FString(), false));
		};
		const Compiler::FDstFileResult Valid = Check(TEXT("do Wait(1)"));
		TestTrue(TEXT("Check only lowers"), Valid.Succeeded() && Valid.Lowered.IsSet() && !Valid.Generated.IsSet());

		const FString BadCall = TEXT("do Wait(\n      Duraton = 0.5)");
		const Compiler::FDstFileResult Invalid = Check(BadCall);
		const Lang::FDstDiagnostic* Error = Invalid.Diagnostics.FirstError();
		TestTrue(TEXT("Native property error points to the original argument"), Error && Error->Code == TEXT("DST4007")
			&& Error->Span.Offset == Prefix.Len() + BadCall.Find(TEXT("Duraton")) && Error->Span.Line == 4);
		for (const TCHAR* Body : { TEXT("service Sense() do Wait(1)"), TEXT("do Wait(1) { decorator CanMove() }") })
		{
			const Compiler::FDstFileResult Unsupported = Check(Body);
			const Lang::FDstDiagnostic* Diagnostic = Unsupported.Diagnostics.FirstError();
			TestTrue(TEXT("Reject BT-only features"), Diagnostic && Diagnostic->Code == TEXT("DST9202"));
		}
		const Compiler::FDstFileResult Deep = Check(TEXT("Sequence A { Sequence B { Sequence C { Sequence D { ")
			TEXT("Sequence E { Sequence F { Sequence G { do Wait(1) } } } } } } }"));
		const Lang::FDstDiagnostic* DepthError = Deep.Diagnostics.FirstError();
		TestTrue(TEXT("Reject a path deeper than eight active states"), DepthError && DepthError->Code == TEXT("DST9203"));
		return true;
	}
}
