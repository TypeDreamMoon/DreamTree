// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBlackboard.h"

#include "DstPortableBackend.h"
#include "Lang/DstPrinter.h"
#include "Lang/DstToken.h"

namespace UE::DreamStateTree::Compiler::BlackboardPrivate
{
	using namespace Lang;

	static FString Quote(const FString& Text)
	{
		// The lexer accepts the standard FString escapes except for apostrophes.
		return TEXT("\"") + Text.ReplaceCharWithEscapedChar().Replace(TEXT("\\'"), TEXT("'")) + TEXT("\"");
	}

	bool Parse(const FDstSourceText& Source, FBoard& Board, FDstDiagnosticSink& Sink, bool bHeaderOnly)
	{
		using EKind = EDstTokenKind;
		const int32 Before = Sink.NumErrors();
		const TArray<FDstToken> Tokens = LexDst(Source, Sink);
		if (Sink.NumErrors() != Before)
		{
			return false;
		}

		int32 Pos = 0;
		auto Take = [&](EKind Kind)
		{
			if (!Tokens[Pos].Is(Kind))
			{
				return false;
			}
			++Pos;
			return true;
		};

		// The header and the optional entry metadata are both lists of named strings.
		auto Attributes = [&](const TCHAR* First, FString& A, const TCHAR* Second, FString& B)
		{
			do
			{
				const FDstToken& Field = Tokens[Pos];
				FString* Value = Field.IsIdentifier(First) ? &A : Field.IsIdentifier(Second) ? &B : nullptr;
				if (!Value || !Value->IsEmpty())
				{
					return Sink.Error(TEXT("DST9401"), Field.Span,
						FString::Printf(TEXT("Expected %s or %s, each at most once."), First, Second));
				}
				++Pos;
				if (!Take(EKind::Assign) || !Tokens[Pos].Is(EKind::String) || Tokens[Pos].Text.IsEmpty())
				{
					return Sink.Error(TEXT("DST9402"), Tokens[Pos].Span, TEXT("Expected '=' and a nonempty string."));
				}
				*Value = Tokens[Pos++].Text;
			} while (Take(EKind::Comma));
			return true;
		};

		Board.Span = Tokens[0].Span;
		if (!Tokens[0].IsIdentifier(TEXT("Blackboard")) || !Take(EKind::Identifier) || !Take(EKind::LeftParen))
		{
			return Sink.Error(TEXT("DST9400"), Tokens[Pos].Span, TEXT("Expected Blackboard(Name=\"AI/BB_Name\")."));
		}
		if (!Attributes(TEXT("Name"), Board.Name, TEXT("Parent"), Board.Parent))
		{
			return false;
		}
		if (Board.Name.TrimStartAndEnd().IsEmpty() || !Take(EKind::RightParen))
		{
			return Sink.Error(TEXT("DST9403"), Tokens[Pos].Span, TEXT("The header needs a Name and a closing ')'."));
		}
		if (bHeaderOnly)
		{
			return true;
		}
		if (!Take(EKind::LeftBrace))
		{
			return Sink.Error(TEXT("DST9404"), Tokens[Pos].Span, TEXT("Expected '{' before the blackboard keys."));
		}

		while (!Take(EKind::RightBrace))
		{
			FKeyDecl& Key = Board.Keys.AddDefaulted_GetRef();
			Key.Span = Tokens[Pos].Span;
			Key.bSynced = Tokens[Pos].IsIdentifier(TEXT("Synced"));
			if (Key.bSynced)
			{
				++Pos;
			}
			if (!Take(EKind::Identifier))
			{
				return Sink.Error(TEXT("DST9405"), Tokens[Pos].Span, TEXT("Expected a key type or '}'."));
			}
			Key.Type = Tokens[Pos - 1].Text;
			if (Take(EKind::LeftParen))
			{
				if (!Tokens[Pos].Is(EKind::String) || Tokens[Pos].Text.IsEmpty())
				{
					return Sink.Error(TEXT("DST9406"), Tokens[Pos].Span, TEXT("Expected a quoted type path such as \"/Script/Engine.Pawn\"."));
				}
				Key.TypePath = Tokens[Pos++].Text;
				if (!Take(EKind::RightParen))
				{
					return Sink.Error(TEXT("DST9407"), Tokens[Pos].Span, TEXT("Expected ')' after the type path."));
				}
			}
			if (!Take(EKind::Identifier))
			{
				return Sink.Error(TEXT("DST9408"), Tokens[Pos].Span, TEXT("Expected a blackboard key name."));
			}
			Key.Name = Tokens[Pos - 1].Text;
			if (Take(EKind::LeftBracket))
			{
				if (!Attributes(TEXT("Category"), Key.Category, TEXT("Description"), Key.Description))
				{
					return false;
				}
				if (!Take(EKind::RightBracket))
				{
					return Sink.Error(TEXT("DST9409"), Tokens[Pos].Span, TEXT("Expected ']' after key metadata."));
				}
			}
			if (!Take(EKind::Semicolon))
			{
				return Sink.Error(TEXT("DST9410"), Tokens[Pos].Span, TEXT("Expected ';' after the key declaration."));
			}
		}
		return Tokens[Pos].Is(EKind::EndOfFile) || Sink.Error(TEXT("DST9411"), Tokens[Pos].Span, TEXT("Unexpected text after the blackboard."));
	}

