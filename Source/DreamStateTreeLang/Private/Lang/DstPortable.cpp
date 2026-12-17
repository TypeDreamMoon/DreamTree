// Copyright DreamMoon. All Rights Reserved.

#include "Lang/DstPortable.h"

#include "Lang/DstParser.h"
#include "Lang/DstPrinter.h"
#include "Lang/DstToken.h"

namespace UE::DreamStateTree::Lang
{
	namespace DstPortablePrivate
	{
		using EToken = EDstTokenKind;
		constexpr int32 MaxDepth = 128;

		static bool IsHeader(const FDstToken& Token)
		{
			return !Token.bQuoted && (Token.IsIdentifier(TEXT("Tree")) || Token.IsIdentifier(TEXT("BehaviorTree")));
		}

		struct FParser
		{
			const FDstSourceText& Source;
			FDstPortableTree& Tree;
			FDstDiagnosticSink& Sink;
			const TArray<FDstToken>& Tokens;
			int32 Cursor = 0;

			const FDstToken& Peek() const { return Tokens[Cursor]; }

			void SkipComments()
			{
				while (Peek().Is(EToken::Comment))
				{
					const FDstToken& Token = Tokens[Cursor++];
					Tree.Comments.Add(FDstComment{Token.Text, Token.Span, Token.Text.StartsWith(TEXT("/*"))});
				}
			}

			const FDstToken& Take()
			{
				const FDstToken& Result = Tokens[Cursor++];
				SkipComments();
				return Result;
			}

			bool Expect(EToken Kind)
			{
				if (!Peek().Is(Kind))
				{
					return Sink.Error(TEXT("DST2001"), Peek().Span,
						FString::Printf(TEXT("Expected '%s'."), GetDstTokenSpelling(Kind)));
				}
				Take();
				return true;
			}

			bool Header()
			{
				if (!IsHeader(Peek()))
				{
					return Sink.Error(TEXT("DST2004"), Peek().Span, TEXT("Expected Tree(...) or BehaviorTree(...)."));
				}
				Tree.bNativeBehaviorTree = Take().IsIdentifier(TEXT("BehaviorTree"));
				if (Tree.bNativeBehaviorTree)
				{
					Tree.Backend = TEXT("BehaviorTree");
				}
				if (!Expect(EToken::LeftParen))
				{
					return false;
				}

				TMap<FString, FDstSpan> Fields;
				while (!Peek().Is(EToken::RightParen))
				{
					if (!Peek().Is(EToken::Identifier) || Peek().bQuoted)
					{
						return Sink.Error(TEXT("DST2005"), Peek().Span, TEXT("Expected a named tree header argument."));
					}
					const FDstToken& Key = Take();
					if (Fields.Contains(Key.Text))
					{
						return Sink.Error(TEXT("DST2023"), Key.Span, FString::Printf(TEXT("The argument '%s' is given twice."), *Key.Text));
					}
					Fields.Add(Key.Text, Key.Span);
					if (!Expect(EToken::Assign))
					{
						return false;
					}

					const FDstToken& Value = Peek();
					if (Key.IsIdentifier(TEXT("Name")))
					{
						if (!Value.Is(EToken::String) || Value.Text.TrimStartAndEnd().IsEmpty())
						{
							return Sink.Error(TEXT("DST2001"), Value.Span, TEXT("Expected a non-empty quoted tree name."));
						}
						Tree.Name = Value.Text;
					}
					else if (Key.IsIdentifier(TEXT("Backend")) && !Tree.bNativeBehaviorTree)
					{
						if (Value.bQuoted || !(Value.IsIdentifier(TEXT("StateTree")) || Value.IsIdentifier(TEXT("BehaviorTree"))))
						{
							return Sink.Error(TEXT("DST2001"), Value.Span, TEXT("Expected Backend=StateTree or Backend=BehaviorTree."));
						}
						Tree.Backend = Value.Text;
					}
					else if (Key.IsIdentifier(TEXT("Schema")))
					{
						if (!Value.Is(EToken::Identifier))
						{
							return Sink.Error(TEXT("DST2001"), Value.Span, TEXT("Expected a schema name."));
						}
						Tree.Schema = Value.Text;
					}
					else if (Key.IsIdentifier(TEXT("Blackboard")))
					{
						if (!(Value.Is(EToken::Identifier) || Value.Is(EToken::String)) || Value.Text.TrimStartAndEnd().IsEmpty())
						{
							return Sink.Error(TEXT("DST2001"), Value.Span, TEXT("Expected a blackboard name or quoted asset path."));
						}
						Tree.Blackboard = Value.Text;
					}
					else
					{
						return Sink.Error(TEXT("DST2001"), Key.Span, FString::Printf(TEXT("Unexpected tree header argument '%s'."), *Key.Text));
					}
					Take();
					if (!Peek().Is(EToken::RightParen) && !Expect(EToken::Comma))
					{
						return false;
					}
				}

				if (Tree.Name.IsEmpty() || Tree.Backend.IsEmpty())
				{
					return Sink.Error(TEXT("DST2001"), Peek().Span, Tree.Name.IsEmpty()
						? TEXT("Missing Name=\"...\" in tree header.") : TEXT("Missing Backend=StateTree or Backend=BehaviorTree."));
				}
				const FString InvalidField = Tree.Backend == TEXT("StateTree") ? TEXT("Blackboard") : TEXT("Schema");
				if (const FDstSpan* Span = Fields.Find(InvalidField))
				{
					return Sink.Error(TEXT("DST2001"), *Span,
						FString::Printf(TEXT("%s is not a %s header argument."), *InvalidField, *Tree.Backend));
				}
				Take();
				return true;
			}

