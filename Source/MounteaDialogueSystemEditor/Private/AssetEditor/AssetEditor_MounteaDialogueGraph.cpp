// Copyright (C) 2026 Dominik (Pavlicek) Morse. All rights reserved.
//
// Developed for the Mountea Framework as a free tool. This solution is provided
// for use and sharing without charge. Redistribution is allowed under the following conditions:
//
// - You may use this solution in commercial products, provided the product is not 
//   this solution itself (or unless significant modifications have been made to the solution).
// - You may not resell or redistribute the original, unmodified solution.
//
// For more information, visit: https://mountea.tools

#include "AssetEditor_MounteaDialogueGraph.h"

#include "Layout/MounteaDialogueLayoutController.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#include "DesktopPlatformModule.h"
#include "GraphEditorActions.h"
#include "Framework/Commands/GenericCommands.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "HAL/PlatformApplicationMisc.h"
#include "EdGraphUtilities.h"

#include "Graph/MounteaDialogueGraph.h"
#include "Helpers/MounteaMonologueStatics.h"
#include "Nodes/MounteaDialogueGraphNode.h"
#include "EditorCommands/FMounteaDialogueGraphEditorCommands.h"
#include "AssetEditor/FAssetEditorToolbarMounteaDialogueGraph.h"
#include "Ed/EdGraph_MounteaDialogueGraph.h"
#include "Ed/EdNode_MounteaDialogueGraphEdge.h"
#include "Ed/EdNode_MounteaDialogueGraphNode.h"
#include "Edges/MounteaDialogueGraphEdge.h"
#include "Ed/SEdNode_MounteaDialogueGraphNode.h"
#include "EditorStyle/FMounteaDialogueGraphEditorStyle.h"
#include "Framework/Notifications/NotificationManager.h"
#include "GraphScheme/AssetGraphScheme_MounteaDialogueGraph.h"
#include "Helpers/MounteaDialogueGraphEditorHelpers.h"
#include "Helpers/MounteaDialogueNodeSpacingUtils.h"
#include "Layout/AssetEditorTabs.h"
#include "Helpers/MounteaDialogueGraphHelpers.h"
#include "Helpers/MounteaDialogueSystemEditorBFC.h"
#include "Helpers/MounteaDialogueSystemImportExportHelpers.h"
#include "Misc/DataValidation.h"
#include "Nodes/MounteaDialogueGraphNode_StartNode.h"
#include "Popups/MDSPopup_GraphValidation.h"
#include "Search/MounteaDialogueSearchUtils.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Settings/MounteaDialogueConfiguration.h"
#include "Settings/MounteaDialogueGraphEditorSettings.h"
#include "Settings/MounteaDialogueSystemSettings.h"
#include "Styling/AppStyle.h"
#include "UObject/ObjectSaveContext.h"
#include "Widgets/Notifications/SNotificationList.h"

#define LOCTEXT_NAMESPACE "AssetEditorMounteaDialogueGraph"

#pragma region ConstantNames

const FName MounteaDocumentationPageTabName = FName(TEXT("MounteaDialogueGraphEditorApp"));
const FName FAssetEditorTabs_MounteaDialogueGraph::MounteaDialogueGraphPropertyID(TEXT("MounteaDialogueGraphProperty"));
const FName FAssetEditorTabs_MounteaDialogueGraph::ViewportID(TEXT("Viewport"));
const FName FAssetEditorTabs_MounteaDialogueGraph::SearchToolbarID(TEXT("Search"));

#pragma endregion

namespace
{
	const UMounteaDialogueConfiguration* ResolveDialogueConfiguration()
	{
		const UMounteaDialogueSystemSettings* dialogueSettings = GetDefault<UMounteaDialogueSystemSettings>();
		if (!IsValid(dialogueSettings))
		{
			return nullptr;
		}

		return dialogueSettings->GetDialogueConfiguration().LoadSynchronous();
	}

	TArray<const UClass*> BuildMonologueWhitelist(const UMounteaDialogueConfiguration* dialogueConfiguration)
	{
		TArray<const UClass*> whitelist;
		if (!IsValid(dialogueConfiguration))
		{
			return whitelist;
		}

		for (const TSoftClassPtr<UMounteaDialogueGraphNode>& whitelistedClassPtr : dialogueConfiguration->MonologueWhitelistedNodes)
		{
			const UClass* whitelistedClass = whitelistedClassPtr.LoadSynchronous();
			if (IsValid(whitelistedClass))
			{
				whitelist.AddUnique(whitelistedClass);
			}
		}

		return whitelist;
	}

	bool IsClassAllowedForMonologue(const UClass* candidateClass, const TArray<const UClass*>& whitelist)
	{
		if (!IsValid(candidateClass))
		{
			return false;
		}

		for (const UClass* whitelistedClass : whitelist)
		{
			if (IsValid(whitelistedClass) && candidateClass->IsChildOf(whitelistedClass))
			{
				return true;
			}
		}

		return false;
	}

	int32 CountOutgoingChildren(const UEdNode_MounteaDialogueGraphNode* sourceNode)
	{
		if (!sourceNode || !sourceNode->DialogueGraphNode || !sourceNode->DialogueGraphNode->bAllowOutputNodes)
		{
			return 0;
		}

		const UEdGraphPin* outputPin = sourceNode->GetOutputPin();
		if (!outputPin)
		{
			return 0;
		}

		TSet<const UEdNode_MounteaDialogueGraphNode*> uniqueChildren;
		for (UEdGraphPin* linkedPin : outputPin->LinkedTo)
		{
			UEdGraphNode* linkedOwner = linkedPin ? linkedPin->GetOwningNode() : nullptr;
			if (UEdNode_MounteaDialogueGraphEdge* edgeNode = Cast<UEdNode_MounteaDialogueGraphEdge>(linkedOwner))
			{
				if (UEdNode_MounteaDialogueGraphNode* endNode = edgeNode->GetEndNode())
				{
					uniqueChildren.Add(endNode);
				}
				continue;
			}

			if (const UEdNode_MounteaDialogueGraphNode* childNode = Cast<UEdNode_MounteaDialogueGraphNode>(linkedOwner))
			{
				uniqueChildren.Add(childNode);
			}
		}

		return uniqueChildren.Num();
	}

	bool ValidatePastedNodesForMonologue(
		const TSet<UEdGraphNode*>& pastedNodes,
		const TArray<const UClass*>& monologueWhitelist,
		FString& outFailureReason)
	{
		outFailureReason.Empty();

		for (UEdGraphNode* pastedNode : pastedNodes)
		{
			UEdNode_MounteaDialogueGraphNode* dialogueEdNode = Cast<UEdNode_MounteaDialogueGraphNode>(pastedNode);
			if (!dialogueEdNode || !dialogueEdNode->DialogueGraphNode)
			{
				continue;
			}

			UMounteaDialogueGraphNode* dialogueNode = dialogueEdNode->DialogueGraphNode;
			const UClass* nodeClass = dialogueNode->GetClass();
			const bool bIsStartNode = dialogueNode->IsA(UMounteaDialogueGraphNode_StartNode::StaticClass());
			if (!bIsStartNode && !IsClassAllowedForMonologue(nodeClass, monologueWhitelist))
			{
				outFailureReason = FString::Printf(
					TEXT("Paste rejected: node '%s' uses disallowed class '%s' for Monologue graphs."),
					*dialogueNode->GetNodeTitle().ToString(),
					nodeClass ? *nodeClass->GetName() : TEXT("None"));
				return false;
			}

			if (CountOutgoingChildren(dialogueEdNode) > 1)
			{
				outFailureReason = FString::Printf(
					TEXT("Paste rejected: node '%s' would exceed Monologue max child limit (1)."),
					*dialogueNode->GetNodeTitle().ToString());
				return false;
			}
		}

		return true;
	}

	void ShowMonologuePasteRejection(const FString& reason)
	{
		FNotificationInfo notification(FText::FromString(reason));
		notification.ExpireDuration = 5.0f;
		notification.bUseSuccessFailIcons = true;
		notification.Image = FAppStyle::GetBrush(TEXT("MessageLog.Error"));
		FSlateNotificationManager::Get().AddNotification(notification);
	}
}

