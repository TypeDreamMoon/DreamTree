// Copyright DreamMoon. All Rights Reserved.

#include "Lang/DstPortable.h"
#include "Misc/AutomationTest.h"

namespace UE::DreamStateTree::Tests::PortableLang
{
	using namespace UE::DreamStateTree::Lang;

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstPortableLangTreeTest, "DreamStateTree.Lang.Portable.Tree",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstPortableLangTreeTest::RunTest(const FString& Parameters)
	{
		TestFalse(TEXT("original syntax"), IsDstPortable(TEXT("// Tree(...)\nStateTree(Name=\"BehaviorTree\") {}")));
		TestFalse(TEXT("library"), IsDstPortable(TEXT("StateTreeLibrary(Name=\"Tree\") {}")));
		TestFalse(TEXT("keyword boundary"), IsDstPortable(TEXT("TreeHelper()")));
		TestTrue(TEXT("dispatch malformed documents"), IsDstPortable(TEXT(" /* heading */ Tree(")));

		for (const TCHAR* Backend : {TEXT("StateTree"), TEXT("BehaviorTree")})
		{
			const FString Input = FString::Printf(TEXT("Tree(Name=\"AI/T\", Backend=%s) { Selector Root { ")
				TEXT("Sequence Patrol { do Wait(0.3) do Wait(Duration=0.5) } do Wait(1) } }"), Backend);
			const FDstSourceText Source(TEXT("T.dtr"), Input);
			FDstDiagnosticSink Sink(Source.GetPath());
			FDstPortableTree Tree;
			if (!ParseDstPortable(Source, Tree, Sink) || !TestEqual(TEXT("node count"), Tree.Nodes.Num(), 5))
			{
				AddError(Sink.FirstError() ? FDstDiagnosticSink::ToWireString(*Sink.FirstError()) : TEXT("Unexpected portable tree."));
				return false;
			}
			TestFalse(TEXT("portable header"), Tree.bNativeBehaviorTree);
			TestEqualSensitive(TEXT("backend"), Tree.Backend, FString(Backend));
			TestEqualSensitive(TEXT("default schema"), Tree.Schema, FString(TEXT("Component")));
			TestEqual(TEXT("root"), Tree.Root, 0);
			TestTrue(TEXT("root child order"), Tree.Nodes[0].Children == TArray<int32>{1, 4});
			TestTrue(TEXT("sequence child order"), Tree.Nodes[1].Children == TArray<int32>{2, 3});
			TestEqualSensitive(TEXT("raw arguments"), Tree.Nodes[3].Arguments, FString(TEXT("Duration=0.5")));
			TestEqualSensitive(TEXT("argument range"), Source.Slice(Tree.Nodes[3].ArgumentsSpan), Tree.Nodes[3].Arguments);
			TestEqualSensitive(TEXT("whole call"), Source.Slice(Tree.Nodes[3].Span), FString(TEXT("do Wait(Duration=0.5)")));

			const FString Printed = PrintDstPortable(Tree);
			TestTrue(TEXT("canonical call"), Printed.Contains(TEXT("do Wait(Duration = 0.5)")));
			FDstPortableTree Again;
			TestTrue(TEXT("parse formatted text"), ParseDstPortable(FDstSourceText(Source.GetPath(), Printed), Again, Sink));
			TestEqualSensitive(TEXT("stable formatting"), PrintDstPortable(Again), Printed);
		}
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstPortableLangNativeTest, "DreamStateTree.Lang.Portable.BehaviorTree",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstPortableLangNativeTest::RunTest(const FString& Parameters)
	{
		const FString Text = FString::Chr(static_cast<TCHAR>(0xFEFF)) + TEXT("// intro\r\n")
			TEXT("BehaviorTree(Name=\"AI/BT\", Blackboard=\"/Game/AI/BB_Test\") { Sequence `Patrol Area` {\n")
			TEXT("  decorator Blackboard(Key = Target) service Foo()\n")
			TEXT("  do MoveTo(Key = Target) { decorator Gate() service Poll() }\n")
			TEXT("  do Log( Format(\")\", /* ) */ 2) ) // detail\n")
			TEXT("} } // end");
		TestTrue(TEXT("BOM and comment"), IsDstPortable(Text));
		const FDstSourceText Source(TEXT("BT.dtr"), Text);
		FDstDiagnosticSink Sink(Source.GetPath());
		FDstPortableTree Tree;
		if (!ParseDstPortable(Source, Tree, Sink) || !TestEqual(TEXT("node count"), Tree.Nodes.Num(), 7))
		{
			AddError(Sink.FirstError() ? FDstDiagnosticSink::ToWireString(*Sink.FirstError()) : TEXT("Unexpected behavior tree."));
			return false;
		}
		TestTrue(TEXT("native header"), Tree.bNativeBehaviorTree);
		TestEqualSensitive(TEXT("backend"), Tree.Backend, FString(TEXT("BehaviorTree")));
		TestEqualSensitive(TEXT("blackboard"), Tree.Blackboard, FString(TEXT("/Game/AI/BB_Test")));
		TestEqualSensitive(TEXT("display name"), Tree.Nodes[0].Name, FString(TEXT("Patrol Area")));
		TestTrue(TEXT("composite attachments"), Tree.Nodes[0].Children == TArray<int32>{1, 2, 3, 6});
		TestTrue(TEXT("task attachments"), Tree.Nodes[3].Children == TArray<int32>{4, 5});
		TestEqualSensitive(TEXT("decorator"), Tree.Nodes[1].Kind, FString(TEXT("Decorator")));
		TestEqualSensitive(TEXT("service"), Tree.Nodes[2].Kind, FString(TEXT("Service")));
		TestEqualSensitive(TEXT("nested call"), Tree.Nodes[6].Arguments, FString(TEXT(" Format(\")\", /* ) */ 2) ")));
		const FString Printed = PrintDstPortable(Tree);
		TestTrue(TEXT("keep native header"), Printed.Contains(TEXT("BehaviorTree(Name=")) && !Printed.Contains(TEXT("Backend=")));
		TestTrue(TEXT("keep comments"), Printed.StartsWith(TEXT("// intro\n")) && Printed.Contains(TEXT("/* ) */"))
			&& Printed.Contains(TEXT("// detail")) && Printed.EndsWith(TEXT("// end\n")));
		FDstPortableTree Again;
		TestTrue(TEXT("parse formatted text"), ParseDstPortable(FDstSourceText(Source.GetPath(), Printed), Again, Sink));
		TestEqualSensitive(TEXT("stable formatting"), PrintDstPortable(Again), Printed);
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDstPortableLangErrorsTest, "DreamStateTree.Lang.Portable.Diagnostics",
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

	bool FDstPortableLangErrorsTest::RunTest(const FString& Parameters)
	{
		for (const TCHAR* Text : {
			TEXT("Tree(Name=\"T\") { Sequence Root { do Wait(1) } }"),
			TEXT("Tree(Name=\"T\", Backend=Other) { Sequence Root { do Wait(1) } }"),
			TEXT("Tree(Name=\"T\", Backend=StateTree, Blackboard=BB) { Sequence Root { do Wait(1) } }"),
			TEXT("BehaviorTree(Name=\"T\", Schema=Component) { Sequence Root { do Wait(1) } }"),
			TEXT("BehaviorTree(Name=\"T\") { do Wait(1) }"),
			TEXT("BehaviorTree(Name=\"T\") { Sequence A { service S() } }"),
			TEXT("BehaviorTree(Name=\"T\") { Sequence A { do Wait(1) } Selector B { do Wait(2) } }"),
			TEXT("BehaviorTree(Name=\"T\") { Sequence A { do Wait(1) { do Wait(2) } } }"),
			TEXT("BehaviorTree(Name=\"T\") { Sequence A { do Wait(1 } }"),
			TEXT("BehaviorTree(Name=\"T\") { Sequence A { do Wait(1) } } extra")})
		{
			FDstPortableTree Tree;
			Tree.Root = 7;
			FDstDiagnosticSink Sink(TEXT("bad.dtr"));
			TestFalse(Text, ParseDstPortable(FDstSourceText(Sink.GetFilePath(), Text), Tree, Sink));
			TestTrue(TEXT("diagnostic"), Sink.HasErrors());
			TestTrue(TEXT("no partial output"), Tree.Root == INDEX_NONE && Tree.Nodes.IsEmpty());
		}

		const FDstSourceText Source(TEXT("args.dtr"),
			TEXT("Tree(Name=\"T\", Backend=StateTree) {\r\n Sequence Root { do Wait(Duration=1,\r\n    Duration=2) } }"));
		FDstPortableTree Tree;
		FDstDiagnosticSink Sink(Source.GetPath());
		TestFalse(TEXT("duplicate argument"), ParseDstPortable(Source, Tree, Sink));
		const FDstDiagnostic* Error = Sink.FirstError();
		if (!Error)
		{
			AddError(TEXT("Missing duplicate argument diagnostic."));
			return false;
		}
		TestEqualSensitive(TEXT("diagnostic code"), Error->Code, FString(TEXT("DST2023")));
		TestEqual(TEXT("original line"), Error->Span.Line, 3);
		TestEqual(TEXT("original column"), Error->Span.Column, 5);
		TestEqualSensitive(TEXT("original token"), Source.Slice(Error->Span), FString(TEXT("Duration")));
		return true;
	}
}