			bool Call(FDstPortableNode& Node, const FDstSpan& NameSpan)
			{
				if (!Peek().Is(EToken::LeftParen))
				{
					return Sink.Error(TEXT("DST2001"), Peek().Span, TEXT("Expected '(' after the node name."));
				}

				// Tokens keep parentheses in strings and comments opaque. Leave comments here in
				// the original slice, so a backend can read exactly what was written.
				const FDstSpan Open = Tokens[Cursor++].Span;
				int32 Depth = 1;
				while (!Peek().Is(EToken::RightParen) || Depth != 1)
				{
					if (Peek().Is(EToken::EndOfFile) || Peek().Is(EToken::RightBrace))
					{
						return Sink.Error(TEXT("DST2024"), Open, TEXT("The node call is missing its closing ')'."));
					}
					if (Peek().Is(EToken::LeftParen)) { ++Depth; }
					if (Peek().Is(EToken::RightParen)) { --Depth; }
					++Cursor;
				}
				const FDstSpan Close = Take().Span;
				Node.Span = FDstSpan::Join(Node.Span, Close);
				Node.ArgumentsSpan = Source.MakeSpan(Open.End(), Close.Offset - Open.End());
				Node.Arguments = Source.Slice(Node.ArgumentsSpan);

				// Reuse the language's argument grammar. Its errors refer to a slice, so map
				// their offsets back into this file, including on multiline calls.
				FDstDiagnosticSink Local(Source.GetPath());
				const FDstSourceText CallSource(Source.GetPath(), Source.Slice(FDstSpan::Join(NameSpan, Close)));
				if (!ParseDstExpression(CallSource, Local))
				{
					for (const FDstDiagnostic& Error : Local.GetDiagnostics())
					{
						Sink.Error(*Error.Code, Source.MakeSpan(NameSpan.Offset + Error.Span.Offset, Error.Span.Length), Error.Message, Error.Hint);
					}
					return false;
				}
				return true;
			}