void FAssetEditor_MounteaDialogueGraph::OnPackageSaved(const FString& String, UPackage* Package, FObjectPostSaveContext ObjectPostSaveContext)
{
	//RebuildMounteaDialogueGraph();
}

FAssetEditor_MounteaDialogueGraph::FAssetEditor_MounteaDialogueGraph()
{
	EditingGraph = nullptr;
	MounteaDialogueGraphEditorSettings = GetMutableDefault<UMounteaDialogueGraphEditorSettings>();
	OnPackageSavedDelegateHandle = UPackage::PackageSavedWithContextEvent.AddRaw(
		this, &FAssetEditor_MounteaDialogueGraph::OnPackageSaved);
}

FAssetEditor_MounteaDialogueGraph::~FAssetEditor_MounteaDialogueGraph()
{
	if (LayoutController.IsValid())
	{
		LayoutController->OnFinished.Unbind();
		LayoutController->Discard();
		LayoutController.Reset();
	}
	EditingGraph = nullptr;
	UPackage::PackageSavedWithContextEvent.Remove(OnPackageSavedDelegateHandle);
	FMounteaDialogueGraphEditorCommands::Unregister();
	ToolbarBuilder.Reset();
}

void FAssetEditor_MounteaDialogueGraph::InitMounteaDialogueGraphAssetEditor(
	const EToolkitMode::Type Mode, const TSharedPtr<IToolkitHost>& InitToolkitHost, UMounteaDialogueGraph* Graph)
{
	EditingGraph = Graph;
	CreateEdGraph();
	FMounteaDialogueGraphEditorCommands::Register();
	CreateCommandList();

	if (!ToolbarBuilder.IsValid())
		ToolbarBuilder = MakeShareable(new FAssetEditorToolbarMounteaDialogueGraph(SharedThis(this)));

	BindCommands();
	CreateInternalWidgets();

	if (UEdGraph_MounteaDialogueGraph* dialogueEdGraph = Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph ? EditingGraph->EdGraph : nullptr))
	{
		int32 migratedLinks = 0;
		int32 removedDuplicateEdges = 0;
		const bool bGraphNormalized = dialogueEdGraph->NormalizeEdgeNodes(true, migratedLinks, removedDuplicateEdges);

		if (migratedLinks > 0 || removedDuplicateEdges > 0)
			EditorLOG_INFO(TEXT("[InitMounteaDialogueGraphAssetEditor] Migrated %d direct link(s), removed %d duplicate edge node(s)."), migratedLinks, removedDuplicateEdges);

		if (bGraphNormalized && EditingGraph)
		{
			EditingGraph->Modify();
			EditingGraph->MarkPackageDirty();
		}
	}

	RebuildMounteaDialogueGraph();
	if (ViewportWidget.IsValid())
		ViewportWidget->NotifyGraphChanged();

	// Clear any dirty state accumulated during init — edge migration and structural rebuild
	// are transparent repairs, not user edits. If the user makes a real change the normal
	// dirty tracking will kick in from that point onward.
	if (EditingGraph)
		if (UPackage* pkg = EditingGraph->GetOutermost())
			pkg->SetDirtyFlag(false);

	TSharedPtr<FExtender> ToolbarExtender = MakeShareable(new FExtender);

	ToolbarBuilder->AddMounteaDialogueGraphToolbar(ToolbarExtender);

	// Layout
	const TSharedRef<FTabManager::FLayout> StandaloneDefaultLayout = FTabManager::NewLayout(
			"Standalone_MounteaDialogueGraphEditor_LayoutV0.3")
		->AddArea
		(
			FTabManager::NewPrimaryArea()->SetOrientation(Orient_Vertical)
			->Split
			(
				FTabManager::NewSplitter()
				->SetOrientation(Orient_Horizontal)->SetSizeCoefficient(0.9f)
				->Split
				(
					FTabManager::NewStack()
					->SetSizeCoefficient(3.f)
					->AddTab(FAssetEditorTabs_MounteaDialogueGraph::ViewportID,
							ETabState::OpenedTab)->SetHideTabWell(true)
				)
				->Split
				(
					FTabManager::NewSplitter()->SetOrientation(Orient_Vertical)
					->Split
					(
						FTabManager::NewSplitter()->SetOrientation(
							Orient_Vertical)
						->Split
						(
							FTabManager::NewStack()
							->SetSizeCoefficient(0.9f)
							->AddTab(
								FAssetEditorTabs_MounteaDialogueGraph::MounteaDialogueGraphPropertyID,
								ETabState::OpenedTab)->
							SetHideTabWell(true)
						)
						->Split
						(
							FTabManager::NewStack()
							->SetSizeCoefficient(0.3f)
							->AddTab(
								FAssetEditorTabs_MounteaDialogueGraph::SearchToolbarID,
								ETabState::OpenedTab)
						)
					)
				)
			)
		);

	const bool bCreateDefaultStandaloneMenu = true;
	const bool bCreateDefaultToolbar = true;
	FAssetEditorToolkit::InitAssetEditor
	(
		Mode,
		InitToolkitHost,
		MounteaDocumentationPageTabName,
		StandaloneDefaultLayout,
		bCreateDefaultStandaloneMenu,
		bCreateDefaultToolbar,
		EditingGraph,
		false
	);

	RegenerateMenusAndToolbars();
}

UMounteaDialogueGraphEditorSettings* FAssetEditor_MounteaDialogueGraph::GetSettings() const
{
	return MounteaDialogueGraphEditorSettings;
}

void FAssetEditor_MounteaDialogueGraph::RegisterTabSpawners(const TSharedRef<FTabManager>& InTabManager)
{
	WorkspaceMenuCategory = InTabManager->AddLocalWorkspaceMenuCategory(
		LOCTEXT("WorkspaceMenu_MounteaDialogueTreeEditor", "Mountea Dialogue Tree Editor"));
	auto WorkspaceMenuCategoryRef = WorkspaceMenuCategory.ToSharedRef();

	FAssetEditorToolkit::RegisterTabSpawners(InTabManager);

	InTabManager->RegisterTabSpawner(FAssetEditorTabs_MounteaDialogueGraph::ViewportID,
									FOnSpawnTab::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::SpawnTab_Viewport))
				.SetDisplayName(LOCTEXT("GraphCanvasTab", "Viewport"))
				.SetGroup(WorkspaceMenuCategoryRef)
				.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), "GraphEditor.EventGraph_16x"));

	InTabManager->RegisterTabSpawner(FAssetEditorTabs_MounteaDialogueGraph::MounteaDialogueGraphPropertyID,
									FOnSpawnTab::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::SpawnTab_Details))
				.SetDisplayName(LOCTEXT("DetailsTab", "Property"))
				.SetGroup(WorkspaceMenuCategoryRef)
				.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), "LevelEditor.Tabs.Details"));

	InTabManager->RegisterTabSpawner(FAssetEditorTabs_MounteaDialogueGraph::SearchToolbarID,
									FOnSpawnTab::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::SpawnTab_Search))
				.SetDisplayName(LOCTEXT("SearchTab", "Search"))
				.SetGroup(WorkspaceMenuCategoryRef)
				.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), "Kismet.Tabs.FindResults"));
}

void FAssetEditor_MounteaDialogueGraph::UnregisterTabSpawners(const TSharedRef<FTabManager>& InTabManager)
{
	FAssetEditorToolkit::UnregisterTabSpawners(InTabManager);

	InTabManager->UnregisterTabSpawner(FAssetEditorTabs_MounteaDialogueGraph::ViewportID);
	InTabManager->UnregisterTabSpawner(FAssetEditorTabs_MounteaDialogueGraph::MounteaDialogueGraphPropertyID);
	InTabManager->UnregisterTabSpawner(FAssetEditorTabs_MounteaDialogueGraph::SearchToolbarID);
}

bool FAssetEditor_MounteaDialogueGraph::CloseWindow()
{
	const bool bSatisfied = FAssetEditorToolkit::CloseWindow(EAssetEditorCloseReason::AssetEditorHostClosed);

	if (EditingGraph)
	{
		if (EditingGraph->EdGraph)
		{
			UEdGraph_MounteaDialogueGraph* EdGraph = Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph);
			if (EdGraph->GetDialogueEditorPtr().HasSameObject(this)) EdGraph->ResetDialogueEditorPtr();
		}
	}

	return bSatisfied;
}