	FString Print(const FBoard& Board)
	{
		FString Text = TEXT("Blackboard(Name=") + Quote(Board.Name);
		if (!Board.Parent.IsEmpty())
		{
			Text += TEXT(", Parent=") + Quote(Board.Parent);
		}
		Text += TEXT(")\n{\n");
		for (const FKeyDecl& Key : Board.Keys)
		{
			Text += Key.bSynced ? TEXT("    Synced ") : TEXT("    ");
			Text += QuoteDstName(Key.Type);
			if (!Key.TypePath.IsEmpty())
			{
				Text += TEXT("(") + Quote(Key.TypePath) + TEXT(")");
			}
			Text += TEXT(" ") + QuoteDstName(Key.Name);
			TArray<FString> Metadata;
			if (!Key.Category.IsEmpty())
			{
				Metadata.Add(TEXT("Category=") + Quote(Key.Category));
			}
			if (!Key.Description.IsEmpty())
			{
				Metadata.Add(TEXT("Description=") + Quote(Key.Description));
			}
			if (!Metadata.IsEmpty())
			{
				Text += TEXT(" [") + FString::Join(Metadata, TEXT(", ")) + TEXT("]");
			}
			Text += TEXT(";\n");
		}
		return Text + TEXT("}\n");
	}
}

namespace UE::DreamStateTree::Compiler
{
	bool ReadDstBlackboardHeader(const Lang::FDstSourceText& Source, FString& OutName, FString& OutParent, Lang::FDstDiagnosticSink& Sink)
	{
		BlackboardPrivate::FBoard Board;
		if (!BlackboardPrivate::Parse(Source, Board, Sink, true))
		{
			return false;
		}
		OutName = MoveTemp(Board.Name);
		OutParent = MoveTemp(Board.Parent);
		return true;
	}

	bool FormatDstBlackboard(const Lang::FDstSourceText& Source, FString& OutText, Lang::FDstDiagnosticSink& Sink)
	{
		BlackboardPrivate::FBoard Board;
		if (!BlackboardPrivate::Parse(Source, Board, Sink))
		{
			return false;
		}
		// Keep the author's layout when there are comments. Reprinting declarations would drop them.
		const FString& Text = Source.GetText();
		OutText = Text.Contains(TEXT("//")) || Text.Contains(TEXT("/*")) ? Text : BlackboardPrivate::Print(Board);
		return true;
	}
}
