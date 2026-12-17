// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBTNodes.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTree/Composites/BTComposite_Selector.h"
#include "BehaviorTree/Composites/BTComposite_Sequence.h"
#include "BehaviorTree/Decorators/BTDecorator_Blackboard.h"
#include "BehaviorTree/Tasks/BTTask_RunBehavior.h"
#include "BehaviorTree/Tasks/BTTask_RunStateTree.h"
#include "BehaviorTree/Tasks/BTTask_Wait.h"
#include "BehaviorTree/ValueOrBBKey.h"
#include "Components/StateTreeAIComponentSchema.h"
#include "DstLowerPrivate.h"
#include "DstPortableBackend.h"
#include "DstValues.h"
#include "Lang/DstParser.h"
#include "Lang/DstPrinter.h"
#include "Misc/PackageName.h"
#include "StateTree.h"
#include "StateTreeReference.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace UE::DreamStateTree::Compiler::PortableBT
{
	using namespace Lang;

	namespace
	{
		UClass* ResolveNode(const FDstPortableNode& Source)
		{
			if (Source.Kind == TEXT("Sequence")) return UBTComposite_Sequence::StaticClass();
			if (Source.Kind == TEXT("Selector")) return UBTComposite_Selector::StaticClass();

			UClass* Base = nullptr;
			if (Source.Kind == TEXT("Task")) Base = UBTTaskNode::StaticClass();
			if (Source.Kind == TEXT("Service")) Base = UBTService::StaticClass();
			if (Source.Kind == TEXT("Decorator")) Base = UBTDecorator::StaticClass();
			if (!Base || Source.Name.IsEmpty()) return nullptr;

			const FString Prefix = TEXT("BT") + Source.Kind + TEXT("_");
			const FString FullName = Source.Name.StartsWith(Prefix) ? Source.Name : Prefix + Source.Name;
			TArray<UClass*> Classes;
			GetDerivedClasses(Base, Classes, true);
			UClass* Found = nullptr;
			for (UClass* Class : Classes)
			{
				if (!Class->HasAnyClassFlags(CLASS_Native) ||
					Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists | CLASS_Transient))
				{
					continue;
				}
				if (Class->GetName() == FullName || Class->GetName() == Source.Name)
				{
					if (Found) return nullptr;
					Found = Class;
				}
			}
			return Found;
		}

		bool IsEditable(const FProperty& Field)
		{
			return Field.HasAnyPropertyFlags(CPF_Edit) &&
				!Field.HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_DisableEditOnInstance | CPF_EditConst);
		}

		const UBlackboardKeyType* KeyType(const UBlackboardData* Blackboard, FName Key)
		{
			const FBlackboardEntry* Entry = Blackboard ? Blackboard->GetKey(Blackboard->GetKeyID(Key)) : nullptr;
			return Entry ? Entry->KeyType.Get() : nullptr;
		}

		FString FieldName(const UBTNode& Node, const FDstArgument& Arg, int32 Index)
		{
			if (Node.IsA<UBTTask_Wait>())
			{
				if (Arg.Name == TEXT("Duration") || (!Arg.IsNamed() && Index == 0)) return TEXT("WaitTime");
				if (!Arg.IsNamed() && Index == 1) return TEXT("RandomDeviation");
			}
			if (Node.IsA<UBTTask_RunStateTree>() && (Arg.Name == TEXT("StateTree") || (!Arg.IsNamed() && Index == 0)))
			{
				return TEXT("StateTreeRef");
			}
			if (Arg.Name == TEXT("Key") && Node.GetClass()->FindPropertyByName(TEXT("BlackboardKey"))) return TEXT("BlackboardKey");
			return Arg.Name;
		}

		bool ApplyValue(FProperty& Field, UBTNode& Node, const FDstExpr& Expr, const UBlackboardData* Blackboard, FString& Error)
		{
			FProperty* Value = &Field;
			void* Container = &Node;
			if (const FStructProperty* Struct = CastField<FStructProperty>(&Field))
			{
				if (Struct->Struct == FBlackboardKeySelector::StaticStruct())
				{
					Container = Struct->ContainerPtrToValuePtr<FBlackboardKeySelector>(&Node);
					Value = Struct->Struct->FindPropertyByName(TEXT("SelectedKeyName"));
				}
				else if (Struct->Struct->IsChildOf(FValueOrBlackboardKeyBase::StaticStruct()))
				{
					FValueOrBlackboardKeyBase* Binding = Struct->ContainerPtrToValuePtr<FValueOrBlackboardKeyBase>(&Node);
					if (const FDstMemberExpr* Member = Expr.As<FDstMemberExpr>())
					{
						const FDstNameExpr* Root = Member->Object->As<FDstNameExpr>();
						if (Root && (Root->Name == TEXT("BB") || Root->Name == TEXT("Blackboard")))
						{
							if (Member->Member.Len() >= NAME_SIZE)
							{
								Error = TEXT("The blackboard key is too long.");
								return false;
							}
							const FName Name(*Member->Member);
							const UBlackboardKeyType* Type = KeyType(Blackboard, Name);
							if (!Type || !Binding->IsCompatibleType(Type))
							{
								Error = FString::Printf(TEXT("Missing or incompatible blackboard key '%s'."), *Member->Member);
								return false;
							}
							Binding->SetKey(Name);
							return true;
						}
					}
					Binding->SetKey(NAME_None);
					Container = Binding;
					Value = Struct->Struct->FindPropertyByName(TEXT("DefaultValue"));
				}
			}

			FString Text;
			if (!Value || !DstLiteralToExportText(Expr, *Value, {}, Text, Error) ||
				!Value->ImportText_InContainer(*Text, Container, &Node, PPF_None))
			{
				if (Error.IsEmpty()) Error = TEXT("The engine cannot import this value.");
				return false;
			}
			if (const FNumericProperty* Number = CastField<FNumericProperty>(Value); Number && !Number->IsEnum())
			{
				const void* Ptr = Value->ContainerPtrToValuePtr<void>(Container);
				const double Actual = Number->IsFloatingPoint() ? Number->GetFloatingPointPropertyValue(Ptr)
					: FCString::Atod(*Text);
				if (!FMath::IsFinite(Actual) ||
					(Field.HasMetaData(TEXT("ClampMin")) && Actual < Field.GetDoubleMetaData(TEXT("ClampMin"))) ||
					(Field.HasMetaData(TEXT("ClampMax")) && Actual > Field.GetDoubleMetaData(TEXT("ClampMax"))))
				{
					Error = TEXT("The value is outside the allowed range.");
					return false;
				}
			}
			return true;
		}

		// On a clean checkout a check batch has no UStateTree yet. Prefer the freshly
		// checked declaration to any older asset at the same path, including its parameters.
		bool CheckStateReference(const FDstExpr& Expr, const TMap<FString, Model::FDstTree>& Trees,
			bool& bHandled, FDstSpan Span, FDstDiagnosticSink& Sink)
		{
			FString Path;
			const FDstCallExpr* Overrides = TryGetDstAssetPath(Expr, Path) ? nullptr : Expr.As<FDstCallExpr>();
			const FDstExpr* Asset = Overrides ? Overrides->Callee.Get() : &Expr;
			if (!Asset) return Sink.Error(TEXT("DST9307"), Span, TEXT("Expected a StateTree reference."));
			if (!TryGetDstAssetPath(*Asset, Path))
			{
				if (const FDstNameExpr* Name = Asset->As<FDstNameExpr>()) Path = Name->Name;
				else if (const FDstLiteralExpr* Literal = Asset->As<FDstLiteralExpr>(); Literal && Literal->LiteralKind == EDstLiteralKind::String)
				{
					Path = Literal->Text;
				}
				else return true;
			}

			const Model::FDstTree* Target = nullptr;
			if (Path.Contains(TEXT("/")))
			{
				Target = Trees.Find(DstOutputPath(Path).ToLower());
			}
			else
			{
				for (const auto& Pair : Trees)
				{
					if (!FPackageName::ObjectPathToObjectName(Pair.Key).Equals(Path, ESearchCase::IgnoreCase)) continue;
					if (Target)
					{
						return Sink.Error(TEXT("DST9306"), Span, TEXT("Ambiguous RunStateTree target. Use Path(Game, \"Folder/Tree\")."));
					}
					Target = &Pair.Value;
				}
			}
			if (!Target) return true; // External references still use the normal asset resolver.
			bHandled = true;
			const UClass* Schema = FindObject<UClass>(nullptr, *Target->SchemaClass);
			if (!Schema || !Schema->IsChildOf(UStateTreeAIComponentSchema::StaticClass()))
			{
				return Sink.Error(TEXT("DST9305"), Span, TEXT("RunStateTree requires a StateTree using the AIComponent schema."));
			}
			if (!Overrides) return true;
			if (Overrides->Meta) return Sink.Error(TEXT("DST9307"), Span, TEXT("StateTree references cannot contain node settings."));

			Lowering::FParamSet Parameters;
			Parameters.Params = Target->Parameters;
			FString Error;
			if (!Parameters.Build(Error)) return Sink.Error(TEXT("DST9307"), Span, Error);
			TSet<FString> Assigned;
			int32 Next = 0;
			for (const FDstArgumentPtr& Arg : Overrides->Args)
			{
				FString Name = Arg->Name;
				if (!Arg->IsNamed() && Parameters.Params.IsValidIndex(Next)) Name = Parameters.Params[Next++].Name;
				const FProperty* Field = Parameters.Find(Name) ? Parameters.FindProperty(Name) : nullptr;
				if (!Field || Assigned.Contains(Name) || Arg->bOutput || !Arg->Value)
				{
					return Sink.Error(TEXT("DST9307"), Span, FString::Printf(TEXT("Invalid or duplicate StateTree parameter '%s'."), *Name));
				}
				Assigned.Add(Name);
				FString Text;
				if (!DstLiteralToExportText(*Arg->Value, *Field, {}, Text, Error))
				{
					return Sink.Error(TEXT("DST9307"), Span, FString::Printf(TEXT("StateTree parameter '%s': %s"), *Name, *Error));
				}
			}
			return true;
		}

		bool CheckKeys(UBTNode& Node, const UBlackboardData* Blackboard, FDstSpan Span, FDstDiagnosticSink& Sink)
		{
			for (TFieldIterator<FStructProperty> It(Node.GetClass()); It; ++It)
			{
				if (!IsEditable(**It) || It->Struct != FBlackboardKeySelector::StaticStruct()) continue;
				FBlackboardKeySelector& Key = *It->ContainerPtrToValuePtr<FBlackboardKeySelector>(&Node);
				if (Key.SelectedKeyName.IsNone() && Key.IsNone()) continue;

				const UBlackboardKeyType* Type = KeyType(Blackboard, Key.SelectedKeyName);
				if (!Type || (!Key.AllowedTypes.IsEmpty() && !Key.AllowedTypes.ContainsByPredicate(
					[Type](UBlackboardKeyType* Filter) { return Filter && Type->IsAllowedByFilter(Filter); })))
				{
					return Sink.Error(TEXT("DST9304"), Span, FString::Printf(
						TEXT("'%s.%s' requires a compatible blackboard key. '%s' is missing or incompatible."),
						*Node.GetClass()->GetName(), *It->GetName(), *Key.SelectedKeyName.ToString()));
				}
				Key.ResolveSelectedKey(*Blackboard);
			}
			if (Node.IsA<UBTDecorator_Blackboard>())
			{
				// UE stores the editor's three operation enums as a single runtime byte.
				FPropertyChangedEvent Change(FBlackboardKeySelector::StaticStruct()->FindPropertyByName(TEXT("SelectedKeyType")));
				Node.PostEditChangeProperty(Change);
			}
			return true;
		}
	}

	UBTNode* MakeNode(const FDstPortableNode& Source, UBehaviorTree& Preview, const FDstBuildOptions& Options, FDstDiagnosticSink& Sink)
	{
		UClass* Class = ResolveNode(Source);
		if (!Class || Class->IsChildOf(UBTTask_RunBehavior::StaticClass()))
		{
			Sink.Error(TEXT("DST9300"), Source.Span, FString::Printf(TEXT("Unknown, ambiguous or unsupported native %s '%s'."), *Source.Kind, *Source.Name));
			return nullptr;
		}

		UBTNode* Node = NewObject<UBTNode>(&Preview, Class, NAME_None, RF_Transactional);
		if (Node->IsA<UBTCompositeNode>() && !Source.Name.IsEmpty()) Node->NodeName = Source.Name;

		FDstDiagnosticSink Local;
		const FString Prefix = TEXT("Node(");
		const FDstExprPtr Expr = ParseDstExpression(FDstSourceText(Sink.GetFilePath(), Prefix + Source.Arguments + TEXT(")")), Local);
		auto SourceSpan = [&](FDstSpan Span)
		{
			if (Source.ArgumentsSpan.IsEmpty()) return Source.Span;
			Span.Offset += Source.ArgumentsSpan.Offset - Prefix.Len();
			if (Span.Line == 1) Span.Column += Source.ArgumentsSpan.Column - 1 - Prefix.Len();
			Span.Line += Source.ArgumentsSpan.Line - 1;
			return Span;
		};
		const FDstCallExpr* Call = Expr ? Expr->As<FDstCallExpr>() : nullptr;
		if (!Call || Local.HasErrors() || Call->Meta)
		{
			const FDstDiagnostic* Error = Local.FirstError();
			Sink.Error(TEXT("DST9301"), Error ? SourceSpan(Error->Span) : Source.Span,
				Error ? Error->Message : TEXT("Invalid BehaviorTree argument list."));
			return nullptr;
		}
		TSet<FProperty*> Assigned;
		bool bCheckedReference = false;
		for (int32 Index = 0; Index < Call->Args.Num(); ++Index)
		{
			const FDstArgument& Arg = *Call->Args[Index];
			const FString Name = FieldName(*Node, Arg, Index);
			FProperty* Field = Name.Len() < NAME_SIZE ? Class->FindPropertyByName(FName(*Name)) : nullptr;
			if (!Field && !Name.IsEmpty() && Name.Len() < NAME_SIZE - 1) Field = Class->FindPropertyByName(FName(*(TEXT("b") + Name)));
			if (!Field || !IsEditable(*Field) || Field->ArrayDim != 1 || Assigned.Contains(Field) || Arg.bOutput || !Arg.Value)
			{
				Sink.Error(TEXT("DST9302"), SourceSpan(Arg.Span), FString::Printf(TEXT("Unknown, duplicate or unsupported argument '%s' on '%s'."), *Arg.Name, *Source.Name));
				return nullptr;
			}
			Assigned.Add(Field);
			if (Node->IsA<UBTTask_RunStateTree>() && Field->GetFName() == TEXT("StateTreeRef"))
			{
				if (FDstLiteralExpr* Literal = Arg.Value->As<FDstLiteralExpr>();
					Literal && Literal->LiteralKind == EDstLiteralKind::String && Literal->Text.Contains(TEXT("/")))
				{
					Literal->Text = DstOutputPath(Literal->Text);
				}
				if (!Options.bGenerate && Options.CheckStateTrees)
				{
					if (!CheckStateReference(*Arg.Value, *Options.CheckStateTrees, bCheckedReference, SourceSpan(Arg.Value->Span), Sink)) return nullptr;
					if (bCheckedReference) continue;
				}
			}
			FString Error;
			if (!ApplyValue(*Field, *Node, *Arg.Value, Preview.BlackboardAsset, Error))
			{
				Sink.Error(TEXT("DST9303"), SourceSpan(Arg.Value->Span), FString::Printf(TEXT("%s.%s: %s"), *Source.Name, *Name, *Error));
				return nullptr;
			}
		}

		if (Node->IsA<UBTTask_RunStateTree>() && !bCheckedReference)
		{
			const FProperty* Field = Class->FindPropertyByName(TEXT("StateTreeRef"));
			const UStateTree* Tree = Field->ContainerPtrToValuePtr<FStateTreeReference>(Node)->GetStateTree();
			if (!Tree || !Tree->IsReadyToRun() || !Cast<UStateTreeAIComponentSchema>(Tree->GetSchema()))
			{
				Sink.Error(TEXT("DST9305"), Source.Span, TEXT("RunStateTree requires a compiled StateTree using the AIComponent schema."));
				return nullptr;
			}
		}
		return CheckKeys(*Node, Preview.BlackboardAsset, Source.Span, Sink) ? Node : nullptr;
	}

	bool ReadNode(const UBTNode& Instance, FDstPortableNode& Out, FDstDiagnosticSink& Sink)
	{
		const UClass* Class = Instance.GetClass();
		if (Class == UBTComposite_Sequence::StaticClass()) Out.Kind = TEXT("Sequence");
		else if (Class == UBTComposite_Selector::StaticClass()) Out.Kind = TEXT("Selector");
		else if (Instance.IsA<UBTTaskNode>()) Out.Kind = TEXT("Task");
		else if (Instance.IsA<UBTDecorator>()) Out.Kind = TEXT("Decorator");
		else if (Instance.IsA<UBTService>()) Out.Kind = TEXT("Service");

		const bool bComposite = Instance.IsA<UBTCompositeNode>();
		Out.Name = bComposite ? Instance.GetNodeName() : Class->GetName();
		if (!bComposite) Out.Name.RemoveFromStart(TEXT("BT") + Out.Kind + TEXT("_"));
		if (ResolveNode(Out) != Class || Instance.IsA<UBTTask_RunBehavior>())
		{
			return Sink.Error(TEXT("DST9321"), {}, FString::Printf(TEXT("Cannot represent BehaviorTree node class '%s'."), *Class->GetPathName()));
		}

		TArray<FString> Args;
		for (TFieldIterator<FProperty> It(Class); It; ++It)
		{
			const FProperty& Field = **It;
			if (!IsEditable(Field)) continue;
			if (bComposite && Field.GetFName() == TEXT("NodeName")) continue;
			const UObject* Default = Class->GetDefaultObject();
			const FProperty* Value = &Field;
			const void* Container = &Instance;
			FString Name = Field.GetName();
			if (Instance.IsA<UBTTask_Wait>() && Name == TEXT("WaitTime")) Name = TEXT("Duration");

			if (const FStructProperty* Struct = CastField<FStructProperty>(&Field))
			{
				if (Struct->Struct == FBlackboardKeySelector::StaticStruct())
				{
					const FBlackboardKeySelector* Key = Struct->ContainerPtrToValuePtr<FBlackboardKeySelector>(&Instance);
					if (Key->SelectedKeyName.IsNone() && Key->IsNone()) continue;
					if (Name == TEXT("BlackboardKey")) Name = TEXT("Key");
					Args.Add(Name + TEXT(" = ") + QuoteDstName(Key->SelectedKeyName.ToString()));
					continue;
				}
				if (Struct->Struct->IsChildOf(FValueOrBlackboardKeyBase::StaticStruct()))
				{
					const FValueOrBlackboardKeyBase* Binding = Struct->ContainerPtrToValuePtr<FValueOrBlackboardKeyBase>(&Instance);
					if (!Binding->GetKey().IsNone())
					{
						Args.Add(Name + TEXT(" = BB.") + QuoteDstName(Binding->GetKey().ToString()));
						continue;
					}
					Container = Binding;
					Value = Struct->Struct->FindPropertyByName(TEXT("DefaultValue"));
				}
			}
			if (Field.Identical_InContainer(&Instance, Default)) continue;
			if (!Value || bComposite || Field.ArrayDim != 1)
			{
				return Sink.Error(TEXT("DST9322"), {}, FString::Printf(TEXT("Cannot represent modified property '%s.%s'."), *Out.Name, *Name));
			}
			const FDstExprPtr Literal = DstExportTextToLiteral(DstExportDefault(*Value, Container), *Value, {});
			if (!Literal)
			{
				return Sink.Error(TEXT("DST9323"), {}, FString::Printf(TEXT("Cannot export '%s.%s' as a literal."), *Out.Name, *Name));
			}
			Args.Add(Name + TEXT(" = ") + PrintDstExpr(*Literal));
		}
		Out.Arguments = FString::Join(Args, TEXT(", "));
		return true;
	}
}
