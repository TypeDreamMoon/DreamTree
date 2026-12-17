// Copyright DreamMoon. All Rights Reserved.
//
// Content Browser actions for StateTrees, behavior trees and blackboards, and the shared Tools menu.

#include "DreamStateTreeEditorMenus.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "ContentBrowserMenuContexts.h"
#include "DreamStateTreeEditorSettings.h"
#include "DreamStateTreeEditorSubsystem.h"
#include "DstDriver.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "Logging/MessageLog.h"
#include "Misc/FileHelper.h"
#include "Misc/MessageDialog.h"
#include "Misc/Paths.h"
#include "StateTree.h"
#include "ToolMenus.h"
#include "UObject/Package.h"

#define LOCTEXT_NAMESPACE "DreamStateTreeEditor"

namespace DreamStateTreeEditorMenus
{
	using namespace UE::DreamStateTree::Compiler;

	UDreamStateTreeEditorSubsystem* GetSubsystem()
	{
		return GEditor ? GEditor->GetEditorSubsystem<UDreamStateTreeEditorSubsystem>() : nullptr;
	}

	TArray<UStateTree*> LoadTrees(const TArray<FAssetData>& Assets)
	{
		TArray<UStateTree*> Trees;
		for (const FAssetData& Asset : Assets)
		{
			if (UStateTree* Tree = Cast<UStateTree>(Asset.GetAsset()))
			{
				Trees.Add(Tree);
			}
		}
		return Trees;
	}

	/**
	 * Trees not made from text, as text; an existing file is replaced only when the user says so. Each tree is then
	 * rebuilt from its new text, which is what links the two for write-back.
	 */
	void Decompile(const TArray<FAssetData>& Assets)
	{
		UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem();
		const TArray<UStateTree*> Trees = LoadTrees(Assets);
		if (!Subsystem || Trees.IsEmpty())
		{
			return;
		}
		TArray<FString> Existing;
		for (const UStateTree* Tree : Trees)
		{
			const FString Path = GetDefaultDstDecompilePath(*Tree);
			if (FPaths::FileExists(Path))
			{
				Existing.Add(Path);
			}
		}
		const bool bOverwrite = Existing.IsEmpty() || FMessageDialog::Open(EAppMsgType::YesNo,
			FText::Format(LOCTEXT("ReplaceSources", "These files exist already:\n\n{0}\n\nReplace them?"), FText::FromString(FString::Join(Existing, TEXT("\n"))))) == EAppReturnType::Yes;
		FString First;
		for (UStateTree* Tree : Trees)
		{
			const FString Path = Subsystem->Decompile(*Tree, bOverwrite, true);
			if (First.IsEmpty())
			{
				First = Path;
			}
		}
		if (!First.IsEmpty())
		{
			Subsystem->OpenSource(First);
		}
	}

	/** Runs Action on the source of every selected asset that has one. */
	void ForEachSource(const TArray<FAssetData>& Assets, TFunctionRef<void(UDreamStateTreeEditorSubsystem&, const FDstSourceEntry&)> Action)
	{
		if (UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem())
		{
			for (const FAssetData& Asset : Assets)
			{
				if (const FDstSourceEntry* Entry = Subsystem->GetIndex().FindByAsset(Asset.GetObjectPathString()))
				{
					// A copy: the actions below rescan the index.
					const FDstSourceEntry Copy = *Entry;
					Action(*Subsystem, Copy);
				}
			}
		}
	}