FName FAssetEditor_MounteaDialogueGraph::GetToolkitFName() const
{
	return FName("FMounteaDialogueGraphEditor");
}

FText FAssetEditor_MounteaDialogueGraph::GetBaseToolkitName() const
{
	return LOCTEXT("MounteaDialogueGraphEditorAppLabel", "Mountea Dialogue Graph Editor");
}

FText FAssetEditor_MounteaDialogueGraph::GetToolkitName() const
{
	const bool bDirtyState = EditingGraph->GetOutermost()->IsDirty();

	FFormatNamedArguments Args;
	Args.Add(TEXT("MounteaDialogueGraphName"), FText::FromString(EditingGraph->GetName()));
	Args.Add(TEXT("DirtyState"), bDirtyState ? FText::FromString(TEXT("*")) : FText::GetEmpty());
	return FText::Format(
		LOCTEXT("MounteaDialogueGraphEditorToolkitName", "{MounteaDialogueGraphName}{DirtyState}"), Args);
}

FText FAssetEditor_MounteaDialogueGraph::GetToolkitToolTipText() const
{
	return FAssetEditorToolkit::GetToolTipTextForObject(EditingGraph);
}

FLinearColor FAssetEditor_MounteaDialogueGraph::GetWorldCentricTabColorScale() const
{
	return FLinearColor::Gray;
}

FString FAssetEditor_MounteaDialogueGraph::GetWorldCentricTabPrefix() const
{
	return TEXT("MounteaDialogueGraphEditor");
}

FString FAssetEditor_MounteaDialogueGraph::GetDocumentationLink() const
{
	return TEXT("https://mountea.tools/docs/dialoguesystem/gettingstarted/createdialogueasset/");
}

void FAssetEditor_MounteaDialogueGraph::SaveAsset_Execute()
{
	if (EditingGraph != nullptr)
		RebuildMounteaDialogueGraph();

	FAssetEditorToolkit::SaveAsset_Execute();
}

void FAssetEditor_MounteaDialogueGraph::UpdateToolbar()
{
	// TODO
}

void FAssetEditor_MounteaDialogueGraph::RegisterToolbarTab(const TSharedRef<FTabManager>& InTabManager)
{
	FAssetEditorToolkit::RegisterTabSpawners(InTabManager);
}

void FAssetEditor_MounteaDialogueGraph::AddReferencedObjects(FReferenceCollector& Collector)
{
	TObjectPtr<UMounteaDialogueGraph> graphObject = EditingGraph;
	Collector.AddReferencedObject(graphObject);

	if (graphObject)
	{
		TObjectPtr<UEdGraph> graphEditorObject = graphObject->EdGraph;
		Collector.AddReferencedObject(graphEditorObject);
	}
}

FString FAssetEditor_MounteaDialogueGraph::GetReferencerName() const
{
	return TEXT("FAssetEditor_MounteaDialogueGraph");
}

void FAssetEditor_MounteaDialogueGraph::SetDialogueBeingEdited(UMounteaDialogueGraph* NewDialogue)
{
	if (NewDialogue == nullptr) 
		return;
	if (NewDialogue == EditingGraph) 
		return;

	UMounteaDialogueGraph* Previous = EditingGraph;
	EditingGraph = NewDialogue;

	RemoveEditingObject(Previous);
	AddEditingObject(NewDialogue);
}

void FAssetEditor_MounteaDialogueGraph::CreateInternalWidgets()
{
	ViewportWidget = CreateViewportWidget();

	FDetailsViewArgs Args; //( false, false, true, FDetailsViewArgs::HideNameArea, false );
	Args.bUpdatesFromSelection = false;
	Args.bLockable = false;
	Args.bAllowSearch = true;
	Args.NameAreaSettings = FDetailsViewArgs::HideNameArea;
	Args.bHideSelectionTip = false;
	Args.bShowObjectLabel = false;

	FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	PropertyWidget = PropertyModule.CreateDetailView(Args);
	PropertyWidget->SetObject(EditingGraph);

	PropertyWidget->OnFinishedChangingProperties().AddSP(
		this, &FAssetEditor_MounteaDialogueGraph::OnFinishedChangingProperties);

	FindResultsView = SNew(SMounteaDialogueSearch, SharedThis(this));
}

TSharedRef<SGraphEditor> FAssetEditor_MounteaDialogueGraph::CreateViewportWidget()
{
	FGraphAppearanceInfo AppearanceInfo;
	AppearanceInfo.CornerText = LOCTEXT("AppearanceCornerText_MounteaDialogueGraph", "Mountea Dialogue Tree");
	AppearanceInfo.CornerImage = FMounteaDialogueGraphEditorStyle::GetBrush(TEXT("MDSStyleSet.Graph.CornerImage"));
	AppearanceInfo.InstructionText = LOCTEXT("InstructionText_MounteaDialogueGraph",
											"Place Dialogue Nodes by right clicking and selecting them from Menu.");

	CreateCommandList();

	SGraphEditor::FGraphEditorEvents InEvents;
	InEvents.OnSelectionChanged = SGraphEditor::FOnSelectionChanged::CreateSP(
		this, &FAssetEditor_MounteaDialogueGraph::OnSelectedNodesChanged);
	InEvents.OnNodeDoubleClicked = FSingleNodeEvent::CreateSP(
		this, &FAssetEditor_MounteaDialogueGraph::OnNodeDoubleClicked);

	return SNew(SGraphEditor)
		.AdditionalCommands(GraphEditorCommands)
		.IsEditable(TAttribute<bool>::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed))
		.Appearance(AppearanceInfo)
		.GraphToEdit(EditingGraph->EdGraph)
		.GraphEvents(InEvents)
		.AutoExpandActionMenu(true)
		.ShowGraphStateOverlay(false);
}

void FAssetEditor_MounteaDialogueGraph::BindCommands()
{
	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().AutoArrange,
		FExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::AutoArrange),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::CanAutoArrange)
	);

	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().RecenterGraph,
		FExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::RecenterGraph),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::CanRecenterGraph)
	);

	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().FitGraphToView,
		FExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::FitGraphToView),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::CanFitGraphToView)
	);

	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().ValidateGraph,
		FExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::ValidateGraph),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::CanValidateGraph)
	);

	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().FindInDialogue,
		FExecuteAction::CreateLambda([this] { SummonSearchUI(); }),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed)
	);

	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().ExportGraph,
		FExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::ExportGraph),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed)
	);
}

