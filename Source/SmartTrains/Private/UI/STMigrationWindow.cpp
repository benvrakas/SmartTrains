#include "UI/STMigrationWindow.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STRemoteCallObject.h"
#include "STTrace.h"
#include "TimerManager.h"
#include "UI/STControls.h"
#include "UI/STWidgetUtils.h"
#include "UI/STStyle.h"

#define LOCTEXT_NAMESPACE "SmartTrains"

TWeakObjectPtr<USTMigrationWindow> USTMigrationWindow::sOpen;
bool USTMigrationWindow::sApplyPlatforms = true;
bool USTMigrationWindow::sApplyNames = false;
bool USTMigrationWindow::sApplyTrains = true;
USTMigrationWindow::ETab USTMigrationWindow::sTab = USTMigrationWindow::ETab::Stations;
USTMigrationWindow::EShow USTMigrationWindow::sShow = USTMigrationWindow::EShow::Changes;
USTMigrationWindow::ERoleFilter USTMigrationWindow::sRole = USTMigrationWindow::ERoleFilter::Any;
USTMigrationWindow::ETickFilter USTMigrationWindow::sStationTicks = USTMigrationWindow::ETickFilter::Any;
USTMigrationWindow::ETickFilter USTMigrationWindow::sTrainTicks = USTMigrationWindow::ETickFilter::Any;
FString USTMigrationWindow::sSearch;

namespace
{
	constexpr float MigrationWidth = 1120.f;
	constexpr float MigrationMaxHeight = 860.f;
	constexpr float MigrationIconSize = 24.f;
	const FLinearColor& MigrationText = STStyle::Text;
	const FLinearColor& MigrationDim = STStyle::Muted;
	const FLinearColor& MigrationFlag = STStyle::Orange;
	const FLinearColor& MigrationCheck = STStyle::Warn;
	const FLinearColor& MigrationReady = STStyle::Good;
	const FLinearColor& MigrationSupply = STStyle::Good;
	const FLinearColor& MigrationDemand = STStyle::Orange;
	// The game's orange, for the selected tab.
	const FLinearColor& MigrationAccent = STStyle::Orange;
	const FLinearColor& MigrationDivider = STStyle::Line;
	// Stations table columns: tick, new name, platforms, status (the station name fills the rest). [px]
	constexpr float TickWidth = 44.f;
	constexpr float NewNameWidth = 330.f;
	constexpr float PlatformsWidth = 170.f;
	constexpr float StatusWidth = 120.f;
	// The search field, the filter chips' labels and the Apply button. [px]
	constexpr float SearchWidth = 300.f;
	constexpr float ChipLabelWidth = 56.f;
	constexpr float ApplyWidth = 260.f;
	// Wait after the command before taking the input, so the closing chat doesn't take it back. [s]
	constexpr float MigrationOpenDelay = 0.2f;

	FString RowKey(const FSTMigrationRow& Row)
	{
		return FString::Printf(TEXT("%s%d"), Row.bStation ? TEXT("S") : TEXT("T"), Row.Number);
	}

	// A platform whose items the preview isn't sure of.
	bool PlatformNeedsLook(const FSTMigrationPlatformRow& Platform)
	{
		return !Platform.Conflict.IsEmpty()
			|| (Platform.Role != ESTRole::Off && (Platform.Items.Num() == 0 || Platform.Confidence == TEXT("low") || Platform.Confidence == TEXT("unclear")));
	}

	// Why a station needs a look before applying, or empty.
	FString StationNeedsLook(const FSTMigrationRow& Row)
	{
		if (!Row.Flag.IsEmpty())
		{
			return Row.Flag;
		}
		for (const FSTMigrationPlatformRow& Platform : Row.Platforms)
		{
			if (PlatformNeedsLook(Platform))
			{
				return FString::Printf(TEXT("platform %d: %s"), Platform.Number,
					!Platform.Conflict.IsEmpty() ? *Platform.Conflict : (Platform.Items.Num() == 0 ? TEXT("no item") : *FString::Printf(TEXT("%s confidence"), *Platform.Confidence)));
			}
		}
		return FString();
	}

	FLinearColor RoleColor(ESTRole Role)
	{
		return Role == ESTRole::Supply ? MigrationSupply : (Role == ESTRole::Demand ? MigrationDemand : MigrationDim);
	}

	FLinearColor ConfidenceColor(const FString& Confidence)
	{
		return Confidence == TEXT("high") || Confidence == TEXT("set up") ? MigrationReady : (Confidence == TEXT("medium") ? MigrationCheck : MigrationFlag);
	}

	FString RoleCounts(const FSTMigrationRow& Row)
	{
		int32 Supply = 0;
		int32 Demand = 0;
		int32 Off = 0;
		int32 Empty = 0;
		for (const FSTMigrationPlatformRow& Platform : Row.Platforms)
		{
			Empty += Platform.bCargo ? 0 : 1;
			Supply += Platform.bCargo && Platform.Role == ESTRole::Supply ? 1 : 0;
			Demand += Platform.bCargo && Platform.Role == ESTRole::Demand ? 1 : 0;
			Off += Platform.bCargo && Platform.Role == ESTRole::Off ? 1 : 0;
		}
		TArray<FString> Parts;
		if (Supply > 0)
		{
			Parts.Add(FString::Printf(TEXT("%d supply"), Supply));
		}
		if (Demand > 0)
		{
			Parts.Add(FString::Printf(TEXT("%d demand"), Demand));
		}
		if (Off > 0)
		{
			Parts.Add(FString::Printf(TEXT("%d off"), Off));
		}
		if (Empty > 0)
		{
			Parts.Add(FString::Printf(TEXT("%d empty"), Empty));
		}
		return FString::Join(Parts, TEXT(", "));
	}
}

//~ Opening and closing

