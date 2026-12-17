// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBackend.h"

#include "Algo/BinarySearch.h"
#include "DstDriverPrivate.h"
#include "Lang/DstParser.h"
#include "Lang/DstPrinter.h"
#include "StateTreeExecutionTypes.h"

namespace UE::DreamStateTree::Compiler
{
	namespace PortableST
	{
		using namespace Lang;

		/** Each generated state belongs to one portable node. Arguments are copied verbatim. */
		struct FLocation
		{
			int32 Start;
			const FDstPortableNode* Node;
			int32 ArgumentsStart = INDEX_NONE;
		};

		struct FNativeDocument
		{
			FString Text;
			TArray<FLocation> Locations;

			FDstSpan OriginalSpan(const FDstSpan& Span, const FDstSourceText& Source) const
			{
				const int32 Index = Algo::UpperBoundBy(Locations, Span.Offset, &FLocation::Start) - 1;
				if (Index < 0)
				{
					return Source.MakeSpan(0, Locations[0].Node->Span.Offset);
				}

				const FLocation& Location = Locations[Index];
				const FDstSpan& Args = Location.Node->ArgumentsSpan;
				if (Location.ArgumentsStart != INDEX_NONE && Span.Offset >= Location.ArgumentsStart
					&& Span.End() <= Location.ArgumentsStart + Args.Length)
				{
					return Source.MakeSpan(Args.Offset + Span.Offset - Location.ArgumentsStart, Span.Length);
				}
				return Location.Node->Span;
			}

			bool AddState(const FDstPortableTree& Tree, int32 Index, const FString& Name, int32 Depth,
				const TCHAR* NextTrigger, FDstDiagnosticSink& Sink)
			{
				const FDstPortableNode& Node = Tree.Nodes[Index];
				if (Node.Kind != TEXT("Task") && Node.Kind != TEXT("Selector") && Node.Kind != TEXT("Sequence"))
				{
					return Sink.Error(TEXT("DST9202"), Node.Span,
						FString::Printf(TEXT("%s is not supported by the StateTree backend."), *Node.Kind),
						TEXT("Use Backend=BehaviorTree for decorators and services."));
				}
				if (Depth > FStateTreeActiveStates::MaxStates)
				{
					return Sink.Error(TEXT("DST9203"), Node.Span,
						FString::Printf(TEXT("StateTree supports at most %d active states, counting the root and the task."),
							int32(FStateTreeActiveStates::MaxStates)));
				}

				Locations.Add(FLocation{ Text.Len(), &Node });
				Text += FString::Printf(TEXT("State %s {\n"), *QuoteDstName(Name));
				if (Node.Kind == TEXT("Task"))
				{
					const FString Task = Node.Name.Equals(TEXT("Wait"), ESearchCase::CaseSensitive) ? FString(TEXT("Delay")) : Node.Name;
					Text += FString::Printf(TEXT("do %s("), *QuoteDstName(Task));
					Locations.Last().ArgumentsStart = Text.Len();
					Text += Node.Arguments;
					Text += TEXT(")\n");
				}

				// UE searches for a completion transition from the leaf up. Only the result that
				// advances this sibling list needs a transition. All other results reach the parent.
				if (Depth == 1)
				{
					Text += TEXT("-> TreeSucceeded on Succeeded\n-> TreeFailed on Failed\n");
				}
				else if (NextTrigger)
				{
					Text += FString::Printf(TEXT("-> Next on %s\n"), NextTrigger);
				}

				const TCHAR* Advance = Node.Kind == TEXT("Sequence") ? TEXT("Succeeded") : TEXT("Failed");
				TMap<FString, int32> SiblingNames;
				for (int32 I = 0; I < Node.Children.Num(); ++I)
				{
					const int32 Child = Node.Children[I];
					const FString& Label = Tree.Nodes[Child].Name;
					FString Unique = Label;
					if (int32* Count = SiblingNames.Find(Label))
					{
						do
						{
							Unique = FString::Printf(TEXT("%s_%d"), *Label, ++(*Count));
						} while (SiblingNames.Contains(Unique));
					}
					SiblingNames.Add(Unique, 1);
					if (!AddState(Tree, Child, Unique, Depth + 1, I + 1 < Node.Children.Num() ? Advance : nullptr, Sink))
					{
						return false;
					}
				}
				Text += TEXT("}\n");
				return true;
			}
		};
	}

	bool BuildDstPortableStateTree(const Lang::FDstPortableTree& Tree, const FString& ObjectPath,
		const FDstBuildOptions& Options, FDstFileResult& Result)
	{
		using namespace Lang;
		FDstDiagnosticSink& Sink = Result.Diagnostics;
		if (!Tree.Nodes.IsValidIndex(Tree.Root))
		{
			return Sink.Error(TEXT("DST9201"), Tree.Span, TEXT("A StateTree requires a root node."));
		}

		// Keep the native syntax private. The asset metadata, editor and diagnostics refer to the original Tree source.
		PortableST::FNativeDocument Native;
		Native.Text = FString::Printf(TEXT("StateTree(Name=\"%s\", Schema=%s) {\n"),
			*Tree.Name.ReplaceCharWithEscapedChar(), *QuoteDstName(Tree.Schema));
		if (!Native.AddState(Tree, Tree.Root, Tree.Nodes[Tree.Root].Name, 1, nullptr, Sink))
		{
			return false;
		}
		Native.Text += TEXT("}\n");

		const FDstSourceText& Source = Result.Unit->MainSource;
		FDstDiagnosticSink Local(Result.FilePath);
		FDstCompilationUnit Unit;
		Unit.MainSource = FDstSourceText(Result.FilePath, MoveTemp(Native.Text));
		Unit.Main = ParseDst(Unit.MainSource, Local);
		if (!Local.HasErrors())
		{
			Result.Lowered.Emplace();
			LowerDst(Unit, *Result.Lowered, Local);
			Result.Lowered->Tree.AssetPath = ObjectPath;
			for (auto& Place : Result.Lowered->Places.Spans)
			{
				Place.Value = Native.OriginalSpan(Place.Value, Source);
			}
		}
		for (const FDstDiagnostic& Message : Local.GetDiagnostics())
		{
			const FDstSpan Span = Native.OriginalSpan(Message.Span, Source);
			switch (Message.Severity)
			{
			case EDstSeverity::Error: Sink.Error(*Message.Code, Span, Message.Message, Message.Hint); break;
			case EDstSeverity::Warning: Sink.Warning(*Message.Code, Span, Message.Message, Message.Hint); break;
			case EDstSeverity::Info: Sink.Info(*Message.Code, Span, Message.Message, Message.Hint); break;
			}
		}

		if (Options.bGenerate && !Sink.HasErrors())
		{
			FDstGenerateOptions GenerateOptions;
			GenerateOptions.bSave = Options.bSave;
			GenerateOptions.SourceText = Source.GetText();
			const TArray<FString> Roots = DriverPrivate::GetEffectiveRoots(Options.Roots);
			GenerateOptions.SourcePath = DriverPrivate::MakeDstSourceRelativePath(Result.FilePath, Roots);
			Result.Generated.Emplace();
			return GenerateDst(Result.Lowered->Tree, Result.Lowered->Places, GenerateOptions, *Result.Generated, Sink);
		}
		return !Sink.HasErrors();
	}
}