void FAssetEditor_MounteaDialogueGraph::CreateEdGraph()
{
	const bool bNeedsRebuild = EditingGraph->EdGraph == nullptr
		|| EditingGraph->EdGraph->Nodes.IsEmpty();

	if (bNeedsRebuild)
	{
		EditingGraph->EdGraph = CastChecked<UEdGraph_MounteaDialogueGraph>(
			FBlueprintEditorUtils::CreateNewGraph(EditingGraph, NAME_None, UEdGraph_MounteaDialogueGraph::StaticClass(),
												UAssetGraphScheme_MounteaDialogueGraph::StaticClass()));
		EditingGraph->EdGraph->bAllowDeletion = false;

		// Give the schema a chance to fill out any required nodes (like the results node)
		const UEdGraphSchema* Schema = EditingGraph->EdGraph->GetSchema();
		Schema->CreateDefaultNodesForGraph(*EditingGraph->EdGraph);

		UEdGraph_MounteaDialogueGraph* MounteaDialogueGraph = Cast<
			UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph);

		const auto NewNode = MounteaDialogueGraph->CreateIntermediateNode<UEdNode_MounteaDialogueGraphNode>();

		NewNode->SetMounteaDialogueGraphNode(EditingGraph->StartNode);
		NewNode->NodeGuid = EditingGraph->StartNode->GetNodeGUID();
		NewNode->PostPlacedNewNode();
		NewNode->AllocateDefaultPins();
		NewNode->AutowireNewNode(nullptr);

		NewNode->NodePosX = 0;
		NewNode->NodePosY = 0;

		NewNode->DialogueGraphNode->SetFlags(RF_Transactional);
		NewNode->SetFlags(RF_Transactional);

		// For Imported graph only!
		if (!EditingGraph->SourceFile.IsEmpty())
		{
			int32 lastNodeY = 0;

			TArray<UEdNode_MounteaDialogueGraphNode*> dummyNodes;
			dummyNodes.Add(NewNode);
			
			// Import stores each node's canvas position on the node itself; nodes without one are stacked.
			for (const auto& Node : EditingGraph->AllNodes)
			{
				if (Node && Node->IsA(UMounteaDialogueGraphNode_StartNode::StaticClass())) continue;

				const auto DummyNewNode = MounteaDialogueGraph->CreateIntermediateNode<
					UEdNode_MounteaDialogueGraphNode>();

				DummyNewNode->SetMounteaDialogueGraphNode(Node);
				DummyNewNode->NodeGuid = Node->GetNodeGUID();
				DummyNewNode->PostPlacedNewNode();
				DummyNewNode->AllocateDefaultPins();
				DummyNewNode->AutowireNewNode(nullptr);

				if (Node->NodePosition != FIntPoint::ZeroValue)
				{
					DummyNewNode->NodePosX = Node->NodePosition.X;
					DummyNewNode->NodePosY = Node->NodePosition.Y;
				}
				else
				{
					DummyNewNode->NodePosX = 0;
					DummyNewNode->NodePosY = lastNodeY + 150;
					lastNodeY = DummyNewNode->NodePosY;
				}

				DummyNewNode->DialogueGraphNode->SetFlags(RF_Transactional);
				DummyNewNode->SetFlags(RF_Transactional);

				dummyNodes.Add(DummyNewNode);
			}

			// Create connections
			for (int32 i = dummyNodes.Num() - 1; i >= 0; --i)
			{
				UEdNode_MounteaDialogueGraphNode* CurrentNode = dummyNodes[i];
				UMounteaDialogueGraphNode* DialogueNode = CurrentNode->DialogueGraphNode;
				
				UEdGraphPin* CurrentNodeInputPin = nullptr;
				for (UEdGraphPin* Pin : CurrentNode->Pins)
				{
					if (Pin->Direction == EGPD_Input)
					{
						CurrentNodeInputPin = Pin;
						break;
					}
				}

				if (!CurrentNodeInputPin)
				{
					EditorLOG_INFO(TEXT("Current node has no input pin: %s"), *CurrentNode->GetName());
					continue;
				}

				for (UMounteaDialogueGraphNode* ParentDialogueNode : DialogueNode->GetParentNodes())
				{
					UEdNode_MounteaDialogueGraphNode* ParentEdNode = nullptr;
					
					for (UEdNode_MounteaDialogueGraphNode* PotentialParent : dummyNodes)
					{
						if (PotentialParent->DialogueGraphNode == ParentDialogueNode)
						{
							ParentEdNode = PotentialParent;
							break;
						}
					}

					if (ParentEdNode)
					{
						UEdGraphPin* ParentOutputPin = nullptr;
						for (UEdGraphPin* Pin : ParentEdNode->Pins)
						{
							if (Pin->Direction == EGPD_Output)
							{
								ParentOutputPin = Pin;
								break;
							}
						}

						if (ParentOutputPin)
						{
							// Reuse the existing imported edge (with its conditions) so they survive
							// the RebuildMounteaDialogueGraph call that follows CreateEdGraph.
							// A direct pin link would cause NormalizeEdgeNodes to create a new blank
							// UMounteaDialogueGraphEdge, discarding any imported conditions.
							UMounteaDialogueGraphEdge* existingEdge = ParentDialogueNode->Edges.FindRef(DialogueNode);
							if (existingEdge)
							{
								UEdNode_MounteaDialogueGraphEdge* edgeNode = MounteaDialogueGraph->CreateEdgeNode(ParentEdNode, CurrentNode);
								if (edgeNode)
								{
									edgeNode->MounteaDialogueGraphEdge = existingEdge;
									edgeNode->CreateNewGuid();
									edgeNode->NodePosX = (ParentEdNode->NodePosX + CurrentNode->NodePosX) * 0.5f;
									edgeNode->NodePosY = (ParentEdNode->NodePosY + CurrentNode->NodePosY) * 0.5f;
									edgeNode->SetFlags(RF_Transactional);
									existingEdge->SetFlags(RF_Transactional);
									MounteaDialogueGraph->AddNode(edgeNode, true, false);
								}
							}
							else
								ParentOutputPin->MakeLinkTo(CurrentNodeInputPin);
						}
						else
						{
							EditorLOG_INFO(TEXT("Parent node has no output pin: %s"), *ParentEdNode->GetName());
						}
					}
					else
					{
						EditorLOG_INFO(TEXT("Could not find EdNode for parent dialogue node"));
					}
				}
			}
		}

		//MounteaDialogueGraph->RebuildMounteaDialogueGraph();
	}

	if (UEdGraph_MounteaDialogueGraph* EdMounteaGraph = Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph))
	{
		EdMounteaGraph->SetDialogueEditorPtr(SharedThis(this));
		//EdMounteaGraph->RebuildMounteaDialogueGraph();
	}

	FAssetEditorToolkit::SaveAsset_Execute();
}

void FAssetEditor_MounteaDialogueGraph::CreateCommandList()
{
	if (GraphEditorCommands.IsValid())
	{
		return;
	}

	GraphEditorCommands = MakeShareable(new FUICommandList);

	GraphEditorCommands->MapAction(FMounteaDialogueGraphEditorCommands::Get().AutoArrange,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::AutoArrange),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanAutoArrange));

	GraphEditorCommands->MapAction(FMounteaDialogueGraphEditorCommands::Get().RecenterGraph,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::RecenterGraph),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanRecenterGraph));

	GraphEditorCommands->MapAction(FMounteaDialogueGraphEditorCommands::Get().FitGraphToView,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::FitGraphToView),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanFitGraphToView));

	GraphEditorCommands->MapAction(FMounteaDialogueGraphEditorCommands::Get().ValidateGraph,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::ValidateGraph),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanValidateGraph));

	GraphEditorCommands->MapAction(FMounteaDialogueGraphEditorCommands::Get().ExportGraph,
								FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::ExportGraph),
								FCanExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed));

	GraphEditorCommands->MapAction(FGenericCommands::Get().SelectAll,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::SelectAllNodes),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanSelectAllNodes)
	);

	GraphEditorCommands->MapAction(FGenericCommands::Get().Delete,
									FExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::DeleteSelectedNodes),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanDeleteNodes)
	);

	GraphEditorCommands->MapAction(FGenericCommands::Get().Copy,
									FExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CopySelectedNodes),
									FCanExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::CanCopyNodes)
	);

	GraphEditorCommands->MapAction(FGenericCommands::Get().Cut,
									FExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CutSelectedNodes),
									FCanExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::CanCutNodes)
	);

	GraphEditorCommands->MapAction(FGenericCommands::Get().Paste,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::PasteNodes),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanPasteNodes)
	);

	GraphEditorCommands->MapAction(FGenericCommands::Get().Duplicate,
									FExecuteAction::CreateRaw(this, &FAssetEditor_MounteaDialogueGraph::DuplicateNodes),
									FCanExecuteAction::CreateRaw(
										this, &FAssetEditor_MounteaDialogueGraph::CanDuplicateNodes)
	);

	GraphEditorCommands->MapAction(FGenericCommands::Get().Rename,
									FExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::OnRenameNode),
									FCanExecuteAction::CreateSP(
										this, &FAssetEditor_MounteaDialogueGraph::CanRenameNodes)
	);

	ToolkitCommands->MapAction
	(
		FMounteaDialogueGraphEditorCommands::Get().FindInDialogue,
		FExecuteAction::CreateLambda([this] { SummonSearchUI(); }),
		FCanExecuteAction::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed)
	);
}

TSharedPtr<SGraphEditor> FAssetEditor_MounteaDialogueGraph::GetCurrGraphEditor() const
{
	return ViewportWidget;
}