	void AddAssetSection(UToolMenu* Menu)
	{
		const UContentBrowserAssetContextMenuContext* Context = Menu->FindContext<UContentBrowserAssetContextMenuContext>();
		const UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem();
		if (!Context || !Subsystem)
		{
			return;
		}
		TArray<FAssetData> WithSource;
		TArray<FAssetData> WithoutSource;
		for (const FAssetData& Asset : Context->SelectedAssets)
		{
			(Subsystem->GetIndex().FindByAsset(Asset.GetObjectPathString()) ? WithSource : WithoutSource).Add(Asset);
		}
		if (WithSource.IsEmpty() && WithoutSource.IsEmpty())
		{
			return;
		}

		FToolMenuSection& Section = Menu->AddSection(TEXT("DreamStateTree"), LOCTEXT("MenuSection", "Dream State Tree"));
		if (!WithSource.IsEmpty())
		{
			Section.AddMenuEntry(TEXT("DreamStateTree_OpenSource"), LOCTEXT("OpenSource", "Open DreamStateTree Source"),
				LOCTEXT("OpenSourceTip", "Open the text the StateTree is made from."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([WithSource]()
				{
					ForEachSource(WithSource, [](UDreamStateTreeEditorSubsystem& Current, const FDstSourceEntry& Entry)
					{
						Current.OpenSource(Entry.FilePath);
					});
				})));
			Section.AddMenuEntry(TEXT("DreamStateTree_Rebuild"), LOCTEXT("Rebuild", "Rebuild from Text"),
				LOCTEXT("RebuildTip", "Compile the text into the StateTree again; changes in the asset that are not in the text are dropped."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([WithSource]()
				{
					ForEachSource(WithSource, [](UDreamStateTreeEditorSubsystem& Current, const FDstSourceEntry& Entry)
					{
						Current.Rebuild(Entry.FilePath);
					});
				})));
			Section.AddMenuEntry(TEXT("DreamStateTree_WriteBack"), LOCTEXT("WriteBack", "Write Back to Text"),
				LOCTEXT("WriteBackTip", "Write what changed in the StateTree into its text now."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([WithSource]()
				{
					if (UDreamStateTreeEditorSubsystem* Current = GetSubsystem())
					{
						for (UStateTree* Tree : LoadTrees(WithSource))
						{
							Current->WriteBack(*Tree);
						}
					}
				})));
		}
		if (!WithoutSource.IsEmpty())
		{
			Section.AddMenuEntry(TEXT("DreamStateTree_Decompile"), LOCTEXT("Decompile", "Write as DreamStateTree Text"),
				LOCTEXT("DecompileTip", "Write the StateTree as a DreamStateTree source under the project's DTree folder, and rebuild it from that text so edits are written back to it."),
				FSlateIcon(), FUIAction(FExecuteAction::CreateLambda([WithoutSource]() { Decompile(WithoutSource); })));
		}
	}