void USTMigrationWindow::Open(APlayerController* Controller)
{
	if (!Controller || !Controller->IsLocalController() || IsRunningDedicatedServer())
	{
		return;
	}
	if (USTMigrationWindow* Existing = sOpen.Get(); Existing && Existing->IsInViewport())
	{
		UE_LOG(LogSmartTrains, Log, TEXT("Migration window already open; refreshing"));
		Existing->SendMigration(static_cast<uint8>(ESTMigrationStep::Refresh));
		return;
	}
	FTimerHandle Handle;
	TWeakObjectPtr<APlayerController> Weak(Controller);
	Controller->GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateLambda([Weak]()
	{
		if (APlayerController* Still = Weak.Get())
		{
			Create(Still);
		}
	}), MigrationOpenDelay, false);
}

void USTMigrationWindow::Create(APlayerController* Controller)
{
	if (sOpen.IsValid() && sOpen->IsInViewport())
	{
		return;
	}
	USTMigrationWindow* Window = CreateWidget<USTMigrationWindow>(Controller, USTMigrationWindow::StaticClass());
	if (!Window)
	{
		UE_LOG(LogSmartTrains, Error, TEXT("Migration window could not be created"));
		return;
	}
	Window->mController = Controller;
	Window->SetIsFocusable(true);
	Window->AddToViewport(100);
	sOpen = Window;
	UWidgetBlueprintLibrary::SetInputMode_UIOnlyEx(Controller, Window, EMouseLockMode::DoNotLock);
	Controller->SetShowMouseCursor(true);
	Window->bInputTaken = true;
	UE_LOG(LogSmartTrains, Log, TEXT("Migration window opened"));
}

void USTMigrationWindow::Close()
{
	UE_LOG(LogSmartTrains, Log, TEXT("Migration window closed"));
	RemoveFromParent();
}

void USTMigrationWindow::RestoreGameInput()
{
	if (!bInputTaken)
	{
		return;
	}
	bInputTaken = false;
	if (APlayerController* Controller = mController.Get())
	{
		UWidgetBlueprintLibrary::SetInputMode_GameOnly(Controller);
		Controller->SetShowMouseCursor(false);
	}
}

bool USTMigrationWindow::OnShown()
{
	bApplyArmed = false;
	mShownSerial = -1;
	SendMigration(static_cast<uint8>(ESTMigrationStep::Refresh));
	return true;
}

void USTMigrationWindow::OnHidden()
{
	RestoreGameInput();
	if (sOpen.Get() == this)
	{
		sOpen.Reset();
	}
}

FReply USTMigrationWindow::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape)
	{
		Close();
		return FReply::Handled();
	}
	return Super::NativeOnKeyDown(InGeometry, InKeyEvent);
}

//~ Frame, toolbar, tabs, filters and apply bar

UWidget* USTMigrationWindow::WrapRoot(UVerticalBox* Root)
{
	UOverlay* Screen = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
	// Dims the game and catches clicks beside the window, so the window keeps the keyboard focus.
	UBorder* Dim = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	Dim->SetBrushColor(FLinearColor(0.f, 0.f, 0.f, 0.55f));
	Dim->SetVisibility(ESlateVisibility::Visible);
	if (UOverlaySlot* DimSlot = Screen->AddChildToOverlay(Dim))
	{
		DimSlot->SetHorizontalAlignment(HAlign_Fill);
		DimSlot->SetVerticalAlignment(VAlign_Fill);
	}
	UBorder* Frame = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	Frame->SetBrush(STStyle::Outlined(STStyle::Panel, STStyle::Line, 1.f, 6.f));
	Frame->SetPadding(FMargin(18.f, 14.f));
	USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Size->SetWidthOverride(MigrationWidth);
	Size->SetMaxDesiredHeight(MigrationMaxHeight);
	Size->AddChild(Root);
	Frame->SetContent(Size);
	if (UOverlaySlot* FrameSlot = Screen->AddChildToOverlay(Frame))
	{
		FrameSlot->SetHorizontalAlignment(HAlign_Center);
		FrameSlot->SetVerticalAlignment(VAlign_Center);
	}
	return Screen;
}