FGraphPanelSelectionSet FAssetEditor_MounteaDialogueGraph::GetSelectedNodes() const
{
	FGraphPanelSelectionSet CurrentSelection;
	TSharedPtr<SGraphEditor> FocusedGraphEd = GetCurrGraphEditor();
	if (FocusedGraphEd.IsValid())
	{
		CurrentSelection = FocusedGraphEd->GetSelectedNodes();
	}

	return CurrentSelection;
}

void FAssetEditor_MounteaDialogueGraph::RebuildMounteaDialogueGraph()
{
	if (EditingGraph == nullptr)
	{
		return;
	}

	UEdGraph_MounteaDialogueGraph* EdGraph = Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph);
	check(EdGraph != nullptr);

	EdGraph->RebuildMounteaDialogueGraph();
}

void FAssetEditor_MounteaDialogueGraph::SummonSearchUI(FString NewSearch, bool bSelectFirstResult)
{
	TSharedPtr<SMounteaDialogueSearch> FindResultsToUse;
	FindResultsToUse = FindResultsView;
	FMounteaDialogueSearchHelpers::InvokeTab(TabManager, FAssetEditorTabs_MounteaDialogueGraph::SearchToolbarID);

	if (FindResultsToUse.IsValid())
	{
		FMounteaDialogueSearchFilter Filter;
		Filter.SearchString = NewSearch;
		FindResultsToUse->FocusForUse(Filter, bSelectFirstResult);
	}
}

void FAssetEditor_MounteaDialogueGraph::ExportGraph()
{
	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (!CurrentGraphEditor.IsValid())
	{
		// Error notification
		UMounteaDialogueSystemImportExportHelpers::ShowNotification(
		FText(LOCTEXT("ExportFailed_EditorInvalid", "Failed to export Dialogue Graph. Invalid Editor reference!")),
		5.f,
		TEXT("MDSStyleSet.Info.Error"));

		return;
	}

	if (!EditingGraph)
	{
		// Error notification
		UMounteaDialogueSystemImportExportHelpers::ShowNotification(
		FText(LOCTEXT("ExportFailed_InvalidGraph", "Failed to export Dialogue Graph. Invalid Graph reference!")),
		5.f,
		TEXT("MDSStyleSet.Info.Error"));

		return;
	}
	
	IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();

	const void* ParentWindowWindowHandle = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr);

	const FText Title = FText::Format(LOCTEXT("MounteaDialogueGraph_ExportGraphDialogTitle", "Export '{0}' as MNTEADLG..."), FText::FromString(*EditingGraph->GetName()));
	const FString CurrentFilename = EditingGraph->GetName();
	const FString FileTypes = TEXT("Mountea Dialogue Graph (*.mnteadlg)|*.mnteadlg");

	TArray<FString> OutFilenames;
	DesktopPlatform->SaveFileDialog(
		ParentWindowWindowHandle,
		Title.ToString(),
		(CurrentFilename.IsEmpty()) ? TEXT("") : FPaths::GetPath(CurrentFilename),
		(CurrentFilename.IsEmpty()) ? TEXT("") : FPaths::GetBaseFilename(CurrentFilename) + TEXT(".mnteadlg"),
		FileTypes,
		EFileDialogFlags::None,
		OutFilenames
		);

	if (OutFilenames.Num() > 0)
	{
		const FString& ChosenFilePath = OutFilenames[0];
		if (UMounteaDialogueSystemImportExportHelpers::ExportDialogueGraph(EditingGraph, ChosenFilePath))
		{
			// Success notification
			UMounteaDialogueSystemImportExportHelpers::ShowNotification(
			FText::Format(LOCTEXT("ExportSuccessful", "Successfully exported {0}"), FText::FromString(EditingGraph->GetName())),
			5.f,
			TEXT("MDSStyleSet.Icon.Success"),
			FSimpleDelegate::CreateLambda([Path = ChosenFilePath](){ FPlatformProcess::ExploreFolder(*Path); }),
			LOCTEXT("ExportSuccessful_hyperlink", "click here to open export file folder")
			);
		}
		else
		{
			// Error notification
			UMounteaDialogueSystemImportExportHelpers::ShowNotification(
			FText::Format(LOCTEXT("ExportFailed", "Failed to export {0}"), FText::FromString(EditingGraph->GetName())),
			5.f,
			TEXT("MDSStyleSet.Info.Error"));
		}
	}
}

void FAssetEditor_MounteaDialogueGraph::SelectAllNodes()
{
	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (CurrentGraphEditor.IsValid())
	{
		CurrentGraphEditor->SelectAllNodes();
	}
}

bool FAssetEditor_MounteaDialogueGraph::CanSelectAllNodes()
{
	if (IsLayoutBusy())
		return false;

	return true;
}

void FAssetEditor_MounteaDialogueGraph::DeleteSelectedNodes()
{
	TSharedPtr<SGraphEditor> currGraphEditor = GetCurrGraphEditor();
	if (!currGraphEditor.IsValid())
		return;	

	const FScopedTransaction Transaction(FGenericCommands::Get().Delete->GetDescription());

	currGraphEditor->GetCurrentGraph()->Modify();

	const FGraphPanelSelectionSet selectedNodes = currGraphEditor->GetSelectedNodes();
	currGraphEditor->ClearSelectionSet();

	// Collect edge nodes connected to nodes being deleted
	TSet<UEdNode_MounteaDialogueGraphEdge*> edgesToDelete;
	for (FGraphPanelSelectionSet::TConstIterator NodeIt(selectedNodes); NodeIt; ++NodeIt)
	{
		if (UEdNode_MounteaDialogueGraphNode* EditorNode = Cast<UEdNode_MounteaDialogueGraphNode>(*NodeIt))
		{
			for (UEdGraphPin* Pin : EditorNode->Pins)
			{
				for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
				{
					if (UEdNode_MounteaDialogueGraphEdge* EdgeNode = Cast<UEdNode_MounteaDialogueGraphEdge>(LinkedPin->GetOwningNode()))
						edgesToDelete.Add(EdgeNode);
				}
			}
		}
	}

	// Destroy edge nodes before breaking links to avoid double-destroy race in PinConnectionListChanged
	for (UEdNode_MounteaDialogueGraphEdge* EdgeNode : edgesToDelete)
	{
		if (!IsValid(EdgeNode))
			continue;
		EdgeNode->Modify();
		if (UEdGraph* ParentGraph = EdgeNode->GetGraph())
			ParentGraph->Modify();
		EdgeNode->DestroyNode();
	}

	for (FGraphPanelSelectionSet::TConstIterator NodeIt(selectedNodes); NodeIt; ++NodeIt)
	{
		UEdGraphNode* editorNodes = Cast<UEdGraphNode>(*NodeIt);
		if (editorNodes == nullptr || !editorNodes->CanUserDeleteNode())
			continue;;

		if (UEdNode_MounteaDialogueGraphNode* editorNode = Cast<UEdNode_MounteaDialogueGraphNode>(editorNodes))
		{
			editorNode->Modify(true);
			
			const UEdGraphSchema* graphSchema = editorNode->GetSchema();
			if (graphSchema != nullptr)
				graphSchema->BreakNodeLinks(*editorNode);

			editorNode->DestroyNode();
		}
		else
		{
			editorNodes->Modify();
			editorNodes->DestroyNode();
		}
	}

	// Update UI
	currGraphEditor->NotifyGraphChanged();

	if (UEdGraph* editorGraph = currGraphEditor->GetCurrentGraph())
	{
		if (UObject* graphOwner = editorGraph->GetOuter())
		{
			graphOwner->PostEditChange();
			graphOwner->MarkPackageDirty();
		}
	}
}

bool FAssetEditor_MounteaDialogueGraph::CanDeleteNodes()
{
	if (IsLayoutBusy())
		return false;

	// If any of the nodes can be deleted then we should allow deleting
	const FGraphPanelSelectionSet SelectedNodes = GetSelectedNodes();
	for (FGraphPanelSelectionSet::TConstIterator SelectedIter(SelectedNodes); SelectedIter; ++SelectedIter)
	{
		UEdGraphNode* Node = Cast<UEdGraphNode>(*SelectedIter);
		if (Node != nullptr && Node->CanUserDeleteNode())
		{
			return true;
		}
	}

	return false;
}