			bool NodeAt(int32 Depth, int32& OutIndex)
			{
				const FDstToken& Start = Peek();
				if (Depth > MaxDepth)
				{
					return Sink.Error(TEXT("DST2001"), Start.Span, TEXT("The tree is nested too deeply."));
				}
				FDstPortableNode Node;
				const bool bComposite = Start.IsIdentifier(TEXT("Sequence")) || Start.IsIdentifier(TEXT("Selector"));
				if (Start.bQuoted || (!bComposite && Depth == 0))
				{
					return Sink.Error(TEXT("DST2001"), Start.Span, Depth == 0
						? TEXT("Expected a Sequence or Selector root.") : TEXT("Expected an unquoted node keyword."));
				}
				if (bComposite) { Node.Kind = Start.Text; }
				else if (Start.IsIdentifier(TEXT("do"))) { Node.Kind = TEXT("Task"); }
				else if (Start.IsIdentifier(TEXT("decorator"))) { Node.Kind = TEXT("Decorator"); }
				else if (Start.IsIdentifier(TEXT("service"))) { Node.Kind = TEXT("Service"); }
				else
				{
					return Sink.Error(TEXT("DST2001"), Start.Span, TEXT("Expected Sequence, Selector, do, decorator or service."));
				}
				Take();
				Node.Span = Start.Span;
				if (!Peek().Is(EToken::Identifier))
				{
					return Sink.Error(TEXT("DST2001"), Peek().Span, TEXT("Expected a node name."));
				}
				const FDstToken& Name = Take();
				Node.Name = Name.Text;
				if (!bComposite)
				{
					if (!Call(Node, Name.Span))
					{
						return false;
					}
					if (Node.Kind != TEXT("Task") || !Peek().Is(EToken::LeftBrace))
					{
						OutIndex = Tree.Nodes.Add(MoveTemp(Node));
						return true;
					}
				}

				if (!Expect(EToken::LeftBrace))
				{
					return false;
				}
				OutIndex = Tree.Nodes.Add(MoveTemp(Node));
				bool bHasChild = false;
				while (!Peek().Is(EToken::RightBrace))
				{
					if (Peek().Is(EToken::EndOfFile))
					{
						return Sink.Error(TEXT("DST2024"), Start.Span, TEXT("The node is missing its closing '}'."));
					}
					if (!bComposite && !Peek().IsIdentifier(TEXT("decorator")) && !Peek().IsIdentifier(TEXT("service")))
					{
						return Sink.Error(TEXT("DST2001"), Peek().Span, TEXT("A task accepts only decorators and services."));
					}
					int32 Child = INDEX_NONE;
					if (!NodeAt(Depth + 1, Child))
					{
						return false;
					}
					// Recursion may reallocate Nodes. Reacquire the parent by index.
					Tree.Nodes[OutIndex].Children.Add(Child);
					const FString& Kind = Tree.Nodes[Child].Kind;
					bHasChild |= Kind != TEXT("Decorator") && Kind != TEXT("Service");
					if (Peek().Is(EToken::Semicolon)) { Take(); }
				}
				if (bComposite && !bHasChild)
				{
					return Sink.Error(TEXT("DST2001"), Start.Span, TEXT("A composite needs a task or a child composite."));
				}
				Tree.Nodes[OutIndex].Span = FDstSpan::Join(Start.Span, Take().Span);
				return true;
			}

			bool Parse()
			{
				SkipComments();
				const FDstSpan Start = Peek().Span;
				if (!Header() || !Expect(EToken::LeftBrace) || !NodeAt(0, Tree.Root))
				{
					return false;
				}
				if (!Peek().Is(EToken::RightBrace))
				{
					return Sink.Error(TEXT("DST2001"), Peek().Span, TEXT("Expected '}' after the single root node."));
				}
				Tree.Span = FDstSpan::Join(Start, Take().Span);
				return Peek().Is(EToken::EndOfFile) || Sink.Error(TEXT("DST2003"), Peek().Span, TEXT("A file holds exactly one tree."));
			}
		};

		static FString QuoteString(const FString& Value)
		{
			FDstLiteralExpr Literal;
			Literal.LiteralKind = EDstLiteralKind::String;
			Literal.Text = Value;
			return PrintDstExpr(Literal);
		}

		struct FPrinter
		{
			const FDstPortableTree& Tree;
			FString Text;
			int32 NextComment = 0;

			void CommentsBefore(int32 Offset, const FString& Indent)
			{
				while (Tree.Comments.IsValidIndex(NextComment) && Tree.Comments[NextComment].Span.Offset < Offset)
				{
					Text += Indent + Tree.Comments[NextComment++].Text + TEXT("\n");
				}
			}

