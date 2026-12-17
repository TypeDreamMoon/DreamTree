// Copyright DreamMoon. All Rights Reserved.

#include "DstPortableBlackboard.h"

#include "AISystem.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/Blackboard/BlackboardKeyAllTypes.h"
#include "BehaviorTree/BlackboardData.h"
#include "DstPortableBackend.h"
#include "GameFramework/Actor.h"
#include "Misc/FeedbackContext.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace UE::DreamStateTree::Compiler::BlackboardPrivate
{
	struct FKeyKind
	{
		const TCHAR* Name;
		UClass* Class;
	};

	static TConstArrayView<FKeyKind> Kinds()
	{
		static const FKeyKind Table[] = {
			{ TEXT("Bool"), UBlackboardKeyType_Bool::StaticClass() },
			{ TEXT("Int"), UBlackboardKeyType_Int::StaticClass() },
			{ TEXT("Float"), UBlackboardKeyType_Float::StaticClass() },
			{ TEXT("String"), UBlackboardKeyType_String::StaticClass() },
			{ TEXT("Name"), UBlackboardKeyType_Name::StaticClass() },
			{ TEXT("Vector"), UBlackboardKeyType_Vector::StaticClass() },
			{ TEXT("Rotator"), UBlackboardKeyType_Rotator::StaticClass() },
			{ TEXT("Object"), UBlackboardKeyType_Object::StaticClass() },
			{ TEXT("Class"), UBlackboardKeyType_Class::StaticClass() },
			{ TEXT("Enum"), UBlackboardKeyType_Enum::StaticClass() },
			{ TEXT("Struct"), UBlackboardKeyType_Struct::StaticClass() },
		};
		return Table;
	}

	struct FResolvedKey
	{
		UClass* KeyClass = nullptr;
		UObject* Parameter = nullptr;
	};

	static bool FitsByte(const UEnum& Enum)
	{
		const int32 Count = Enum.NumEnums() - (Enum.ContainsExistingMax() ? 1 : 0);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const int64 Value = Enum.GetValueByIndex(Index);
			if (Value < 0 || Value > MAX_uint8)
			{
				return false;
			}
		}
		return Count > 0;
	}

	static bool Resolve(const FKeyDecl& Key, FResolvedKey& Resolved, Lang::FDstDiagnosticSink& Sink)
	{
		const bool bActor = Key.Type == TEXT("Actor");
		const FString Type = bActor ? FString(TEXT("Object")) : Key.Type;
		const FKeyKind* Kind = Kinds().FindByPredicate([&](const FKeyKind& K) { return Type == K.Name; });
		if (!Kind)
		{
			return Sink.Error(TEXT("DST9420"), Key.Span, FString::Printf(TEXT("Unknown blackboard key type '%s'."), *Key.Type),
				TEXT("Use Bool, Int, Float, String, Name, Vector, Rotator, Object, Actor, Class, Enum or Struct."));
		}
		Resolved.KeyClass = Kind->Class;
		const bool bClass = Type == TEXT("Object") || Type == TEXT("Class");
		if (Key.TypePath.IsEmpty())
		{
			if (Type == TEXT("Enum") || Type == TEXT("Struct"))
			{
				return Sink.Error(TEXT("DST9421"), Key.Span, FString::Printf(TEXT("%s requires a quoted type path."), *Type));
			}
			if (bClass)
			{
				Resolved.Parameter = bActor ? AActor::StaticClass() : UObject::StaticClass();
			}
			return true;
		}
		if (bActor || (!bClass && Type != TEXT("Enum") && Type != TEXT("Struct")))
		{
			return Sink.Error(TEXT("DST9422"), Key.Span, FString::Printf(TEXT("%s does not take a type argument."), *Key.Type));
		}
		if (Key.TypePath.Len() < NAME_SIZE && Key.TypePath.Contains(TEXT(".")) && FPackageName::IsValidObjectPath(Key.TypePath))
		{
			Resolved.Parameter = LoadObject<UObject>(nullptr, *Key.TypePath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (const UEnum* Enum = Cast<UEnum>(Resolved.Parameter); Type == TEXT("Enum") && Enum && FitsByte(*Enum))
		{
			return true;
		}
		if (const UScriptStruct* Struct = Cast<UScriptStruct>(Resolved.Parameter);
			Type == TEXT("Struct") && Struct && Struct->GetStructureSize() <= MAX_uint16)
		{
			return true;
		}
		if (bClass && Cast<UClass>(Resolved.Parameter))
		{
			return true;
		}
		return Sink.Error(TEXT("DST9423"), Key.Span,
			FString::Printf(TEXT("'%s' is not a usable type for %s."), *Key.TypePath, *Key.Type),
			TEXT("Use a full class, byte-sized enum or struct path, for example Object(\"/Script/Engine.Pawn\")."));
	}

	static UBlackboardKeyType* MakeKey(UBlackboardData& Asset, const FResolvedKey& Spec)
	{
		UBlackboardKeyType* Key = NewObject<UBlackboardKeyType>(&Asset, Spec.KeyClass, NAME_None, RF_Transactional);
		if (auto* Object = Cast<UBlackboardKeyType_Object>(Key))
		{
			Object->BaseClass = CastChecked<UClass>(Spec.Parameter);
		}
		else if (auto* Class = Cast<UBlackboardKeyType_Class>(Key))
		{
			Class->BaseClass = CastChecked<UClass>(Spec.Parameter);
		}
		else if (auto* Enum = Cast<UBlackboardKeyType_Enum>(Key))
		{
			Enum->EnumType = CastChecked<UEnum>(Spec.Parameter);
		}
		else if (auto* Struct = Cast<UBlackboardKeyType_Struct>(Key))
		{
			Struct->DefaultValue.InitializeAs(CastChecked<UScriptStruct>(Spec.Parameter));
			// UE updates the key's instance flag and memory size in PostEditChangeProperty.
			Struct->PostEditChange();
		}
		return Key;
	}

	static bool CheckKeys(const FBoard& Board, const FString& ObjectPath, const UBlackboardData* Parent, Lang::FDstDiagnosticSink& Sink)
	{
		TSet<const UBlackboardData*> Visited;
		TSet<FName> Names;
		for (const UBlackboardData* It = Parent; It; It = It->Parent)
		{
			if (Visited.Contains(It) || It->GetPathName().Equals(ObjectPath, ESearchCase::IgnoreCase))
			{
				return Sink.Error(TEXT("DST9424"), Board.Span, TEXT("The blackboard parent chain contains a cycle."));
			}
			Visited.Add(It);
			for (const FBlackboardEntry& Entry : It->Keys)
			{
				if (Entry.EntryName.IsNone() || !Entry.KeyType || Names.Contains(Entry.EntryName))
				{
					return Sink.Error(TEXT("DST9425"), Board.Span, FString::Printf(TEXT("Invalid inherited key in '%s'."), *It->GetPathName()));
				}
				Names.Add(Entry.EntryName);
			}
		}
		for (const FKeyDecl& Key : Board.Keys)
		{
			if (Key.Name.Len() >= NAME_SIZE || Key.Category.Len() >= NAME_SIZE || FName(*Key.Name).IsNone())
			{
				return Sink.Error(TEXT("DST9426"), Key.Span, TEXT("The key name or category is too long, or the name is None."));
			}
			const FName Name(*Key.Name);
			if (Names.Contains(Name))
			{
				return Sink.Error(TEXT("DST9427"), Key.Span, FString::Printf(TEXT("Duplicate or inherited blackboard key '%s'."), *Key.Name));
			}
			if (Name == FBlackboard::KeySelf && GET_AI_CONFIG_VAR(bAddBlackboardSelfKey)
				&& (Parent || (Key.Type != TEXT("Actor") && !(Key.Type == TEXT("Object") && Key.TypePath == AActor::StaticClass()->GetPathName()))))
			{
				return Sink.Error(TEXT("DST9428"), Key.Span, TEXT("SelfActor is an Actor key on the root blackboard."));
			}
			Names.Add(Name);
		}
		if (!Parent && GET_AI_CONFIG_VAR(bAddBlackboardSelfKey))
		{
			Names.Add(FBlackboard::KeySelf);
		}
		if (Names.Num() >= static_cast<int32>(FBlackboard::InvalidKey))
		{
			return Sink.Error(TEXT("DST9429"), Board.Span, TEXT("Too many blackboard keys, including inherited keys."));
		}
		return true;
	}

	static bool Save(UBlackboardData& Asset, const Lang::FDstSpan& Span, Lang::FDstDiagnosticSink& Sink)
	{
		UPackage* Package = Asset.GetPackage();
		FString Filename;
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Args.SaveFlags = SAVE_NoError;
		Args.Error = GWarn;
		Args.bSlowTask = false;
		if (!FPackageName::TryConvertLongPackageNameToFilename(Package->GetName(), Filename, FPackageName::GetAssetPackageExtension())
			|| !UPackage::Save(Package, &Asset, *Filename, Args).IsSuccessful())
		{
			return Sink.Error(TEXT("DST9430"), Span, FString::Printf(TEXT("Cannot save blackboard '%s'."), *Package->GetName()));
		}
		return true;
	}
}

namespace UE::DreamStateTree::Compiler
{
	bool BuildDstBlackboard(const Lang::FDstSourceText& Source, const FString& ObjectPath,
		const FDstBuildOptions& Options, FDstFileResult& Result)
	{
		using namespace BlackboardPrivate;
		auto& Sink = Result.Diagnostics;
		FBoard Board;
		if (!Parse(Source, Board, Sink))
		{
			return false;
		}

		if (ObjectPath.Len() >= NAME_SIZE || !FPackageName::IsValidObjectPath(ObjectPath))
		{
			return Sink.Error(TEXT("DST9436"), Board.Span, TEXT("Invalid blackboard asset path."));
		}
		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		UBlackboardData* Parent = nullptr;
		if (!Board.Parent.IsEmpty())
		{
			const FString Path = DstOutputPath(Board.Parent.Contains(TEXT("/")) ? Board.Parent : FPaths::GetPath(PackageName) / Board.Parent);
			if (Path == ObjectPath)
			{
				return Sink.Error(TEXT("DST9431"), Board.Span, TEXT("A blackboard cannot be its own parent."));
			}
			if (!Options.bGenerate && Options.CheckBlackboards)
			{
				Parent = Options.CheckBlackboards->FindRef(Path.ToLower());
			}
			if (!Parent && Path.Len() < NAME_SIZE && FPackageName::IsValidObjectPath(Path))
			{
				Parent = LoadObject<UBlackboardData>(nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn);
			}
			if (!Parent)
			{
				return Sink.Error(TEXT("DST9432"), Board.Span, FString::Printf(TEXT("Cannot load parent blackboard '%s'."), *Path));
			}
		}
		if (!CheckKeys(Board, ObjectPath, Parent, Sink))
		{
			return false;
		}
		TArray<FResolvedKey> Specs;
		for (const FKeyDecl& Key : Board.Keys)
		{
			if (!Resolve(Key, Specs.AddDefaulted_GetRef(), Sink))
			{
				return false;
			}
		}
		if (!Options.bGenerate && !Options.CheckBlackboards)
		{
			return true;
		}

		UObject* Existing = Options.bGenerate ? FindObject<UObject>(nullptr, *ObjectPath) : nullptr;
		if (Options.bGenerate && !Existing && FPackageName::DoesPackageExist(PackageName))
		{
			LoadPackage(nullptr, *PackageName, LOAD_NoWarn | LOAD_Quiet);
			Existing = FindObject<UObject>(nullptr, *ObjectPath);
			if (!Existing)
			{
				return Sink.Error(TEXT("DST9433"), Board.Span, FString::Printf(TEXT("Cannot open existing asset '%s'."), *ObjectPath));
			}
		}
		if (Existing && Existing->GetClass() != UBlackboardData::StaticClass())
		{
			return Sink.Error(TEXT("DST9434"), Board.Span, FString::Printf(TEXT("'%s' already holds a %s."), *ObjectPath, *Existing->GetClass()->GetName()));
		}
		UBlackboardData* Asset = Cast<UBlackboardData>(Existing);
		if (!Options.bGenerate)
		{
			Asset = NewObject<UBlackboardData>(GetTransientPackage(), NAME_None, RF_Transient);
		}
		else if (!Asset)
		{
			UPackage* Package = CreatePackage(*PackageName);
			if (!Package)
			{
				return Sink.Error(TEXT("DST9435"), Board.Span, FString::Printf(TEXT("Cannot create '%s'."), *PackageName));
			}
			Asset = NewObject<UBlackboardData>(Package, FName(*FPackageName::GetShortName(PackageName)), RF_Public | RF_Standalone | RF_Transactional);
		}
		if (Options.bGenerate)
		{
			Asset->Modify();
		}
		Asset->Parent = Parent;
		Asset->Keys.Reset();
		for (int32 Index = 0; Index < Board.Keys.Num(); ++Index)
		{
			const FKeyDecl& Key = Board.Keys[Index];
			FBlackboardEntry& Entry = Asset->Keys.AddDefaulted_GetRef();
			Entry.EntryName = FName(*Key.Name);
			Entry.EntryCategory = FName(*Key.Category);
			Entry.EntryDescription = Key.Description;
			Entry.bInstanceSynced = Key.bSynced;
			Entry.KeyType = MakeKey(*Asset, Specs[Index]);
		}
		Asset->UpdateParentKeys();
		Asset->UpdateIfHasSynchronizedKeys();
		if (!Options.bGenerate)
		{
			Options.CheckBlackboards->Add(ObjectPath.ToLower(), Asset);
			return true;
		}
		Asset->PropagateKeyChangesToDerivedBlackboardAssets();
		Asset->PostEditChange();
		Asset->MarkPackageDirty();
		if (!Existing)
		{
			FAssetRegistryModule::AssetCreated(Asset);
		}
		Result.BlackboardAsset = Asset;
		return !Options.bSave || Save(*Asset, Board.Span, Sink);
	}
}

namespace UE::DreamStateTree::Compiler::BlackboardPrivate
{
	static bool DescribeType(const UBlackboardKeyType& Key, FKeyDecl& Decl, Lang::FDstDiagnosticSink& Sink)
	{
		const FKeyKind* Kind = Kinds().FindByPredicate([&](const FKeyKind& K) { return K.Class == Key.GetClass(); });
		if (!Kind)
		{
			return Sink.Error(TEXT("DST9440"), {}, FString::Printf(TEXT("Key '%s' has unsupported type '%s'."), *Decl.Name, *Key.GetClass()->GetPathName()));
		}
		Decl.Type = Kind->Name;

		// Only the type parameter may differ from the engine defaults. Reject custom initial values
		// rather than silently resetting them on the next build.
		FName Parameter;
		if (Decl.Type == TEXT("Object") || Decl.Type == TEXT("Class"))
		{
			Parameter = TEXT("BaseClass");
			const UClass* Base = Decl.Type == TEXT("Object")
				? CastChecked<UBlackboardKeyType_Object>(&Key)->BaseClass.Get()
				: CastChecked<UBlackboardKeyType_Class>(&Key)->BaseClass.Get();
			if (!Base)
			{
				return Sink.Error(TEXT("DST9441"), {}, FString::Printf(TEXT("Key '%s' is missing its base class."), *Decl.Name));
			}
			if (Decl.Type == TEXT("Object") && Base == AActor::StaticClass())
			{
				Decl.Type = TEXT("Actor");
			}
			else if (Base != UObject::StaticClass())
			{
				Decl.TypePath = Base->GetPathName();
			}
		}
		else if (const auto* Enum = Cast<UBlackboardKeyType_Enum>(&Key))
		{
			Parameter = TEXT("EnumType");
			if (!Enum->EnumType || !FitsByte(*Enum->EnumType))
			{
				return Sink.Error(TEXT("DST9442"), {}, FString::Printf(TEXT("Key '%s' needs an enum with byte-sized values."), *Decl.Name));
			}
			Decl.TypePath = Enum->EnumType->GetPathName();
		}
		else if (const auto* Struct = Cast<UBlackboardKeyType_Struct>(&Key))
		{
			Parameter = TEXT("DefaultValue");
			const UScriptStruct* Type = Struct->DefaultValue.GetScriptStruct();
			FInstancedStruct Initial;
			Initial.InitializeAs(Type);
			if (!Type || Type->GetStructureSize() > MAX_uint16 || Initial != Struct->DefaultValue)
			{
				return Sink.Error(TEXT("DST9443"), {}, FString::Printf(TEXT("Key '%s' needs a supported struct with its default value."), *Decl.Name));
			}
			Decl.TypePath = Type->GetPathName();
		}

		const UObject* Default = Kind->Class->GetDefaultObject();
		for (TFieldIterator<FProperty> It(Kind->Class); It; ++It)
		{
			if (It->GetFName() != Parameter && !It->HasAnyPropertyFlags(CPF_Transient) && !It->Identical_InContainer(&Key, Default))
			{
				return Sink.Error(TEXT("DST9444"), {}, FString::Printf(TEXT("Key '%s' has a non-default '%s' that the text cannot express."), *Decl.Name, *It->GetName()));
			}
		}
		return true;
	}
}

namespace UE::DreamStateTree::Compiler
{
	bool ExtractDstBlackboard(const UBlackboardData& Asset, FString& OutText, Lang::FDstDiagnosticSink& Sink)
	{
		using namespace BlackboardPrivate;
		if (Asset.GetClass() != UBlackboardData::StaticClass())
		{
			return Sink.Error(TEXT("DST9445"), {}, TEXT("Blackboard subclasses cannot be represented as native Blackboard documents."));
		}

		FBoard Board;
		Board.Name = Asset.GetPackage() == GetTransientPackage() ? Asset.GetName() : Asset.GetPackage()->GetName();
		Board.Name.RemoveFromStart(TEXT("/Game/"));
		if (Asset.Parent)
		{
			Board.Parent = Asset.Parent->GetPathName();
		}
		for (const FBlackboardEntry& Entry : Asset.Keys)
		{
			FKeyDecl& Key = Board.Keys.AddDefaulted_GetRef();
			Key.Name = Entry.EntryName.ToString();
			if (!Entry.KeyType || Key.Name.Contains(TEXT("`")) || Key.Name.Contains(TEXT("\n")) || Key.Name.Contains(TEXT("\r")))
			{
				return Sink.Error(TEXT("DST9446"), {}, FString::Printf(TEXT("Key '%s' has an unprintable name or no type."), *Key.Name));
			}
			Key.bSynced = Entry.bInstanceSynced;
			if (!Entry.EntryCategory.IsNone())
			{
				Key.Category = Entry.EntryCategory.ToString();
			}
			Key.Description = Entry.EntryDescription;
			if (!DescribeType(*Entry.KeyType, Key, Sink))
			{
				return false;
			}
		}
		if (!CheckKeys(Board, Asset.GetPathName(), Asset.Parent.Get(), Sink))
		{
			return false;
		}
		OutText = Print(Board);
		return true;
	}
}