void FAssetEditor_MounteaDialogueGraph::DeleteSelectedDuplicatableNodes()
{
	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (!CurrentGraphEditor.IsValid())
	{
		return;
	}

	const FGraphPanelSelectionSet OldSelectedNodes = CurrentGraphEditor->GetSelectedNodes();
	CurrentGraphEditor->ClearSelectionSet();

	for (FGraphPanelSelectionSet::TConstIterator SelectedIter(OldSelectedNodes); SelectedIter; ++SelectedIter)
	{
		UEdGraphNode* Node = Cast<UEdGraphNode>(*SelectedIter);
		if (Node && Node->CanDuplicateNode())
		{
			CurrentGraphEditor->SetNodeSelection(Node, true);
		}
	}

	// Delete the duplicatable nodes
	DeleteSelectedNodes();

	CurrentGraphEditor->ClearSelectionSet();

	for (FGraphPanelSelectionSet::TConstIterator SelectedIter(OldSelectedNodes); SelectedIter; ++SelectedIter)
	{
		if (UEdGraphNode* Node = Cast<UEdGraphNode>(*SelectedIter))
		{
			CurrentGraphEditor->SetNodeSelection(Node, true);
		}
	}
}

void FAssetEditor_MounteaDialogueGraph::CutSelectedNodes()
{
	CopySelectedNodes();
	DeleteSelectedDuplicatableNodes();
}

bool FAssetEditor_MounteaDialogueGraph::CanCutNodes()
{
	if (IsLayoutBusy())
		return false;

	return CanCopyNodes() && CanDeleteNodes();
}

void FAssetEditor_MounteaDialogueGraph::CopySelectedNodes()
{
	// Export the selected nodes and place the text on the clipboard
	FGraphPanelSelectionSet SelectedNodes = GetSelectedNodes();

	FString ExportedText;

	for (FGraphPanelSelectionSet::TIterator SelectedIter(SelectedNodes); SelectedIter; ++SelectedIter)
	{
		UEdGraphNode* Node = Cast<UEdGraphNode>(*SelectedIter);
		if (Node == nullptr)
		{
			SelectedIter.RemoveCurrent();
			continue;
		}

		if (UEdNode_MounteaDialogueGraphEdge* EdNode_Edge = Cast<UEdNode_MounteaDialogueGraphEdge>(*SelectedIter))
		{
			UEdNode_MounteaDialogueGraphNode* StartNode = EdNode_Edge->GetStartNode();
			UEdNode_MounteaDialogueGraphNode* EndNode = EdNode_Edge->GetEndNode();

			if (!SelectedNodes.Contains(StartNode) || !SelectedNodes.Contains(EndNode))
			{
				SelectedIter.RemoveCurrent();
				continue;
			}
		}

		Node->PrepareForCopying();
	}

	FEdGraphUtilities::ExportNodesToText(SelectedNodes, ExportedText);
	FPlatformApplicationMisc::ClipboardCopy(*ExportedText);
}

bool FAssetEditor_MounteaDialogueGraph::CanCopyNodes()
{
	if (IsLayoutBusy())
		return false;

	// If any of the nodes can be duplicated then we should allow copying
	const FGraphPanelSelectionSet SelectedNodes = GetSelectedNodes();
	for (FGraphPanelSelectionSet::TConstIterator SelectedIter(SelectedNodes); SelectedIter; ++SelectedIter)
	{
		UEdGraphNode* Node = Cast<UEdGraphNode>(*SelectedIter);
		if (Node && Node->CanDuplicateNode() == false)
		{
			return false;
		}
	}

	return true;
}

void FAssetEditor_MounteaDialogueGraph::PasteNodes()
{
	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (CurrentGraphEditor.IsValid())
	{
		PasteNodesHere(FVector2f(CurrentGraphEditor->GetPasteLocation()));
	}
}

void FAssetEditor_MounteaDialogueGraph::PasteNodesHere(const FVector2f& Location)
{
	// Find the graph editor with focus
	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (!CurrentGraphEditor.IsValid())
	{
		return;
	}
	// Select the newly pasted stuff
	UEdGraph* EdGraph = CurrentGraphEditor->GetCurrentGraph();

	{
		const FScopedTransaction Transaction(FGenericCommands::Get().Paste->GetDescription());
		EdGraph->Modify();

		// Clear the selection set (newly pasted stuff will be selected)
		CurrentGraphEditor->ClearSelectionSet();

		// Grab the text to paste from the clipboard.
		FString TextToImport;
		FPlatformApplicationMisc::ClipboardPaste(TextToImport);

		// Import the nodes
		TSet<UEdGraphNode*> PastedNodes;
		FEdGraphUtilities::ImportNodesFromText(EdGraph, TextToImport, PastedNodes);

		if (PastedNodes.Num() == 0)
		{
			return;
		}

		if (IsValid(EditingGraph) && UMounteaMonologueStatics::IsGraphMonologue(EditingGraph))
		{
			const UMounteaDialogueConfiguration* dialogueConfiguration = ResolveDialogueConfiguration();
			const TArray<const UClass*> monologueWhitelist = BuildMonologueWhitelist(dialogueConfiguration);
			FString validationFailureReason;
			const bool bWhitelistUsable = monologueWhitelist.Num() > 0;
			const bool bPastedContentValid = bWhitelistUsable && ValidatePastedNodesForMonologue(PastedNodes, monologueWhitelist, validationFailureReason);
			if (!bPastedContentValid)
			{
				if (!bWhitelistUsable)
				{
					validationFailureReason = TEXT("Paste rejected: Monologue whitelist is empty or invalid in Dialogue Configuration.");
				}

				TArray<UEdGraphNode*> pastedNodesToDestroy;
				pastedNodesToDestroy.Reserve(PastedNodes.Num());
				for (UEdGraphNode* pastedNode : PastedNodes)
				{
					if (IsValid(pastedNode))
					{
						pastedNodesToDestroy.Add(pastedNode);
					}
				}

				for (UEdGraphNode* pastedNode : pastedNodesToDestroy)
				{
					pastedNode->DestroyNode();
				}

				CurrentGraphEditor->ClearSelectionSet();
				CurrentGraphEditor->NotifyGraphChanged();
				EditorLOG_WARNING(TEXT("[PasteNodesHere] %s"), *validationFailureReason);
				ShowMonologuePasteRejection(validationFailureReason);
				return;
			}
		}

		//Average position of nodes so we can move them while still maintaining relative distances to each other
		FVector2D AvgNodePosition(0.0f, 0.0f);

		for (TSet<UEdGraphNode*>::TIterator It(PastedNodes); It; ++It)
		{
			UEdGraphNode* Node = *It;
			AvgNodePosition.X += Node->NodePosX;
			AvgNodePosition.Y += Node->NodePosY;
		}

		float InvNumNodes = 1.0f / float(PastedNodes.Num());
		AvgNodePosition.X *= InvNumNodes;
		AvgNodePosition.Y *= InvNumNodes;

		// 0 is always Start Node!
		int32 SharedIndex = EditingGraph->GetAllNodes().Num();

		for (TSet<UEdGraphNode*>::TIterator It(PastedNodes); It; ++It)
		{
			UEdGraphNode* Node = *It;
			CurrentGraphEditor->SetNodeSelection(Node, true);

			Node->NodePosX = (Node->NodePosX - AvgNodePosition.X) + Location.X;
			Node->NodePosY = (Node->NodePosY - AvgNodePosition.Y) + Location.Y;

			Node->SnapToGrid(16);

			// Give new node a different Guid from the old one
			Node->CreateNewGuid();

			UEdNode_MounteaDialogueGraphNode* MounteaNode = Cast<UEdNode_MounteaDialogueGraphNode>(Node);
			if (!MounteaNode)
				continue;
			
			if (MounteaNode->DialogueGraphNode)
			{
				MounteaNode->DialogueGraphNode->OnPasted();
				MounteaNode->SetDialogueNodeIndex(SharedIndex);
			}

			SharedIndex++;
		}
	}

	// Update UI
	CurrentGraphEditor->NotifyGraphChanged();

	UObject* GraphOwner = EdGraph->GetOuter();
	if (GraphOwner)
	{
		GraphOwner->PostEditChange();
		GraphOwner->MarkPackageDirty();
	}
}