			void PrintNode(int32 Index, int32 Depth)
			{
				if (!Tree.Nodes.IsValidIndex(Index) || Depth > MaxDepth)
				{
					return;
				}
				const FDstPortableNode& Node = Tree.Nodes[Index];
				const FString Indent = FString::ChrN((Depth + 1) * 4, TEXT(' '));
				CommentsBefore(Node.Span.Offset, Indent);
				const bool bComposite = Node.Kind == TEXT("Selector") || Node.Kind == TEXT("Sequence");
				if (bComposite)
				{
					Text += Indent + Node.Kind + TEXT(" ") + QuoteDstName(Node.Name);
				}
				else
				{
					const TCHAR* Keyword = Node.Kind == TEXT("Decorator") ? TEXT("decorator ")
						: Node.Kind == TEXT("Service") ? TEXT("service ") : TEXT("do ");
					Text += Indent + Keyword;
					const FString Call = QuoteDstName(Node.Name) + TEXT("(") + Node.Arguments + TEXT(")");
					// The expression-only parser doesn't retain trivia. Keep commented calls verbatim.
					FDstDiagnosticSink Sink;
					FDstExprPtr Expr;
					if (!Call.Contains(TEXT("//")) && !Call.Contains(TEXT("/*")))
					{
						Expr = ParseDstExpression(FDstSourceText(FString(), Call), Sink);
					}
					Text += Expr ? PrintDstExpr(*Expr, Depth + 1, Indent.Len() + FCString::Strlen(Keyword)) : Call;
				}
				if (bComposite || !Node.Children.IsEmpty())
				{
					Text += TEXT(" {\n");
					for (int32 Child : Node.Children)
					{
						PrintNode(Child, Depth + 1);
					}
					CommentsBefore(Node.Span.End(), Indent + TEXT("    "));
					Text += Indent + TEXT("}");
				}
				Text += TEXT("\n");
			}

			FString Print()
			{
				CommentsBefore(Tree.Span.Offset, FString());
				Text += Tree.bNativeBehaviorTree ? TEXT("BehaviorTree(Name=") : TEXT("Tree(Name=");
				Text += QuoteString(Tree.Name);
				if (!Tree.bNativeBehaviorTree)
				{
					Text += TEXT(", Backend=") + Tree.Backend;
				}
				if (Tree.Backend == TEXT("StateTree"))
				{
					Text += TEXT(", Schema=") + QuoteDstName(Tree.Schema);
				}
				if (!Tree.Blackboard.IsEmpty())
				{
					Text += TEXT(", Blackboard=");
					Text += IsDstPlainIdentifier(Tree.Blackboard) ? Tree.Blackboard : QuoteString(Tree.Blackboard);
				}
				Text += TEXT(")\n{\n");
				PrintNode(Tree.Root, 0);
				CommentsBefore(Tree.Span.End(), TEXT("    "));
				Text += TEXT("}\n");
				CommentsBefore(MAX_int32, FString());
				return Text.Replace(TEXT("\r\n"), TEXT("\n")).Replace(TEXT("\r"), TEXT("\n"));
			}
		};
	}

	bool IsDstPortable(const FString& Text)
	{
		// Avoid an extra lex of ordinary StateTree files. Only a leading comment needs the lexer.
		FStringView Start(Text);
		if (!Start.IsEmpty() && Start[0] == static_cast<TCHAR>(0xFEFF))
		{
			Start.RightChopInline(1);
		}
		Start.TrimStartInline();
		if (!Start.StartsWith(TEXT("/")) && !Start.StartsWith(TEXT("Tree"), ESearchCase::CaseSensitive)
			&& !Start.StartsWith(TEXT("BehaviorTree"), ESearchCase::CaseSensitive))
		{
			return false;
		}
		FDstDiagnosticSink Sink;
		return DstPortablePrivate::IsHeader(LexDst(FDstSourceText(FString(), Text), Sink)[0]);
	}

	bool ParseDstPortable(const FDstSourceText& Source, FDstPortableTree& OutTree, FDstDiagnosticSink& Sink)
	{
		OutTree = FDstPortableTree();
		FDstLexOptions Options;
		Options.bEmitComments = true;
		const int32 Errors = Sink.NumErrors();
		const TArray<FDstToken> Tokens = LexDst(Source, Sink, Options);
		FDstPortableTree Tree;
		DstPortablePrivate::FParser Parser{Source, Tree, Sink, Tokens};
		if (Sink.NumErrors() != Errors || !Parser.Parse())
		{
			return false;
		}
		OutTree = MoveTemp(Tree);
		return true;
	}

	FString PrintDstPortable(const FDstPortableTree& Tree)
	{
		return DstPortablePrivate::FPrinter{Tree, FString()}.Print();
	}
}