void USTMigrationWindow::BuildContent(UVerticalBox* Root)
{
	// Title and close.
	UHorizontalBox* Title = MakeTitleBar(Root, LOCTEXT("MigrationHeading", "Migration"), 30.f);
	mStatus = MakeTinted(nullptr, LOCTEXT("MigrationNoPreview", "Press Preview to see what would change."), 10, STStyle::Muted, false, true);
	if (UHorizontalBoxSlot* StatusSlot = Title->AddChildToHorizontalBox(mStatus))
	{
		StatusSlot->SetVerticalAlignment(VAlign_Center);
		StatusSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}
	USTButton* CloseButton = MakeButton(nullptr, LOCTEXT("Close", "Close"), [this]() { Close(); });
	CloseButton->SetFixedWidth(140.f);
	if (UHorizontalBoxSlot* CloseSlot = Title->AddChildToHorizontalBox(CloseButton))
	{
		CloseSlot->SetVerticalAlignment(VAlign_Center);
	}

	// Toolbar: Preview and Undo fill the row; the beta tools keep a fixed width.
	UHorizontalBox* Toolbar = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	Root->AddChildToVerticalBox(Toolbar)->SetPadding(FMargin(0.f, 10.f, 0.f, 4.f));
	auto AddTool = [&](UHorizontalBox* Box, UWidget* Widget, float Width)
	{
		if (UHorizontalBoxSlot* ToolSlot = Box->AddChildToHorizontalBox(Widget))
		{
			ToolSlot->SetSize(FSlateChildSize(Width > 0.f ? ESlateSizeRule::Automatic : ESlateSizeRule::Fill));
			ToolSlot->SetPadding(FMargin(0.f, 0.f, 6.f, 0.f));
			ToolSlot->SetVerticalAlignment(VAlign_Center);
		}
	};
	AddTool(Toolbar, MakeButton(nullptr, LOCTEXT("Preview", "Preview"), [this]() { SendPreview(); }, FMargin(0.f)), 0.f);
	mUndo = MakeButton(nullptr, LOCTEXT("Undo", "Undo last apply"), [this]() { SendMigration(static_cast<uint8>(ESTMigrationStep::Undo)); }, FMargin(0.f));
	AddTool(Toolbar, mUndo, 0.f);
	UHorizontalBox* Beta = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	USTButton* TestCopy = MakeButton(nullptr, LOCTEXT("TestCopy", "Test copy"), [this]() { SendMigration(static_cast<uint8>(ESTMigrationStep::TestCopy)); }, FMargin(0.f));
	TestCopy->SetFixedWidth(130.f);
	AddTool(Beta, TestCopy, 130.f);
	USTButton* Backup = MakeButton(nullptr, LOCTEXT("Backup", "Backup"), [this]() { SendMigration(static_cast<uint8>(ESTMigrationStep::Backup)); }, FMargin(0.f));
	Backup->SetFixedWidth(130.f);
	AddTool(Beta, Backup, 130.f);
	AddTool(Toolbar, Beta, 1.f);
	mBetaRow = Beta;

	// Tab bar: a button per tab with a line under the selected one.
	UHorizontalBox* Bar = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	Root->AddChildToVerticalBox(Bar)->SetPadding(FMargin(0.f, 8.f, 0.f, 0.f));
	mTabs.Reset();
	for (const ETab Tab : {ETab::Stations, ETab::Trains, ETab::Result})
	{
		UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		USTButton* Button = MakeButton(nullptr, FText::GetEmpty(), [this, Tab]() { SelectTab(Tab); }, FMargin(0.f));
		Column->AddChildToVerticalBox(Button);
		UBorder* Underline = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		USizeBox* LineBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		LineBox->SetHeightOverride(3.f);
		Underline->SetContent(LineBox);
		Column->AddChildToVerticalBox(Underline)->SetPadding(FMargin(0.f, 2.f, 0.f, 0.f));
		if (UHorizontalBoxSlot* TabSlot = Bar->AddChildToHorizontalBox(Column))
		{
			TabSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			TabSlot->SetPadding(FMargin(0.f, 0.f, 6.f, 0.f));
		}
		mTabs.Add({Button, Underline});
	}
	UBorder* Rule = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	Rule->SetBrushColor(MigrationDivider);
	USizeBox* RuleBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	RuleBox->SetHeightOverride(1.f);
	Rule->SetContent(RuleBox);
	Root->AddChildToVerticalBox(Rule)->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));

	// Filters: the search field stays put while the chips beside it are rebuilt, so typing keeps its focus.
	UHorizontalBox* Filters = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	Root->AddChildToVerticalBox(Filters)->SetPadding(FMargin(0.f, 0.f, 0.f, 6.f));
	USizeBox* SearchBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	SearchBox->SetWidthOverride(SearchWidth);
	mSearch = MakeInput(nullptr, LOCTEXT("SearchHint", "Search: station, area, item"), FMargin(0.f));
	mSearch->SetTextIfIdle(sSearch);
	mSearch->OnChanged = [this](const FString& Text)
	{
		sSearch = Text.TrimStartAndEnd();
		ShowTab();
	};
	SearchBox->AddChild(mSearch);
	if (UHorizontalBoxSlot* SearchSlot = Filters->AddChildToHorizontalBox(SearchBox))
	{
		SearchSlot->SetVerticalAlignment(VAlign_Top);
		SearchSlot->SetPadding(FMargin(0.f, 0.f, 12.f, 0.f));
	}
	mFilterChips = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	if (UHorizontalBoxSlot* ChipsSlot = Filters->AddChildToHorizontalBox(mFilterChips))
	{
		ChipsSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}
	mFilterArea = Filters;

	UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
	mContent = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Scroll->AddChild(mContent);
	if (UVerticalBoxSlot* ScrollSlot = Root->AddChildToVerticalBox(Scroll))
	{
		ScrollSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}

	// Apply bar: what Apply changes, what it would do, and the one Apply button.
	UBorder* ApplyFrame = nullptr;
	UVerticalBox* Apply = MakeCard(Root, STStyle::Header, FMargin(12.f, 8.f), FMargin(0.f, 8.f, 0.f, 0.f), &ApplyFrame);
	UHorizontalBox* Scope = MakeHBox(Apply);
	SetVAlignCenter(MakeTinted(Scope, LOCTEXT("ChangeLabel", "CHANGE"), 9, STStyle::Muted, true, false, FMargin(0.f, 0.f, 10.f, 0.f)));
	const TArray<FText> ScopeNames = {LOCTEXT("ScopePlatforms", "Platform roles"), LOCTEXT("ScopeNames", "Station names"), LOCTEXT("ScopeTrains", "Managed trains")};
	mScope.Reset();
	for (int32 Index = 0; Index < ScopeNames.Num(); ++Index)
	{
		USTSegment* Segment = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
		Segment->SetText(ScopeNames[Index]);
		Segment->SetFont(GetFont(11, true));
		Segment->OnClick = [this, Index]()
		{
			bool& Switch = Index == 0 ? sApplyPlatforms : Index == 1 ? sApplyNames : sApplyTrains;
			Switch = !Switch;
			bApplyArmed = false;
			UE_LOG(LogSmartTrains, Log, TEXT("Migration window: apply platforms %d, names %d, trains %d"), sApplyPlatforms, sApplyNames, sApplyTrains);
			ShowTab();
		};
		Scope->AddChildToHorizontalBox(Segment);
		SetSlotPadding(Segment, FMargin(0.f, 0.f, 6.f, 0.f));
		mScope.Add(Segment);
	}
	UHorizontalBox* Doing = MakeHBox(Apply, FMargin(0.f, 6.f, 0.f, 0.f));
	mSummary = MakeTinted(Doing, FText::GetEmpty(), 11, STStyle::Text, false, true);
	SetFill(mSummary);
	SetVAlignCenter(mSummary);
	mApply = MakeButton(Doing, LOCTEXT("ApplyNone", "Apply"), [this]() { ApplyTicked(); }, FMargin(12.f, 0.f, 0.f, 0.f));
	mApply->SetFixedWidth(ApplyWidth);
	SetVAlignCenter(mApply);
	mApplyBar = ApplyFrame;
}