bool FAssetEditor_MounteaDialogueGraph::CanPasteNodes()
{
	if (IsLayoutBusy())
		return false;

	const FGraphPanelSelectionSet SelectedNodes = GetSelectedNodes();
	for (FGraphPanelSelectionSet::TConstIterator SelectedIter(SelectedNodes); SelectedIter; ++SelectedIter)
	{
		const UEdNode_MounteaDialogueGraphNode* Node = Cast<UEdNode_MounteaDialogueGraphNode>(*SelectedIter);
		if (Node && Node->CanUserPasteNodes() == false)
		{
			return false;
		}
	}

	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (!CurrentGraphEditor.IsValid())
	{
		return false;
	}

	FString ClipboardContent;
	FPlatformApplicationMisc::ClipboardPaste(ClipboardContent);

	return FEdGraphUtilities::CanImportNodesFromText(CurrentGraphEditor->GetCurrentGraph(), ClipboardContent);
}

void FAssetEditor_MounteaDialogueGraph::DuplicateNodes()
{
	CopySelectedNodes();
	PasteNodes();
}

bool FAssetEditor_MounteaDialogueGraph::CanDuplicateNodes()
{
	if (IsLayoutBusy())
		return false;

	return CanCopyNodes();
}

void FAssetEditor_MounteaDialogueGraph::AutoArrange()
{
	if (IsLayoutBusy())
		return;

	UEdGraph_MounteaDialogueGraph* EdGraph = EditingGraph ? Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph) : nullptr;
	if (!EdGraph)
	{
		EditorLOG_ERROR(TEXT("[AutoArrange] There is no editor graph to arrange."));
		return;
	}

	if (!LayoutController.IsValid())
	{
		LayoutController = MakeShared<FMounteaDialogueLayoutController>();
		LayoutController->OnFinished.BindSP(this, &FAssetEditor_MounteaDialogueGraph::OnLayoutFinished);
	}

	FText error;
	const bool bStarted = LayoutController->Start(EdGraph, LOCTEXT("MounteaDialogueGraphEditorAutoArrange", "Mountea Dialogue Graph Editor: Auto Arrange all Nodes"), error);
	if (!bStarted)
		OnLayoutFinished(false, error);
}

void FAssetEditor_MounteaDialogueGraph::OnLayoutFinished(bool bApplied, const FText& Message)
{
	if (ViewportWidget.IsValid())
		ViewportWidget->NotifyGraphChanged();

	if (Message.IsEmpty())
		return;

	FNotificationInfo info(Message);
	info.ExpireDuration = bApplied ? 4.0f : 8.0f;
	info.bFireAndForget = true;
	FSlateNotificationManager::Get().AddNotification(info);
}

bool FAssetEditor_MounteaDialogueGraph::IsLayoutBusy() const
{
	return LayoutController.IsValid() && LayoutController->IsBusy();
}

bool FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed() const
{
	return !IsLayoutBusy();
}

EVisibility FAssetEditor_MounteaDialogueGraph::GetLayoutOverlayVisibility() const
{
	// Visible (not SelfHitTestInvisible): the overlay swallows pan, zoom and clicks over the graph.
	return IsLayoutBusy() ? EVisibility::Visible : EVisibility::Collapsed;
}

FText FAssetEditor_MounteaDialogueGraph::GetLayoutStatusText() const
{
	return LayoutController.IsValid() ? LayoutController->GetStatusText() : FText::GetEmpty();
}

TOptional<float> FAssetEditor_MounteaDialogueGraph::GetLayoutProgress() const
{
	return LayoutController.IsValid() ? LayoutController->GetProgress() : TOptional<float>();
}

FText FAssetEditor_MounteaDialogueGraph::GetLayoutCancelText() const
{
	return LayoutController.IsValid() && LayoutController->IsStopping()
		? LOCTEXT("LayoutStopping", "Stopping…")
		: LOCTEXT("LayoutCancel", "Cancel");
}

bool FAssetEditor_MounteaDialogueGraph::IsLayoutCancelEnabled() const
{
	return LayoutController.IsValid() && LayoutController->CanCancel();
}

FReply FAssetEditor_MounteaDialogueGraph::OnLayoutCancelClicked()
{
	if (LayoutController.IsValid())
		LayoutController->Cancel();
	return FReply::Handled();
}

TSharedRef<SWidget> FAssetEditor_MounteaDialogueGraph::BuildLayoutOverlay()
{
	return SNew(SBorder)
		.Visibility(this, &FAssetEditor_MounteaDialogueGraph::GetLayoutOverlayVisibility)
		.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.5f))
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
			.Padding(FMargin(24.0f))
			[
				SNew(SBox)
				.WidthOverride(360.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("LayoutTitle", "Arranging dialogue graph"))
						.Font(FAppStyle::GetFontStyle("BoldFont"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SNew(STextBlock)
						.Text(this, &FAssetEditor_MounteaDialogueGraph::GetLayoutStatusText)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 12.0f)
					[
						SNew(SProgressBar)
						.Percent(this, &FAssetEditor_MounteaDialogueGraph::GetLayoutProgress)
					]
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
					[
						SNew(SButton)
						.Text(this, &FAssetEditor_MounteaDialogueGraph::GetLayoutCancelText)
						.IsEnabled(this, &FAssetEditor_MounteaDialogueGraph::IsLayoutCancelEnabled)
						.OnClicked(this, &FAssetEditor_MounteaDialogueGraph::OnLayoutCancelClicked)
					]
				]
			]
		];
}

bool FAssetEditor_MounteaDialogueGraph::OnRequestClose(EAssetEditorCloseReason InCloseReason)
{
	if (IsLayoutBusy())
	{
		// The ordinary close button is blocked until Cancel; unloading, deletion, refresh and shutdown discard the run.
		if (InCloseReason == EAssetEditorCloseReason::AssetEditorHostClosed)
		{
			FNotificationInfo info(LOCTEXT("CloseBlocked", "Cancel the arrangement before closing this editor."));
			info.ExpireDuration = 4.0f;
			FSlateNotificationManager::Get().AddNotification(info);
			return false;
		}

		// Unloading, deletion or shutdown: stop the worker and drop its result.
		LayoutController->OnFinished.Unbind();
		LayoutController->Discard();
	}
	return FAssetEditorToolkit::OnRequestClose(InCloseReason);
}

bool FAssetEditor_MounteaDialogueGraph::CanAutoArrange() const
{
	return !IsLayoutBusy() && EditingGraph != nullptr && Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph) != nullptr;
}

void FAssetEditor_MounteaDialogueGraph::RecenterGraph()
{
	if (!EditingGraph || !EditingGraph->EdGraph || !EditingGraph->StartNode)
	{
		return;
	}

	UEdGraphNode* startEdNode = nullptr;
	for (UEdGraphNode* graphNode : EditingGraph->EdGraph->Nodes)
	{
		UEdNode_MounteaDialogueGraphNode* dialogueEdNode = Cast<UEdNode_MounteaDialogueGraphNode>(graphNode);
		if (!dialogueEdNode)
		{
			continue;
		}

		const bool bIsMatchingNodeObject = dialogueEdNode->DialogueGraphNode == EditingGraph->StartNode;
		const bool bIsMatchingNodeGuid = dialogueEdNode->NodeGuid == EditingGraph->StartNode->GetNodeGUID();
		if (bIsMatchingNodeObject || bIsMatchingNodeGuid)
		{
			startEdNode = dialogueEdNode;
			break;
		}
	}

	if (startEdNode)
	{
		JumpToNode(startEdNode, false, true);
	}
}

bool FAssetEditor_MounteaDialogueGraph::CanRecenterGraph() const
{
	if (IsLayoutBusy())
		return false;

	return EditingGraph && EditingGraph->EdGraph && EditingGraph->StartNode && ViewportWidget.IsValid();
}

void FAssetEditor_MounteaDialogueGraph::FitGraphToView()
{
	TSharedPtr<SGraphEditor> currentGraphEditor = GetCurrGraphEditor();
	if (!currentGraphEditor.IsValid())
	{
		return;
	}

	currentGraphEditor->ZoomToFit(false);
}