	/** Native AI assets have an explicit export operation. They do not use StateTree write-back. */
	void ExportAIAsset(UDreamStateTreeEditorSubsystem& Subsystem, UObject& Asset)
	{
		const FDstSourceEntry* Source = Subsystem.GetIndex().FindByAsset(Asset.GetPathName());
		const FString Path = Source ? Source->FilePath : GetDefaultDstDecompilePath(Asset);
		UE::DreamStateTree::Lang::FDstDiagnosticSink Sink(Asset.GetPathName());
		FString Text;
		const UBehaviorTree* Tree = Cast<UBehaviorTree>(&Asset);
		const UBlackboardData* Board = Cast<UBlackboardData>(&Asset);
		const bool bExported = Tree ? DecompileDstBehaviorTree(*Tree, Text, Sink) : Board && DecompileDstBlackboard(*Board, Text, Sink);
		if (!bExported || Sink.HasErrors() || Text.IsEmpty())
		{
			FMessageDialog::Open(EAppMsgType::Ok, FText::Format(LOCTEXT("AIExportFailed", "DreamTree could not export {0}.\n\n{1}"),
				FText::FromString(Asset.GetPathName()), FText::FromString(FormatDstDiagnostics(Sink))));
			return;
		}

		FString Existing;
		const bool bExists = FPaths::FileExists(Path);
		if (bExists)
		{
			if (!FFileHelper::LoadFileToString(Existing, *Path))
			{
				FMessageDialog::Open(EAppMsgType::Ok, FText::Format(LOCTEXT("AISourceUnreadable", "Cannot read {0}. The file was left untouched."), FText::FromString(Path)));
				return;
			}
			if (Existing.Contains(TEXT("\r\n")))
			{
				Text.ReplaceInline(TEXT("\n"), TEXT("\r\n"));
			}
			if (Existing.Equals(Text, ESearchCase::CaseSensitive))
			{
				Subsystem.OpenSource(Path);
				return;
			}
		}
		if (bExists || Sink.Num() > 0)
		{
			const FText Prompt = bExists
				? LOCTEXT("AIReplace", "Replace {0} with the native DreamTree export? Source comments and portable syntax may be lost.\n\n{1}")
				: LOCTEXT("AIExportWarnings", "Write {0} despite these export warnings?\n\n{1}");
			if (FMessageDialog::Open(EAppMsgType::YesNo, EAppReturnType::No,
				FText::Format(Prompt, FText::FromString(Path), FText::FromString(FormatDstDiagnostics(Sink)))) != EAppReturnType::Yes)
			{
				return;
			}
		}
		// The source may have been saved externally while the confirmation dialog was up.
		FString Current;
		if (bExists ? (!FFileHelper::LoadFileToString(Current, *Path) || !Existing.Equals(Current, ESearchCase::CaseSensitive)) : FPaths::FileExists(Path))
		{
			FMessageDialog::Open(EAppMsgType::Ok, FText::Format(LOCTEXT("AISourceChanged", "{0} changed during export. Review the file before trying again."), FText::FromString(Path)));
			return;
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		// Save through the subsystem so the watcher ignores our own export.
		if (Subsystem.SaveSource(Path, Text))
		{
			Subsystem.RefreshSources();
			Subsystem.OpenSource(Path);
		}
	}

	void RebuildAIAsset(UDreamStateTreeEditorSubsystem& Subsystem, UObject& Asset)
	{
		if (Asset.GetPackage()->IsDirty() && FMessageDialog::Open(EAppMsgType::YesNo, EAppReturnType::No,
			FText::Format(LOCTEXT("AIRebuildDirty", "Discard unsaved changes to {0} and rebuild it from text?"),
				FText::FromString(Asset.GetPathName()))) != EAppReturnType::Yes)
		{
			return;
		}
		const FDstSourceEntry* Source = Subsystem.GetIndex().FindByAsset(Asset.GetPathName());
		if (!Source)
		{
			FMessageDialog::Open(EAppMsgType::Ok, FText::Format(LOCTEXT("AIMissingSource", "No DreamTree source was found for {0}."), FText::FromString(Asset.GetPathName())));
			return;
		}
		FDstBuildOptions Options;
		Options.Roots = Subsystem.GetIndex().GetRoots();
		Options.bSave = GetDefault<UDreamStateTreeEditorSettings>()->bSaveRebuiltAssets;
		Options.OverrideAssetPath = Asset.GetPathName();
		const FString Path = Source->FilePath;
		const FDstFileResult Result = BuildDstFile(Path, Options);
		if (!Result.Succeeded() || !Result.GetAsset())
		{
			FMessageDialog::Open(EAppMsgType::Ok, FText::Format(LOCTEXT("AIRebuildFailed", "DreamTree could not rebuild {0}.\n\n{1}"),
				FText::FromString(Path), FText::FromString(FormatDstDiagnostics(Result.Diagnostics))));
			return;
		}
		FMessageLog Log(TEXT("DreamStateTree"));
		if (Result.Diagnostics.Num() > 0)
		{
			Log.Warning(FText::FromString(FormatDstDiagnostics(Result.Diagnostics)));
		}
		Log.Notify(FText::Format(LOCTEXT("AIRebuilt", "Rebuilt {0} from DreamTree text"), FText::FromString(Result.GetAsset()->GetName())), EMessageSeverity::Info, true);
	}

	void ForEachAIAsset(const TArray<FAssetData>& Assets, TFunctionRef<void(UDreamStateTreeEditorSubsystem&, UObject&)> Action)
	{
		if (UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem())
		{
			Subsystem->RefreshSources();
			for (const FAssetData& Data : Assets)
			{
				if (UObject* Asset = Data.GetAsset())
				{
					Action(*Subsystem, *Asset);
				}
				else
				{
					FMessageDialog::Open(EAppMsgType::Ok, FText::Format(LOCTEXT("AILoadFailed", "Cannot load {0}."), FText::FromString(Data.GetObjectPathString())));
				}
			}
		}
	}

	void AddAIAssetSection(UToolMenu* Menu)
	{
		const UContentBrowserAssetContextMenuContext* Context = Menu->FindContext<UContentBrowserAssetContextMenuContext>();
		const UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem();
		if (!Context || !Subsystem)
		{
			return;
		}
		TArray<FAssetData> Assets;
		TArray<FAssetData> WithSource;
		for (const FAssetData& Asset : Context->SelectedAssets)
		{
			if (Asset.IsInstanceOf<UBehaviorTree>() || Asset.IsInstanceOf<UBlackboardData>())
			{
				Assets.Add(Asset);
				if (Subsystem->GetIndex().FindByAsset(Asset.GetObjectPathString()))
				{
					WithSource.Add(Asset);
				}
			}
		}
		if (Assets.IsEmpty())
		{
			return;
		}
		FToolMenuSection& Section = Menu->AddSection(TEXT("DreamTreeAI"), LOCTEXT("AIMenuSection", "DreamTree"));
		if (!WithSource.IsEmpty())
		{
			Section.AddMenuEntry(TEXT("DreamTree_OpenSource"), LOCTEXT("AIOpen", "Open DreamTree Source"),
				LOCTEXT("AIOpenTip", "Open the source file for each selected asset that has one."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([WithSource]()
				{
					ForEachSource(WithSource, [](UDreamStateTreeEditorSubsystem& Current, const FDstSourceEntry& Entry)
					{
						Current.OpenSource(Entry.FilePath);
					});
				})));
			Section.AddMenuEntry(TEXT("DreamTree_Rebuild"), LOCTEXT("AIRebuild", "Rebuild from Text"),
				LOCTEXT("AIRebuildTip", "Replace the selected assets with the contents of their DreamTree sources."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([WithSource]() { ForEachAIAsset(WithSource, RebuildAIAsset); })));
		}
		Section.AddMenuEntry(TEXT("DreamTree_Export"), LOCTEXT("AIExport", "Export DreamTree Text"),
			LOCTEXT("AIExportTip", "Write a native BehaviorTree or Blackboard document. Confirm before replacing an existing source."), FSlateIcon(),
			FUIAction(FExecuteAction::CreateLambda([Assets]() { ForEachAIAsset(Assets, ExportAIAsset); })));
	}

	void RegisterMenus()
	{
		if (UToolMenu* AssetMenu = UE::ContentBrowser::ExtendToolMenu_AssetContextMenu(UStateTree::StaticClass()))
		{
			AssetMenu->AddDynamicSection(TEXT("DreamStateTree"), FNewToolMenuDelegate::CreateStatic(&AddAssetSection));
		}

		for (UClass* AssetClass : {UBehaviorTree::StaticClass(), UBlackboardData::StaticClass()})
		{
			if (UToolMenu* AssetMenu = UE::ContentBrowser::ExtendToolMenu_AssetContextMenu(AssetClass))
			{
				AssetMenu->AddDynamicSection(TEXT("DreamTreeAI"), FNewToolMenuDelegate::CreateStatic(&AddAIAssetSection));
			}
		}

		if (UToolMenu* Tools = UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools")))
		{
			FToolMenuSection& Section = Tools->FindOrAddSection(TEXT("DreamStateTree"), LOCTEXT("ToolsSection", "DreamTree"));
			Section.AddMenuEntry(TEXT("DreamStateTree_RebuildAll"), LOCTEXT("RebuildAll", "Rebuild All DreamTree Sources"),
				LOCTEXT("RebuildAllTip", "Compile every .dtr under the DTree folders into its asset."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([]()
				{
					if (UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem())
					{
						Subsystem->RebuildAll();
					}
				})));
			Section.AddMenuEntry(TEXT("DreamStateTree_Rescan"), LOCTEXT("Rescan", "Rescan DreamTree Sources"),
				LOCTEXT("RescanTip", "Find the sources under the DTree folders again."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([]()
				{
					if (UDreamStateTreeEditorSubsystem* Subsystem = GetSubsystem())
					{
						Subsystem->RefreshSources();
					}
				})));
			Section.AddMenuEntry(TEXT("DreamStateTree_Log"), LOCTEXT("ShowLog", "DreamTree Log"),
				LOCTEXT("ShowLogTip", "What rebuilds and write-backs reported."), FSlateIcon(),
				FUIAction(FExecuteAction::CreateLambda([]() { FMessageLog(TEXT("DreamStateTree")).Open(EMessageSeverity::Info, true); })));
		}
	}
}

#undef LOCTEXT_NAMESPACE