void USTMigrationWindow::SendPreview()
{
	// The server is still working on the last one: another click would queue a second preview behind it.
	if (mPreviewSentAt > 0.0 && FPlatformTime::Seconds() - mPreviewSentAt < 120.0)
	{
		mStatus->SetText(LOCTEXT("PreviewPending", "Preview requested; the server is still working it out."));
		return;
	}
	mPreviewSentAt = FPlatformTime::Seconds();
	mStatus->SetText(LOCTEXT("PreviewAsked", "Working out the preview..."));
	SendMigration(static_cast<uint8>(ESTMigrationStep::Preview), TArray<FString>());
}

void USTMigrationWindow::SendMigration(uint8 Step, const TArray<FString>& Selection)
{
	if (USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this))
	{
		UE_LOG(LogSmartTrains, Log, TEXT("Migration window: step %d [%s]"), Step, *FString::Join(Selection, TEXT(" ")));
		RCO->Server_Migrate(static_cast<ESTMigrationStep>(Step), Selection);
	}
}

bool USTMigrationWindow::Changes(const FSTMigrationRow& Row) const
{
	if (!Row.bStation)
	{
		return sApplyTrains;
	}
	return (sApplyPlatforms && Row.PlatformChanges > 0) || (sApplyNames && (!Row.NewName.IsEmpty() || !Row.bNameKnown));
}

USTMigrationWindow::FPlan USTMigrationWindow::MakePlan(const FSTMigrationView& View) const
{
	FPlan Plan;
	for (const FSTMigrationRow& Row : View.Rows)
	{
		if (!mTicked.FindRef(RowKey(Row)) || !Changes(Row))
		{
			continue;
		}
		if (!Row.bStation)
		{
			Plan.Trains.Add(Row.Number);
			continue;
		}
		Plan.Stations.Add(Row.Number);
		Plan.Platforms += sApplyPlatforms ? Row.PlatformChanges : 0;
		Plan.Renames += sApplyNames && !Row.NewName.IsEmpty() ? 1 : 0;
		Plan.NamesPending += sApplyNames && !Row.bNameKnown ? 1 : 0;
	}
	return Plan;
}