bool FAssetEditor_MounteaDialogueGraph::CanFitGraphToView() const
{
	if (IsLayoutBusy())
		return false;

	return EditingGraph && EditingGraph->EdGraph && ViewportWidget.IsValid();
}

void FAssetEditor_MounteaDialogueGraph::ValidateGraph()
{
	if (ValidationWindow.IsValid())
	{
		ValidationWindow->RequestDestroyWindow();
	}

	const UEdGraph_MounteaDialogueGraph* EdGraph = Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph);
	check(EdGraph != nullptr);

	const FScopedTransaction Transaction(LOCTEXT("MounteaDialogueGraphEditorValidateGraph", "Mountea Dialogue Graph Editor: Validate Graph."));

	const UMounteaDialogueGraph* MounteaGraph = EdGraph->GetMounteaDialogueGraph();
	check(MounteaGraph != nullptr);

	FDataValidationContext ValidationContext;
	MounteaGraph->ValidateGraph(ValidationContext, false);

	TArray<FText> Errors;
	TArray<FText> Warnings;
	ValidationContext.SplitIssues(Warnings, Errors);

	ValidationWindow = MDSPopup_GraphValidation::Open(Errors, Warnings);
}

bool FAssetEditor_MounteaDialogueGraph::CanValidateGraph() const
{
	if (IsLayoutBusy())
		return false;

	return true;
}

void FAssetEditor_MounteaDialogueGraph::OnRenameNode()
{
	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (CurrentGraphEditor.IsValid())
	{
		const FGraphPanelSelectionSet SelectedNodes = GetSelectedNodes();
		for (FGraphPanelSelectionSet::TConstIterator NodeIt(SelectedNodes); NodeIt; ++NodeIt)
		{
			UEdNode_MounteaDialogueGraphNode* SelectedNode = Cast<UEdNode_MounteaDialogueGraphNode>(*NodeIt);
			if (SelectedNode)
			{
				UMounteaDialogueGraphNode* GraphNode = Cast<UMounteaDialogueGraphNode>(SelectedNode->DialogueGraphNode);
				if (GraphNode && !GraphNode->bCanRenameNode)
				{
					return;
				}
			}
			if (SelectedNode != nullptr && SelectedNode->bCanRenameNode)
			{
				CurrentGraphEditor->IsNodeTitleVisible(SelectedNode, true);
				break;
			}
		}
	}
}

bool FAssetEditor_MounteaDialogueGraph::CanRenameNodes() const
{
	if (IsLayoutBusy())
		return false;

	check(GetSettings() != nullptr);
	if (GetSettings()->AllowRenameNodes() == false) return false;
	if (GetSelectedNodes().Num() != 1) return false; 

	TSharedPtr<SGraphEditor> CurrentGraphEditor = GetCurrGraphEditor();
	if (CurrentGraphEditor.IsValid())
	{
		const FGraphPanelSelectionSet SelectedNodes = GetSelectedNodes();
		for (FGraphPanelSelectionSet::TConstIterator NodeIt(SelectedNodes); NodeIt; ++NodeIt)
		{
			UEdNode_MounteaDialogueGraphNode* SelectedNode = Cast<UEdNode_MounteaDialogueGraphNode>(*NodeIt);
			if (SelectedNode)
			{
				UMounteaDialogueGraphNode* GraphNode = Cast<UMounteaDialogueGraphNode>(SelectedNode->DialogueGraphNode);
				if (GraphNode && !GraphNode->bCanRenameNode)
				{
					return false;
				}
			}
			
			if (SelectedNode != nullptr && !SelectedNode->bCanRenameNode)
			{
				return false;
			}
		}
	}
	return true;
}

void FAssetEditor_MounteaDialogueGraph::OnSelectedNodesChanged(const TSet<UObject*>& NewSelection)
{
	TArray<UObject*> Selection;

	for (UObject* SelectionEntry : NewSelection)
	{
		Selection.Add(SelectionEntry);
	}

	if (Selection.Num() == 1)
	{
		// When just one node is selected, add it to PropertyWidget
		PropertyWidget->SetObjects(Selection);
		PropertyWidget->ShowAllAdvancedProperties();

		UMounteaDialogueSystemEditorBFC::TriggerPreviewRefresh(Selection);
	}
	else
	{
		PropertyWidget->SetObject(EditingGraph);
	}

	//RebuildMounteaDialogueGraph();
}

void FAssetEditor_MounteaDialogueGraph::OnNodeDoubleClicked(UEdGraphNode* Node)
{
	GraphEditorCommands->TryExecuteAction(FGenericCommands::Get().Rename.ToSharedRef());
}

void FAssetEditor_MounteaDialogueGraph::OnFinishedChangingProperties(const FPropertyChangedEvent& PropertyChangedEvent)
{
	if (EditingGraph == nullptr)
		return;

	EditingGraph->EdGraph->GetSchema()->ForceVisualizationCacheClear();

	// Property-only change — topology is unchanged; only initialise missing execution orders and refresh visuals.
	UEdGraph_MounteaDialogueGraph* mounteaGraphEditor = Cast<UEdGraph_MounteaDialogueGraph>(EditingGraph->EdGraph);
	if (mounteaGraphEditor)
	{
		mounteaGraphEditor->EnsureExecutionOrders();
	}

	TSharedPtr<SGraphEditor> currentGraphEditor = GetCurrGraphEditor();
	if (!currentGraphEditor.IsValid())
		return;
	if (!mounteaGraphEditor)
	{
		currentGraphEditor->NotifyGraphChanged();
		return;
	}

	for (UEdGraphNode* graphnode : mounteaGraphEditor->Nodes)
	{
		UEdNode_MounteaDialogueGraphNode* selectednode = Cast<UEdNode_MounteaDialogueGraphNode>(graphnode);
		if (selectednode && selectednode->SEdNode)
			selectednode->SEdNode->UpdateGraphNode();
	}

	currentGraphEditor->NotifyGraphChanged();
}

TSharedRef<SDockTab> FAssetEditor_MounteaDialogueGraph::SpawnTab_Viewport(const FSpawnTabArgs& Args)
{
	check(Args.GetTabId() == FAssetEditorTabs_MounteaDialogueGraph::ViewportID);

	TSharedRef<SDockTab> SpawnedTab = SNew(SDockTab)
		.Label(LOCTEXT("ViewportTab_Title", "Viewport"));

	if (ViewportWidget.IsValid())
	{
		ViewportWidget->SetEnabled(TAttribute<bool>::CreateSP(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed));
		SpawnedTab->SetContent
		(
			SNew(SOverlay)
			+ SOverlay::Slot()
			[
				ViewportWidget.ToSharedRef()
			]
			+ SOverlay::Slot()
			[
				BuildLayoutOverlay()
			]
		);
	}

	return SpawnedTab;
}

TSharedRef<SDockTab> FAssetEditor_MounteaDialogueGraph::SpawnTab_Details(const FSpawnTabArgs& Args)
{
	check(Args.GetTabId() == FAssetEditorTabs_MounteaDialogueGraph::MounteaDialogueGraphPropertyID);

	auto DockTab = SNew(SDockTab)
		.Label(LOCTEXT("Details_Title", "Property"))
		[
			SNew(SBox)
			.IsEnabled(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed)
			[
				PropertyWidget.ToSharedRef()
			]
		];

	DockTab->SetTabIcon(FAppStyle::GetBrush("LevelEditor.Tabs.Details"));
	return DockTab;
}

TSharedRef<SDockTab> FAssetEditor_MounteaDialogueGraph::SpawnTab_Search(const FSpawnTabArgs& Args)
{
	check(Args.GetTabId() == FAssetEditorTabs_MounteaDialogueGraph::SearchToolbarID);

	auto DockTab = SNew(SDockTab)
		.Label(LOCTEXT("Search_Title", "Search"))
		[
			SNew(SBox)
			.IsEnabled(this, &FAssetEditor_MounteaDialogueGraph::IsInteractionAllowed)
			[
				FindResultsView.ToSharedRef()
			]
		];

	DockTab->SetTabIcon(FAppStyle::GetBrush("Kismet.Tabs.FindResults"));
	return DockTab;
}

#undef LOCTEXT_NAMESPACE