void USTMigrationWindow::ShowApplyBar(const FSTMigrationView& View)
{
	const bool bSwitches[3] = {sApplyPlatforms, sApplyNames, sApplyTrains};
	for (int32 Index = 0; Index < mScope.Num(); ++Index)
	{
		mScope[Index]->SetSelected(bSwitches[Index]);
	}
	mApplyBar->SetVisibility(View.bHasPreview ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	const FPlan Plan = MakePlan(View);
	TArray<FString> Parts;
	if (sApplyPlatforms && Plan.Platforms > 0)
	{
		Parts.Add(FString::Printf(TEXT("sets %d platform%s"), Plan.Platforms, Plan.Platforms == 1 ? TEXT("") : TEXT("s")));
	}
	if (sApplyNames && Plan.Renames + Plan.NamesPending > 0)
	{
		Parts.Add(Plan.NamesPending > 0 ? FString::Printf(TEXT("renames up to %d station%s (%d names still being worked out)"), Plan.Renames + Plan.NamesPending,
			Plan.Renames + Plan.NamesPending == 1 ? TEXT("") : TEXT("s"), Plan.NamesPending)
			: FString::Printf(TEXT("renames %d station%s"), Plan.Renames, Plan.Renames == 1 ? TEXT("") : TEXT("s")));
	}
	if (Plan.Trains.Num() > 0)
	{
		Parts.Add(FString::Printf(TEXT("manages %d train%s"), Plan.Trains.Num(), Plan.Trains.Num() == 1 ? TEXT("") : TEXT("s")));
	}
	const bool bAny = Plan.Stations.Num() + Plan.Trains.Num() > 0;
	FString Summary;
	if (!sApplyPlatforms && !sApplyNames && !sApplyTrains)
	{
		Summary = TEXT("Switch on at least one of Platform roles, Station names or Managed trains.");
	}
	else if (!bAny)
	{
		Summary = TEXT("Nothing ticked would change: tick stations or trains, or switch on what Apply changes.");
	}
	else
	{
		Summary = TEXT("Apply ") + FString::Join(Parts, TEXT(", ")) + FString::Printf(TEXT(" on %d ticked station%s and train%s."),
			Plan.Stations.Num() + Plan.Trains.Num(), Plan.Stations.Num() + Plan.Trains.Num() == 1 ? TEXT("") : TEXT("s"),
			Plan.Stations.Num() + Plan.Trains.Num() == 1 ? TEXT("") : TEXT("s"));
		if (bApplyArmed)
		{
			Summary += TEXT(" No test copy or backup this session: click Apply anyway to apply here.");
		}
	}
	mSummary->SetText(FText::FromString(Summary));
	mSummary->SetColorAndOpacity(FSlateColor(bApplyArmed ? MigrationCheck : (bAny ? MigrationText : MigrationDim)));
	mApply->SetIsEnabled(View.bHasPreview && bAny);
	TArray<FString> Counts;
	if (Plan.Stations.Num() > 0)
	{
		Counts.Add(FString::Printf(TEXT("%d station%s"), Plan.Stations.Num(), Plan.Stations.Num() == 1 ? TEXT("") : TEXT("s")));
	}
	if (Plan.Trains.Num() > 0)
	{
		Counts.Add(FString::Printf(TEXT("%d train%s"), Plan.Trains.Num(), Plan.Trains.Num() == 1 ? TEXT("") : TEXT("s")));
	}
	mApply->SetText(bApplyArmed ? LOCTEXT("ApplyAnyway", "Apply anyway")
		: bAny ? FText::FromString(FString::Printf(TEXT("Apply (%s)"), *FString::Join(Counts, TEXT(", ")))) : LOCTEXT("ApplyNone", "Apply"));
}

void USTMigrationWindow::ApplyTicked()
{
	const USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	if (!RCO)
	{
		return;
	}
	const FSTMigrationView& View = RCO->GetMigrationView();
	const FPlan Plan = MakePlan(View);
	if (Plan.Stations.Num() + Plan.Trains.Num() == 0)
	{
		ShowApplyBar(View);
		return;
	}
	if (View.bNeedsConfirm && !bApplyArmed)
	{
		bApplyArmed = true;
		ShowApplyBar(View);
		return;
	}
	auto Join = [](const TArray<int32>& Numbers)
	{
		TArray<FString> Texts;
		for (const int32 Number : Numbers)
		{
			Texts.Add(FString::FromInt(Number));
		}
		return FString::Join(Texts, TEXT(","));
	};
	TArray<FString> Selection;
	if (Plan.Stations.Num() > 0)
	{
		Selection.Append({TEXT("stations"), Join(Plan.Stations)});
	}
	if (Plan.Trains.Num() > 0)
	{
		Selection.Append({TEXT("trains"), Join(Plan.Trains)});
	}
	if (bApplyArmed)
	{
		Selection.Add(TEXT("confirm"));
	}
	if (sApplyNames && Plan.Stations.Num() > 0)
	{
		Selection.Add(sApplyPlatforms ? TEXT("rename") : TEXT("namesonly"));
	}
	bApplyArmed = false;
	sTab = ETab::Result;
	SendMigration(static_cast<uint8>(ESTMigrationStep::Apply), Selection);
}

void USTMigrationWindow::SelectTab(ETab Tab)
{
	sTab = Tab;
	UE_LOG(LogSmartTrains, Verbose, TEXT("Migration window: tab %d"), static_cast<int32>(Tab));
	ShowTab();
}

void USTMigrationWindow::UpdateTabs(const FSTMigrationView& View)
{
	int32 Changing = 0;
	int32 NeedsLook = 0;
	int32 Trains = 0;
	int32 TrainsTicked = 0;
	for (const FSTMigrationRow& Row : View.Rows)
	{
		if (Row.bStation)
		{
			const bool bChanges = Changes(Row);
			Changing += bChanges ? 1 : 0;
			NeedsLook += bChanges && !StationNeedsLook(Row).IsEmpty() ? 1 : 0;
		}
		else
		{
			++Trains;
			TrainsTicked += mTicked.FindRef(RowKey(Row)) ? 1 : 0;
		}
	}
	const TArray<FText> Names = {
		View.bHasPreview ? FText::Format(LOCTEXT("TabStationsCount", "Stations ({0} change, {1} to check)"), FText::AsNumber(Changing), FText::AsNumber(NeedsLook))
			: LOCTEXT("TabStations", "Stations"),
		Trains > 0 ? FText::Format(LOCTEXT("TabTrainsCount", "Trains ({0} of {1} ticked)"), FText::AsNumber(TrainsTicked), FText::AsNumber(Trains)) : LOCTEXT("TabTrains", "Trains"),
		LOCTEXT("TabResult", "Result")};
	for (int32 Index = 0; Index < mTabs.Num(); ++Index)
	{
		if (USTButton* Button = mTabs[Index].Button.Get())
		{
			Button->SetText(Names[Index]);
		}
		if (UBorder* Underline = mTabs[Index].Underline.Get())
		{
			Underline->SetBrushColor(static_cast<int32>(sTab) == Index ? MigrationAccent : FLinearColor::Transparent);
		}
	}
}

//~ Data

void USTMigrationWindow::Refresh(USTRemoteCallObject* RCO)
{
	const FSTMigrationView& View = RCO->GetMigrationView();
	mUndo->SetIsEnabled(View.bCanUndo);
	mBetaRow->SetVisibility(View.bBetaTools ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	if (View.Serial == mShownSerial)
	{
		ShowApplyBar(View);
		return;
	}
	mShownSerial = View.Serial;
	mPreviewSentAt = 0.0;

	// A fresh preview starts from its proposals and opens the stations that need a look; after other steps the
	// player's ticks on the same rows are kept.
	const bool bFreshPreview = View.Lines.Num() > 0 && View.Lines[0].StartsWith(TEXT("Migration preview"));
	TMap<FString, bool> Ticks;
	for (const FSTMigrationRow& Row : View.Rows)
	{
		const FString Key = RowKey(Row);
		const bool* Previous = bFreshPreview ? nullptr : mTicked.Find(Key);
		Ticks.Add(Key, Previous ? *Previous : Row.bProposed);
	}
	mTicked = MoveTemp(Ticks);
	if (bFreshPreview)
	{
		mExpanded.Reset();
		sTab = ETab::Stations;
	}
	mStatus->SetText(View.bHasPreview ? FText::FromString(View.Lines.Num() > 0 ? View.Lines[0] : FString(TEXT("Preview ready.")))
		: LOCTEXT("MigrationNoPreview", "Press Preview to see what would change."));
	ShowTab();
	UE_LOG(LogSmartTrains, Verbose, TEXT("Migration window: %d rows"), View.Rows.Num());
}

void USTMigrationWindow::ShowTab()
{
	const USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	if (!RCO || !mContent)
	{
		return;
	}
	const FSTMigrationView& View = RCO->GetMigrationView();
	UpdateTabs(View);
	ShowFilters(View);
	ShowApplyBar(View);
	mContent->ClearChildren();
	switch (sTab)
	{
	case ETab::Trains: ShowTrains(View); break;
	case ETab::Result: ShowResult(View); break;
	default: ShowStations(View); break;
	}
}

bool USTMigrationWindow::MatchesSearch(const FSTMigrationRow& Row) const
{
	if (sSearch.IsEmpty())
	{
		return true;
	}
	TArray<FString> Words;
	sSearch.ParseIntoArrayWS(Words);
	for (const FString& Word : Words)
	{
		bool bFound = Row.Title.Contains(Word) || Row.NewName.Contains(Word) || Row.Users.Contains(Word);
		for (int32 Index = 0; Index < Row.Platforms.Num() && !bFound; ++Index)
		{
			for (const TSubclassOf<UFGItemDescriptor>& Item : Row.Platforms[Index].Items)
			{
				bFound |= STNames::Item(Item).Contains(Word);
			}
		}
		if (!bFound)
		{
			return false;
		}
	}
	return true;
}

bool USTMigrationWindow::Passes(const FSTMigrationRow& Row) const
{
	if (!MatchesSearch(Row))
	{
		return false;
	}
	const bool bTicked = mTicked.FindRef(RowKey(Row));
	const ETickFilter Ticks = Row.bStation ? sStationTicks : sTrainTicks;
	if ((Ticks == ETickFilter::Ticked && !bTicked) || (Ticks == ETickFilter::NotTicked && bTicked))
	{
		return false;
	}
	if (!Row.bStation)
	{
		return true;
	}
	const bool bChanges = Changes(Row);
	switch (sShow)
	{
	case EShow::Changes:
		if (!bChanges)
		{
			return false;
		}
		break;
	case EShow::NeedsLook:
		if (!bChanges || StationNeedsLook(Row).IsEmpty())
		{
			return false;
		}
		break;
	case EShow::NoChange:
		if (bChanges)
		{
			return false;
		}
		break;
	default:
		break;
	}
	if (sRole != ERoleFilter::Any)
	{
		const ESTRole Wanted = sRole == ERoleFilter::Supply ? ESTRole::Supply : ESTRole::Demand;
		if (!Row.Platforms.ContainsByPredicate([Wanted](const FSTMigrationPlatformRow& Platform) { return Platform.Role == Wanted; }))
		{
			return false;
		}
	}
	return true;
}

void USTMigrationWindow::SetAllTicks(bool bStations, bool bTicked)
{
	const USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	if (!RCO)
	{
		return;
	}
	int32 Changed = 0;
	for (const FSTMigrationRow& Row : RCO->GetMigrationView().Rows)
	{
		if (Row.bStation == bStations && Passes(Row) && (!bStations || Changes(Row)))
		{
			mTicked.Add(RowKey(Row), bTicked);
			++Changed;
		}
	}
	bApplyArmed = false;
	UE_LOG(LogSmartTrains, Log, TEXT("Migration window: %s %d %s"), bTicked ? TEXT("ticked") : TEXT("unticked"), Changed, bStations ? TEXT("stations") : TEXT("trains"));
	ShowTab();
}

//~ Table pieces

UHorizontalBox* USTMigrationWindow::AddLine(const FMargin& Spacing)
{
	UHorizontalBox* Line = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	mContent->AddChildToVerticalBox(Line)->SetPadding(Spacing);
	return Line;
}

void USTMigrationWindow::AddCell(UHorizontalBox* Line, UWidget* Cell, float Width)
{
	UWidget* Child = Cell;
	if (Width > 0.f)
	{
		USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Box->SetWidthOverride(Width);
		Box->AddChild(Cell);
		Child = Box;
	}
	if (UHorizontalBoxSlot* CellSlot = Line->AddChildToHorizontalBox(Child))
	{
		CellSlot->SetVerticalAlignment(VAlign_Center);
		CellSlot->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
		if (Width <= 0.f)
		{
			CellSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		}
	}
}

UTextBlock* USTMigrationWindow::MakeCell(const FString& Text, int32 Size, const FLinearColor& Color, bool bWrap)
{
	UTextBlock* Cell = MakeText(nullptr, FText::FromString(Text), Size, bWrap);
	Cell->SetColorAndOpacity(FSlateColor(Color));
	return Cell;
}

UWidget* USTMigrationWindow::MakeIcon(TSubclassOf<UFGItemDescriptor> Item, float Size)
{
	USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Box->SetWidthOverride(Size);
	Box->SetHeightOverride(Size);
	if (UTexture2D* Texture = Item ? UFGItemDescriptor::GetSmallIcon(Item) : nullptr)
	{
		UImage* Icon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
		Icon->SetBrushFromTexture(Texture);
		Box->AddChild(Icon);
	}
	return Box;
}

void USTMigrationWindow::AddDivider()
{
	UBorder* Line = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	Line->SetBrushColor(MigrationDivider);
	USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Box->SetHeightOverride(1.f);
	Line->SetContent(Box);
	mContent->AddChildToVerticalBox(Line)->SetPadding(FMargin(0.f, 3.f));
}

void USTMigrationWindow::AddHeading(const FText& Text)
{
	MakeText(mContent, Text, 15, false, FMargin(0.f, 14.f, 0.f, 6.f));
}

void USTMigrationWindow::AddNote(const FString& Text, const FLinearColor& Color, float Indent)
{
	UTextBlock* Note = MakeText(mContent, FText::FromString(Text), 10, true, FMargin(Indent, 0.f, 8.f, 2.f));
	Note->SetColorAndOpacity(FSlateColor(Color));
}

//~ Filters and tabs

void USTMigrationWindow::AddChips(UVerticalBox* Box, const FText& Label, const TArray<FText>& Choices, int32 Selected, TFunction<void(int32)> OnPick)
{
	UHorizontalBox* Line = MakeHBox(Box, FMargin(0.f, 0.f, 0.f, 4.f));
	UTextBlock* Name = MakeTinted(nullptr, Label, 9, STStyle::Muted, true, false);
	USizeBox* NameBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	NameBox->SetWidthOverride(ChipLabelWidth);
	NameBox->AddChild(Name);
	Line->AddChildToHorizontalBox(NameBox);
	SetVAlignCenter(NameBox);
	for (int32 Index = 0; Index < Choices.Num(); ++Index)
	{
		USTSegment* Segment = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
		Segment->SetText(Choices[Index]);
		Segment->SetFont(GetFont(10, true));
		Segment->SetSelected(Index == Selected);
		Segment->OnClick = [this, OnPick, Index]()
		{
			OnPick(Index);
			ShowTab();
		};
		Line->AddChildToHorizontalBox(Segment);
		SetSlotPadding(Segment, FMargin(0.f, 0.f, 4.f, 0.f));
	}
}

void USTMigrationWindow::ShowFilters(const FSTMigrationView& View)
{
	mFilterChips->ClearChildren();
	const bool bList = View.bHasPreview && sTab != ETab::Result;
	mFilterArea->SetVisibility(bList ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	if (!bList)
	{
		return;
	}
	const bool bStations = sTab == ETab::Stations;
	if (bStations)
	{
		AddChips(mFilterChips, LOCTEXT("ShowLabel", "SHOW"), {LOCTEXT("ShowChanges", "Changes something"), LOCTEXT("ShowCheck", "To check"),
			LOCTEXT("ShowNoChange", "No change"), LOCTEXT("ShowAll", "All")}, static_cast<int32>(sShow), [](int32 Pick) { sShow = static_cast<EShow>(Pick); });
		AddChips(mFilterChips, LOCTEXT("RoleLabel", "ROLE"), {LOCTEXT("RoleAny", "Any"), LOCTEXT("RoleSupply", "Supply"), LOCTEXT("RoleDemand", "Demand")},
			static_cast<int32>(sRole), [](int32 Pick) { sRole = static_cast<ERoleFilter>(Pick); });
	}
	ETickFilter& Ticks = bStations ? sStationTicks : sTrainTicks;
	AddChips(mFilterChips, LOCTEXT("TickLabel", "TICKS"), {LOCTEXT("TickAny", "Any"), LOCTEXT("TickTicked", "Ticked"), LOCTEXT("TickNotTicked", "Not ticked")},
		static_cast<int32>(Ticks), [bStations](int32 Pick) { (bStations ? sStationTicks : sTrainTicks) = static_cast<ETickFilter>(Pick); });
	int32 Total = 0;
	int32 Shown = 0;
	for (const FSTMigrationRow& Row : View.Rows)
	{
		Total += Row.bStation == bStations ? 1 : 0;
		Shown += Row.bStation == bStations && Passes(Row) ? 1 : 0;
	}
	UHorizontalBox* Line = MakeHBox(mFilterChips, FMargin(ChipLabelWidth, 2.f, 0.f, 0.f));
	SetVAlignCenter(MakeTinted(Line, FText::FromString(FString::Printf(TEXT("%d of %d shown"), Shown, Total)), 10, STStyle::Muted, false, false, FMargin(0.f, 0.f, 12.f, 0.f)));
	for (const bool bTick : {true, false})
	{
		USTButton* Button = MakeButton(Line, bTick ? LOCTEXT("TickShown", "Tick shown") : LOCTEXT("UntickShown", "Untick shown"), [this, bStations, bTick]()
		{
			SetAllTicks(bStations, bTick);
		}, FMargin(0.f, 0.f, 6.f, 0.f));
		Button->SetFixedWidth(130.f);
	}
}

void USTMigrationWindow::ShowStations(const FSTMigrationView& View)
{
	if (!View.bHasPreview)
	{
		AddHeading(LOCTEXT("HowHeading", "How it works"));
		AddNote(TEXT("1. Preview follows every platform's belts and pipes to the machines behind them and proposes a role and item for each "
			"platform, which trains to manage, and a name for each station from its factory, area and rate."), MigrationText);
		AddNote(TEXT("2. Pick what Apply changes in the bar at the bottom: platform roles, station names, managed trains, or any mix. "
			"Check the stations marked Check, untick what you don't want, then Apply."), MigrationText);
		AddNote(TEXT("3. Undo puts back everything the last apply changed: platforms, station names and managed trains."), MigrationText);
		return;
	}
	AddStationHeadings();
	int32 Shown = 0;
	for (const FSTMigrationRow& Row : View.Rows)
	{
		if (Row.bStation && Passes(Row))
		{
			AddStation(Row);
			++Shown;
		}
	}
	if (Shown == 0)
	{
		AddNote(sShow == EShow::Changes && sSearch.IsEmpty() ? TEXT("No station would change: every station is already set up. Show All to see them.")
			: TEXT("No station fits the search and filters."), MigrationDim);
	}
}

void USTMigrationWindow::AddStationHeadings()
{
	UHorizontalBox* Line = AddLine(FMargin(0.f, 0.f, 0.f, 2.f));
	AddCell(Line, MakeCell(TEXT(""), 10, MigrationDim), TickWidth);
	AddCell(Line, MakeCell(TEXT("Station (click to see its platforms)"), 10, MigrationDim), 0.f);
	if (sApplyNames)
	{
		AddCell(Line, MakeCell(TEXT("New name"), 10, MigrationDim), NewNameWidth);
	}
	AddCell(Line, MakeCell(TEXT("Platforms"), 10, MigrationDim), PlatformsWidth);
	AddCell(Line, MakeCell(TEXT("Status"), 10, MigrationDim), StatusWidth);
	AddDivider();
}

void USTMigrationWindow::AddStation(const FSTMigrationRow& Row)
{
	const FString Key = RowKey(Row);
	const bool bChanges = Changes(Row);
	const bool bTicked = bChanges && mTicked.FindRef(Key);
	const bool bOpen = mExpanded.Contains(Key);
	const FString Why = bChanges ? StationNeedsLook(Row) : FString();
	auto Toggle = [this, Key]()
	{
		if (!mExpanded.Remove(Key))
		{
			mExpanded.Add(Key);
		}
		ShowTab();
	};

	UHorizontalBox* Line = AddLine(FMargin(0.f, 4.f, 0.f, 2.f));
	if (bChanges)
	{
		USTRow* Tick = MakeRow(nullptr, FText::FromString(bTicked ? TEXT("[x]") : TEXT("[  ]")), [this, Key]()
		{
			bool& Ticked = mTicked.FindOrAdd(Key);
			Ticked = !Ticked;
			bApplyArmed = false;
			ShowTab();
		});
		Tick->SetStyle(GetFont(13), FSlateColor(bTicked ? MigrationReady : MigrationDim));
		AddCell(Line, Tick, TickWidth);
	}
	else
	{
		AddCell(Line, MakeCell(TEXT(" -"), 13, MigrationDim), TickWidth);
	}
	USTRow* Title = MakeRow(nullptr, FText::FromString(FString::Printf(TEXT("%s  %s   %s"), bOpen ? TEXT("-") : TEXT("+"), *Key, *Row.Title)), Toggle);
	Title->SetStyle(GetFont(12), FSlateColor(bChanges ? MigrationText : MigrationDim));
	AddCell(Line, Title, 0.f);
	if (sApplyNames)
	{
		// The new name; "stays" when it keeps its name; "..." while the names are still being worked out.
		AddCell(Line, MakeCell(!Row.NewName.IsEmpty() ? Row.NewName : (Row.bNameKnown ? TEXT("stays") : TEXT("...")), 11,
			!Row.NewName.IsEmpty() ? MigrationAccent : MigrationDim, true), NewNameWidth);
	}
	AddCell(Line, MakeCell(RoleCounts(Row), 10, MigrationDim), PlatformsWidth);
	const FString Status = !bChanges ? TEXT("No change") : !Row.Flag.IsEmpty() ? TEXT("Not ticked") : (Why.IsEmpty() ? TEXT("Ready") : TEXT("Check"));
	AddCell(Line, MakeCell(Status, 11, !bChanges ? MigrationDim : !Row.Flag.IsEmpty() ? MigrationFlag : (Why.IsEmpty() ? MigrationReady : MigrationCheck)), StatusWidth);
	if (!Why.IsEmpty())
	{
		AddNote(Why, Row.Flag.IsEmpty() ? MigrationCheck : MigrationFlag, TickWidth + 8.f);
	}
	if (bOpen)
	{
		const float Indent = TickWidth + 24.f;
		for (const FSTMigrationPlatformRow& Platform : Row.Platforms)
		{
			UHorizontalBox* PlatformLine = AddLine(FMargin(Indent, 2.f, 0.f, 0.f));
			AddCell(PlatformLine, MakeCell(FString::Printf(TEXT("P%d"), Platform.Number), 11, MigrationDim), 40.f);
			if (!Platform.bCargo)
			{
				AddCell(PlatformLine, MakeCell(TEXT("Empty platform: no freight or fluid"), 11, MigrationDim), 0.f);
				continue;
			}
			AddCell(PlatformLine, MakeCell(STNames::Role(Platform.Role), 11, RoleColor(Platform.Role)), 80.f);
			UHorizontalBox* Items = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
			for (const TSubclassOf<UFGItemDescriptor>& Item : Platform.Items)
			{
				if (UHorizontalBoxSlot* IconSlot = Items->AddChildToHorizontalBox(MakeIcon(Item, MigrationIconSize)))
				{
					IconSlot->SetVerticalAlignment(VAlign_Center);
					IconSlot->SetPadding(FMargin(0.f, 0.f, 4.f, 0.f));
				}
				if (UHorizontalBoxSlot* NameSlot = Items->AddChildToHorizontalBox(MakeCell(STNames::Item(Item), 11, MigrationText)))
				{
					NameSlot->SetVerticalAlignment(VAlign_Center);
					NameSlot->SetPadding(FMargin(0.f, 0.f, 12.f, 0.f));
				}
			}
			if (Platform.Items.Num() == 0)
			{
				Items->AddChildToHorizontalBox(MakeCell(Platform.Role == ESTRole::Off ? TEXT("-") : TEXT("no item"), 11, Platform.Role == ESTRole::Off ? MigrationDim : MigrationFlag));
			}
			AddCell(PlatformLine, Items, 0.f);
			AddCell(PlatformLine, MakeCell(Platform.Confidence, 11, ConfidenceColor(Platform.Confidence)), 90.f);
			if (!Platform.Conflict.IsEmpty())
			{
				AddNote(TEXT("! ") + Platform.Conflict, MigrationFlag, Indent + 40.f);
			}
			if (!Platform.Note.IsEmpty())
			{
				AddNote(Platform.Note, MigrationDim, Indent + 40.f);
			}
		}
		if (!Row.Users.IsEmpty())
		{
			AddNote(TEXT("Used by: ") + Row.Users, MigrationDim, Indent);
		}
		AddNote(TEXT("Change a platform afterwards in its own menu."), MigrationDim, Indent);
	}
	AddDivider();
}

void USTMigrationWindow::ShowTrains(const FSTMigrationView& View)
{
	if (!View.bHasPreview)
	{
		AddNote(TEXT("Press Preview first."), MigrationDim);
		return;
	}
	AddNote(sApplyTrains ? TEXT("Ticked trains become managed: SmartTrains writes their timetables. Unticked trains keep their own.")
		: TEXT("Managed trains is switched off in the apply bar: Apply leaves every train as it is."), sApplyTrains ? MigrationDim : MigrationCheck);
	int32 Shown = 0;
	for (const FSTMigrationRow& Row : View.Rows)
	{
		if (!Row.bStation && Passes(Row))
		{
			AddTrain(Row);
			++Shown;
		}
	}
	if (Shown == 0)
	{
		AddNote(TEXT("No train fits the search and filters, or every train is managed already."), MigrationDim);
	}
}

void USTMigrationWindow::AddTrain(const FSTMigrationRow& Row)
{
	const FString Key = RowKey(Row);
	const bool bTicked = mTicked.FindRef(Key);
	UHorizontalBox* Line = AddLine(FMargin(0.f, 4.f, 0.f, 2.f));
	USTRow* Tick = MakeRow(nullptr, FText::FromString(bTicked ? TEXT("[x]") : TEXT("[  ]")), [this, Key]()
	{
		bool& Ticked = mTicked.FindOrAdd(Key);
		Ticked = !Ticked;
		bApplyArmed = false;
		ShowTab();
	});
	Tick->SetStyle(GetFont(13), FSlateColor(bTicked ? MigrationReady : MigrationDim));
	AddCell(Line, Tick, TickWidth);
	AddCell(Line, MakeCell(FString::Printf(TEXT("%s   %s"), *Key, *Row.Title), 12, MigrationText, true), 0.f);
	const bool bManaged = bTicked && sApplyTrains;
	AddCell(Line, MakeCell(bManaged ? TEXT("Will be managed") : TEXT("Keeps its timetable"), 11, bManaged ? MigrationReady : MigrationDim), 170.f);
	if (!Row.Users.IsEmpty())
	{
		AddNote(Row.Users, MigrationDim, 52.f);
	}
	if (!Row.Note.IsEmpty())
	{
		AddNote(Row.Note, MigrationCheck, 52.f);
	}
	AddDivider();
}

void USTMigrationWindow::ShowResult(const FSTMigrationView& View)
{
	if (View.Lines.Num() == 0)
	{
		AddNote(TEXT("No step run yet in this session."), MigrationDim);
		return;
	}
	for (const FString& Line : View.Lines)
	{
		AddNote(Line, MigrationText);
	}
}

#undef LOCTEXT_NAMESPACE
