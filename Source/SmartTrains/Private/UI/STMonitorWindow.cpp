#include "UI/STMonitorWindow.h"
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
#include "TimerManager.h"
#include "UI/STControls.h"
#include "UI/STWidgetUtils.h"
#include "UI/STStyle.h"
#include "Engine/Texture2D.h"

#define LOCTEXT_NAMESPACE "SmartTrains"

TWeakObjectPtr<USTMonitorWindow> USTMonitorWindow::sOpen;
USTMonitorWindow::ETab USTMonitorWindow::sTab = USTMonitorWindow::ETab::Overview;
int32 USTMonitorWindow::sSort[5] = {0, 0, 0, 0, 0};

namespace
{
	constexpr float MonitorWidth = 1100.f;
	constexpr float MonitorMaxHeight = 820.f;
	constexpr float MonitorIconSize = 28.f;
	// Wait after the command before taking the input, so the closing chat doesn't take it back. [s]
	constexpr float MonitorOpenDelay = 0.2f;

	FString Signature(const FSTMonitorView& View)
	{
		FString Text = FString::Join(View.Summary, TEXT("|"));
		for (const TArray<FSTMonitorRow>* Rows : {&View.Tiles, &View.Health, &View.Consumers, &View.Suppliers, &View.Trains, &View.Items})
		{
			for (const FSTMonitorRow& Row : *Rows)
			{
				Text += Row.Title + Row.Verdict + Row.Advice + FString::Join(Row.Columns, TEXT("|")) + FString::Join(Row.Details, TEXT("|"))
					+ FString::Printf(TEXT("%d/%d/%d"), Row.Trains, Row.Target, Row.AtDepot);
			}
		}
		return Text;
	}

	int32 CountProblems(const TArray<FSTMonitorRow>& Rows, uint8 AtLeast)
	{
		int32 Count = 0;
		for (const FSTMonitorRow& Row : Rows)
		{
			Count += Row.Severity >= AtLeast ? 1 : 0;
		}
		return Count;
	}
}

//~ Opening and closing

void USTMonitorWindow::Open(APlayerController* Controller)
{
	if (!Controller || !Controller->IsLocalController() || IsRunningDedicatedServer())
	{
		return;
	}
	if (USTMonitorWindow* Existing = sOpen.Get(); Existing && Existing->IsInViewport())
	{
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
	}), MonitorOpenDelay, false);
}

void USTMonitorWindow::Create(APlayerController* Controller)
{
	if (sOpen.IsValid() && sOpen->IsInViewport())
	{
		return;
	}
	USTMonitorWindow* Window = CreateWidget<USTMonitorWindow>(Controller, USTMonitorWindow::StaticClass());
	if (!Window)
	{
		UE_LOG(LogSmartTrains, Error, TEXT("Monitor window could not be created"));
		return;
	}
	Window->mController = Controller;
	Window->SetIsFocusable(true);
	Window->AddToViewport(100);
	sOpen = Window;
	UWidgetBlueprintLibrary::SetInputMode_UIOnlyEx(Controller, Window, EMouseLockMode::DoNotLock);
	Controller->SetShowMouseCursor(true);
	Window->bInputTaken = true;
	UE_LOG(LogSmartTrains, Log, TEXT("Monitor window opened"));
}

void USTMonitorWindow::Close()
{
	UE_LOG(LogSmartTrains, Log, TEXT("Monitor window closed"));
	RemoveFromParent();
}

void USTMonitorWindow::RestoreGameInput()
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

void USTMonitorWindow::OnHidden()
{
	RestoreGameInput();
	if (sOpen.Get() == this)
	{
		sOpen.Reset();
	}
}

FReply USTMonitorWindow::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape)
	{
		Close();
		return FReply::Handled();
	}
	return Super::NativeOnKeyDown(InGeometry, InKeyEvent);
}

//~ Frame and tabs

UWidget* USTMonitorWindow::WrapRoot(UVerticalBox* Root)
{
	UOverlay* Screen = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
	// Dims the game and catches clicks beside the window, so the window keeps the keyboard focus.
	UBorder* Dim = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	Dim->SetBrushColor(FLinearColor(0.f, 0.f, 0.f, 0.5f));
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
	Size->SetWidthOverride(MonitorWidth);
	Size->SetMaxDesiredHeight(MonitorMaxHeight);
	Size->AddChild(Root);
	Frame->SetContent(Size);
	if (UOverlaySlot* FrameSlot = Screen->AddChildToOverlay(Frame))
	{
		FrameSlot->SetHorizontalAlignment(HAlign_Center);
		FrameSlot->SetVerticalAlignment(VAlign_Center);
	}
	return Screen;
}

void USTMonitorWindow::BuildContent(UVerticalBox* Root)
{
	UHorizontalBox* Title = MakeTitleBar(Root, LOCTEXT("MonitorHeading", "Monitor"), 30.f);
	mWindowText = MakeTinted(Title, LOCTEXT("MonitorWaiting", "Asking the server..."), 10, STStyle::Muted, false, false, FMargin(12.f, 0.f, 12.f, 0.f));
	SetVAlignCenter(mWindowText);
	USTButton* CloseButton = MakeButton(Title, LOCTEXT("Close", "Close"), [this]() { Close(); }, FMargin(0.f));
	CloseButton->SetFixedWidth(120.f);
	SetVAlignCenter(CloseButton);

	// Tiles, the same on every tab.
	mTiles = MakeHBox(Root, FMargin(0.f, 2.f, 0.f, 8.f));

	// Tab bar: a segment per tab.
	UHorizontalBox* Bar = MakeHBox(Root, FMargin(0.f, 0.f, 0.f, 8.f));
	const TArray<TPair<ETab, FText>> Tabs = {
		{ETab::Overview, LOCTEXT("TabOverview", "Overview")},
		{ETab::Network, LOCTEXT("TabNetwork", "Network")},
		{ETab::Consumers, LOCTEXT("TabConsumers", "Consumers")},
		{ETab::Suppliers, LOCTEXT("TabSuppliers", "Suppliers")},
		{ETab::Trains, LOCTEXT("TabTrains", "Trains")},
	};
	mTabs.Reset();
	for (const TPair<ETab, FText>& Tab : Tabs)
	{
		const ETab Which = Tab.Key;
		USTSegment* Segment = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
		Segment->SetText(Tab.Value);
		Segment->SetFont(GetFont(12, true));
		Segment->OnClick = [this, Which]() { SelectTab(Which); };
		Bar->AddChildToHorizontalBox(Segment);
		SetFill(Segment);
		SetSlotPadding(Segment, FMargin(mTabs.Num() > 0 ? 4.f : 0.f, 0.f, 0.f, 0.f));
		mTabs.Add(Segment);
	}

	UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
	mContent = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Scroll->AddChild(mContent);
	if (UVerticalBoxSlot* ScrollSlot = Root->AddChildToVerticalBox(Scroll))
	{
		ScrollSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}
	MakeTinted(mContent, LOCTEXT("MonitorLoading", "Asking the server..."), 11, STStyle::Muted);
}

void USTMonitorWindow::SelectTab(ETab Tab)
{
	sTab = Tab;
	UE_LOG(LogSmartTrains, Log, TEXT("Monitor window: tab %d"), static_cast<int32>(Tab));
	if (const USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this))
	{
		const FSTMonitorView& View = RCO->GetMonitorView();
		UpdateTabs(View);
		if (View.Tiles.Num() > 0)
		{
			mShownTab = sTab;
			ShowTab(View);
		}
	}
}

void USTMonitorWindow::UpdateTabs(const FSTMonitorView& View)
{
	const TArray<int32> Counts = {
		CountProblems(View.Consumers, 2) + CountProblems(View.Trains, 1),
		CountProblems(View.Items, 1),
		CountProblems(View.Consumers, 1),
		CountProblems(View.Suppliers, 1),
		CountProblems(View.Trains, 1),
	};
	const TArray<FText> Names = {LOCTEXT("TabOverview", "Overview"), LOCTEXT("TabNetwork", "Network"), LOCTEXT("TabConsumers", "Consumers"),
		LOCTEXT("TabSuppliers", "Suppliers"), LOCTEXT("TabTrains", "Trains")};
	for (int32 Index = 0; Index < mTabs.Num(); ++Index)
	{
		// Each tab counts its rows that need a look.
		mTabs[Index]->SetText(Counts[Index] > 0 && Index > 0 ? FText::Format(LOCTEXT("TabCount", "{0}  ·  {1}"), Names[Index], FText::AsNumber(Counts[Index])) : Names[Index]);
		mTabs[Index]->SetSelected(static_cast<int32>(sTab) == Index);
	}
}

//~ Data

void USTMonitorWindow::RequestView(USTRemoteCallObject* RCO)
{
	RCO->Server_RequestMonitor(RCO->GetMonitorHash(), RCO->GetMonitorReceivedSerial());
	for (const FString& Key : mExpanded)
	{
		RCO->Server_RequestMonitorDetails(Key, RCO->GetMonitorDetailsHash(Key));
	}
}

FString USTMonitorWindow::OpenDetailsSignature(const USTRemoteCallObject* RCO) const
{
	FString Text;
	for (const FString& Key : mExpanded)
	{
		const TArray<FString>* Details = RCO->GetMonitorDetails(Key);
		Text += Key + (Details ? FString::Join(*Details, TEXT("|")) : FString(TEXT("?")));
	}
	return Text;
}

void USTMonitorWindow::Refresh(USTRemoteCallObject* RCO)
{
	const FSTMonitorView& View = RCO->GetMonitorView();
	if (View.Tiles.Num() == 0)
	{
		return;
	}
	FString Shown = Signature(View) + OpenDetailsSignature(RCO);
	if (Shown == mShown && mShownTab == sTab)
	{
		return;
	}
	mShown = MoveTemp(Shown);
	mShownTab = sTab;
	mWindowText->SetText(LOCTEXT("MonitorWindow", "The service plan as last worked out, updated every few seconds"));
	UpdateTabs(View);
	ShowTiles(View);
	ShowTab(View);
}

void USTMonitorWindow::ShowTiles(const FSTMonitorView& View)
{
	mTiles->ClearChildren();
	for (const FSTMonitorRow& Tile : View.Tiles)
	{
		UBorder* Box = nullptr;
		UVerticalBox* Inside = MakeCard(mTiles, Tile.Severity > 0 ? STStyle::Alert : STStyle::Header, FMargin(12.f, 8.f), FMargin(0.f), &Box);
		if (Tile.Severity > 0)
		{
			Box->SetBrush(STStyle::Outlined(STStyle::Alert, STStyle::OrangeDeep, 1.f, 4.f));
		}
		SetFill(Box);
		SetSlotPadding(Box, FMargin(mTiles->GetChildrenCount() > 1 ? 6.f : 0.f, 0.f, 0.f, 0.f));
		MakeTinted(Inside, FText::FromString(Tile.Verdict), 22, Tile.Severity > 0 ? STStyle::Orange : STStyle::Text, true, false);
		MakeTinted(Inside, FText::FromString(Tile.Title), 9, STStyle::Muted, false, true);
	}
}

void USTMonitorWindow::ShowTab(const FSTMonitorView& View)
{
	mContent->ClearChildren();
	switch (sTab)
	{
	case ETab::Network: ShowNetwork(View); break;
	case ETab::Consumers: ShowConsumers(View); break;
	case ETab::Suppliers: ShowSuppliers(View); break;
	case ETab::Trains: ShowTrains(View); break;
	default: ShowOverview(View); break;
	}
}

//~ Table pieces

UHorizontalBox* USTMonitorWindow::AddLine(const FMargin& Spacing)
{
	UHorizontalBox* Line = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	mContent->AddChildToVerticalBox(Line)->SetPadding(Spacing);
	return Line;
}

void USTMonitorWindow::AddCell(UHorizontalBox* Line, UWidget* Cell, float Width)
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
		CellSlot->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
		if (Width <= 0.f)
		{
			CellSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		}
	}
}

UTextBlock* USTMonitorWindow::MakeCell(const FString& Text, int32 Size, const FLinearColor& Color, bool bWrap)
{
	return MakeTinted(nullptr, FText::FromString(Text), Size, Color, false, bWrap);
}

UWidget* USTMonitorWindow::MakeItemIcon(TSubclassOf<UFGItemDescriptor> Item, float Size)
{
	USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Box->SetWidthOverride(Size);
	Box->SetHeightOverride(Size);
	if (UTexture2D* Texture = Item ? UFGItemDescriptor::GetSmallIcon(Item) : nullptr)
	{
		UImage* Icon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
		Icon->SetBrushFromTexture(Texture);
		Icon->SetToolTipText(UFGItemDescriptor::GetItemName(Item));
		Box->AddChild(Icon);
	}
	return Box;
}

void USTMonitorWindow::AddHeader(const TArray<TPair<FText, float>>& Columns)
{
	UHorizontalBox* Line = AddLine(FMargin(10.f, 0.f, 10.f, 4.f));
	for (const TPair<FText, float>& Column : Columns)
	{
		AddCell(Line, MakeTinted(nullptr, FText::FromString(Column.Key.ToString().ToUpper()), 9, STStyle::Muted, true, false), Column.Value);
	}
}

void USTMonitorWindow::AddDivider()
{
}

void USTMonitorWindow::AddHeading(const FText& Text)
{
	MakeLabel(mContent, Text, FMargin(0.f, 12.f, 0.f, 6.f));
}

void USTMonitorWindow::AddDetails(const TArray<FString>& Lines, float Indent)
{
	if (Lines.Num() == 0)
	{
		return;
	}
	UTextBlock* Text = MakeTinted(mContent, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(Indent, 0.f, 8.f, 4.f));
	SetLines(Text, Lines);
}

void USTMonitorWindow::AddNote(const FText& Text, const FLinearColor& Color)
{
	MakeTinted(mContent, Text, 11, Color, false, true, FMargin(0.f, 4.f));
}

UHorizontalBox* USTMonitorWindow::AddRowCard(uint8 Severity, const FString& Key, bool bHasDetails, const TArray<FString>& Extra)
{
	UBorder* Card = nullptr;
	UVerticalBox* Inside = MakeCard(mContent, Severity >= 2 ? STStyle::Alert : STStyle::Header, FMargin(10.f, 6.f), FMargin(0.f, 2.f), &Card);
	if (Severity > 0)
	{
		Card->SetBrush(STStyle::Outlined(Severity >= 2 ? STStyle::Alert : STStyle::Header, Severity >= 2 ? STStyle::OrangeDeep : STStyle::Line, 1.f, 4.f));
	}
	UHorizontalBox* Line = MakeHBox(Inside);
	const bool bOpen = mExpanded.Contains(Key);
	if (bHasDetails || Extra.Num() > 0)
	{
		// The details stay closed until asked for: a toggle at the row's end.
		UHorizontalBox* Tail = MakeHBox(nullptr);
		USTSegment* Toggle = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
		Toggle->SetText(bOpen ? LOCTEXT("Less", "Less") : LOCTEXT("More", "More"));
		Toggle->SetFont(GetFont(10, true));
		Toggle->SetSelected(bOpen);
		Toggle->OnClick = [this, Key, bHasDetails]()
		{
			if (mExpanded.Remove(Key) == 0)
			{
				mExpanded.Add(Key);
				USTRemoteCallObject* RCO = bHasDetails ? USTRemoteCallObject::GetLocal(this) : nullptr;
				if (RCO)
				{
					RCO->Server_RequestMonitorDetails(Key, RCO->GetMonitorDetailsHash(Key));
				}
			}
			mShown.Reset();
			RefreshSoon();
		};
		Tail->AddChildToHorizontalBox(Toggle);
		if (bOpen)
		{
			TArray<FString> Lines;
			if (bHasDetails)
			{
				const USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
				const TArray<FString>* Details = RCO ? RCO->GetMonitorDetails(Key) : nullptr;
				Lines = Details ? *Details : TArray<FString>({TEXT("Asking the server...")});
			}
			for (const FString& Each : Extra)
			{
				Lines.AddUnique(Each);
			}
			UTextBlock* Text = MakeTinted(Inside, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 6.f, 0.f, 0.f));
			SetLines(Text, Lines);
		}
		// Added last by the caller's cells; kept here to place after them.
		mPendingToggle = Tail;
	}
	else
	{
		mPendingToggle = nullptr;
	}
	return Line;
}

void USTMonitorWindow::AddRow(const FSTMonitorRow& Row, bool bIcon, const TArray<float>& Widths, float TitleWidth, float VerdictWidth)
{
	TArray<FString> Extra;
	if (!Row.Advice.IsEmpty())
	{
		Extra.Add(TEXT("What to do: ") + Row.Advice);
	}
	UHorizontalBox* Line = AddRowCard(Row.Severity, USTRemoteCallObject::MonitorKey(TEXT('s'), Row.Title), Row.bHasDetails, Extra);
	if (bIcon)
	{
		AddCell(Line, MakeItemIcon(Row.Item, MonitorIconSize), MonitorIconSize);
	}
	AddCell(Line, MakeTinted(nullptr, FText::FromString(Row.Title), 12, STStyle::Text, true, true), TitleWidth);
	AddCell(Line, MakeCell(Row.Verdict, 11, Row.Severity > 0 ? STStyle::SeverityColor(Row.Severity) : STStyle::Muted), VerdictWidth);
	for (int32 Index = 0; Index < Widths.Num(); ++Index)
	{
		AddCell(Line, MakeCell(Row.Columns.IsValidIndex(Index) ? Row.Columns[Index] : FString(), 11, STStyle::Text), Widths[Index]);
	}
	FinishRow(Line);
}

void USTMonitorWindow::FinishRow(UHorizontalBox* Line)
{
	AddCell(Line, mPendingToggle ? static_cast<UWidget*>(mPendingToggle) : WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass()), 64.f);
	mPendingToggle = nullptr;
}

//~ Tabs

TArray<USTMonitorWindow::FSortChoice> USTMonitorWindow::SortChoices(ETab Tab) const
{
	switch (Tab)
	{
	case ETab::Network:
		return {{LOCTEXT("SortBottleneck", "Biggest bottleneck"), ESort::Default}, {LOCTEXT("SortShortfall", "Biggest shortfall"), ESort::Low, 3},
			{LOCTEXT("SortSurplus", "Most unused"), ESort::High, 3}, {LOCTEXT("SortName", "Name"), ESort::Name}};
	case ETab::Consumers:
		return {{LOCTEXT("SortLeastSupplied", "Least supplied"), ESort::Imbalance, 4}, {LOCTEXT("SortStatus", "Needs a look first"), ESort::Default},
			{LOCTEXT("SortMostTrains", "Most trains"), ESort::High, 3}, {LOCTEXT("SortBiggestShare", "Biggest share"), ESort::High, 2},
			{LOCTEXT("SortName", "Name"), ESort::Name}};
	case ETab::Suppliers:
		return {{LOCTEXT("SortImbalance", "Most out of balance"), ESort::Imbalance, 3}, {LOCTEXT("SortOverdrawn", "Most over-drawn"), ESort::High, 3},
			{LOCTEXT("SortLeastUsed", "Least used"), ESort::Low, 3}, {LOCTEXT("SortStatus", "Needs a look first"), ESort::Default},
			{LOCTEXT("SortName", "Name"), ESort::Name}};
	default:
		return {};
	}
}

void USTMonitorWindow::AddSortBar(ETab Tab)
{
	const TArray<FSortChoice> Choices = SortChoices(Tab);
	int32& Chosen = sSort[static_cast<int32>(Tab)];
	Chosen = Choices.IsValidIndex(Chosen) ? Chosen : 0;
	UHorizontalBox* Bar = MakeHBox(mContent, FMargin(0.f, 0.f, 0.f, 8.f));
	SetVAlignCenter(MakeTinted(Bar, LOCTEXT("SortBy", "SORT"), 9, STStyle::Muted, true, false, FMargin(0.f, 0.f, 10.f, 0.f)));
	for (int32 Index = 0; Index < Choices.Num(); ++Index)
	{
		USTSegment* Segment = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
		Segment->SetText(Choices[Index].Label);
		Segment->SetFont(GetFont(10, true));
		Segment->SetSelected(Index == Chosen);
		Segment->OnClick = [this, Tab, Index]()
		{
			sSort[static_cast<int32>(Tab)] = Index;
			UE_LOG(LogSmartTrains, Log, TEXT("Monitor window: tab %d sorted by choice %d"), static_cast<int32>(Tab), Index);
			mShown.Reset();
			RefreshSoon();
		};
		Bar->AddChildToHorizontalBox(Segment);
		SetSlotPadding(Segment, FMargin(0.f, 0.f, 4.f, 0.f));
	}
}

TArray<const FSTMonitorRow*> USTMonitorWindow::Sorted(ETab Tab, const TArray<FSTMonitorRow>& Rows) const
{
	TArray<const FSTMonitorRow*> Order;
	for (const FSTMonitorRow& Row : Rows)
	{
		Order.Add(&Row);
	}
	const TArray<FSortChoice> Choices = SortChoices(Tab);
	const int32 Chosen = sSort[static_cast<int32>(Tab)];
	if (!Choices.IsValidIndex(Chosen) || Choices[Chosen].Sort == ESort::Default)
	{
		return Order;
	}
	const FSortChoice Choice = Choices[Chosen];
	// A row's number for the choice; rows without one go last.
	auto Key = [&Choice](const FSTMonitorRow& Row, bool& bHas) -> double
	{
		const float Value = Row.Values.IsValidIndex(Choice.Column) ? Row.Values[Choice.Column] : -FLT_MAX;
		bHas = Value > -FLT_MAX;
		if (!bHas)
		{
			return 0.0;
		}
		switch (Choice.Sort)
		{
		case ESort::Imbalance: return Value <= 0.f ? DBL_MAX : FMath::Abs(FMath::Loge(static_cast<double>(Value)));
		case ESort::Low: return -static_cast<double>(Value);
		default: return Value;
		}
	};
	Order.StableSort([&Choice, &Key](const FSTMonitorRow& A, const FSTMonitorRow& B)
	{
		if (Choice.Sort == ESort::Name)
		{
			return A.Title < B.Title;
		}
		bool bHasA = false;
		bool bHasB = false;
		const double KeyA = Key(A, bHasA);
		const double KeyB = Key(B, bHasB);
		if (bHasA != bHasB)
		{
			return bHasA;
		}
		return KeyA > KeyB;
	});
	return Order;
}

void USTMonitorWindow::AddItemRow(const FSTMonitorRow& Row, bool bCells)
{
	TArray<FString> Extra;
	if (!Row.Advice.IsEmpty())
	{
		Extra.Add(TEXT("What to do: ") + Row.Advice);
	}
	UHorizontalBox* Line = AddRowCard(Row.Severity, USTRemoteCallObject::MonitorKey(TEXT('n'), Row.Title), Row.bHasDetails, Extra);
	AddCell(Line, MakeItemIcon(Row.Item, MonitorIconSize), MonitorIconSize);
	UVerticalBox* Name = MakeVBox(nullptr);
	MakeTinted(Name, FText::FromString(Row.Title), 12, STStyle::Text, true, true);
	if (!bCells && !Row.Advice.IsEmpty())
	{
		MakeTinted(Name, FText::FromString(Row.Advice), 10, STStyle::Muted, false, true);
	}
	AddCell(Line, Name, 0.f);
	AddCell(Line, MakeCell(Row.Verdict, 11, Row.Severity > 0 ? STStyle::SeverityColor(Row.Severity) : STStyle::Muted), 110.f);
	const TArray<float> Widths = bCells ? TArray<float>({100.f, 100.f, 80.f, 100.f, 70.f}) : TArray<float>({100.f, 100.f});
	for (int32 Index = 0; Index < Widths.Num(); ++Index)
	{
		AddCell(Line, MakeCell(Row.Columns.IsValidIndex(Index) ? Row.Columns[Index] : FString(), 11, STStyle::Text), Widths[Index]);
	}
	FinishRow(Line);
}

void USTMonitorWindow::ShowOverview(const FSTMonitorView& View)
{
	// Health cards: the network in a few numbers.
	if (View.Health.Num() > 0)
	{
		UHorizontalBox* Cards = MakeHBox(mContent, FMargin(0.f, 0.f, 0.f, 4.f));
		for (const FSTMonitorRow& Card : View.Health)
		{
			UBorder* Box = nullptr;
			UVerticalBox* Inside = MakeCard(Cards, Card.Severity > 0 ? STStyle::Alert : STStyle::Header, FMargin(12.f, 8.f), FMargin(0.f), &Box);
			if (Card.Severity > 0)
			{
				Box->SetBrush(STStyle::Outlined(STStyle::Alert, Card.Severity >= 2 ? STStyle::OrangeDeep : STStyle::Line, 1.f, 4.f));
			}
			SetFill(Box);
			SetSlotPadding(Box, FMargin(Cards->GetChildrenCount() > 1 ? 6.f : 0.f, 0.f, 0.f, 0.f));
			MakeTinted(Inside, FText::FromString(Card.Verdict), 20, Card.Severity > 0 ? STStyle::SeverityColor(Card.Severity) : STStyle::Text, true, false);
			MakeTinted(Inside, FText::FromString(Card.Title), 10, STStyle::Text, false, true);
			MakeTinted(Inside, FText::FromString(Card.Advice), 9, STStyle::Muted, false, true, FMargin(0.f, 2.f, 0.f, 0.f));
		}
	}

	// The biggest bottlenecks: the Network tab's first items that are short.
	AddHeading(LOCTEXT("Bottlenecks", "Biggest bottlenecks"));
	int32 Shown = 0;
	for (const FSTMonitorRow& Row : View.Items)
	{
		if (Row.Severity >= 1 && Shown < 5)
		{
			++Shown;
			AddItemRow(Row, false);
		}
	}
	if (Shown == 0)
	{
		AddNote(View.Items.Num() > 0 ? LOCTEXT("NoBottlenecks", "Every item consumers use is made enough on the rail network.")
			: LOCTEXT("NoItemsYet", "No items on the rail network yet."), STStyle::Good);
	}

	// What needs a look: unserved consumers and trains without a service.
	AddHeading(LOCTEXT("NeedsALook", "What needs a look"));
	Shown = 0;
	for (const TArray<FSTMonitorRow>* Rows : {&View.Consumers, &View.Trains})
	{
		for (const FSTMonitorRow& Row : *Rows)
		{
			if (Row.Severity < 1 || Shown >= 12)
			{
				continue;
			}
			++Shown;
			UHorizontalBox* Line = AddRowCard(Row.Severity, TEXT("look:") + Row.Title, false);
			AddCell(Line, MakeTinted(nullptr, FText::FromString(Row.Title), 12, STStyle::Text, true, true), 300.f);
			AddCell(Line, MakeCell(Row.Verdict, 11, STStyle::SeverityColor(Row.Severity)), 120.f);
			AddCell(Line, MakeCell(!Row.Advice.IsEmpty() ? Row.Advice : (Row.Details.Num() > 0 ? Row.Details[0] : FString()), 10, STStyle::Muted, true), 0.f);
		}
	}
	if (Shown == 0)
	{
		AddNote(View.Consumers.Num() > 0 ? LOCTEXT("AllServed", "Every consumer has trains on its service.")
			: LOCTEXT("NoConsumersYet", "No consumers yet. Give a station's unloading platforms the Demand role in their menus, or use /st migrate."), STStyle::Good);
	}

	// Output nothing uses: room for a new factory.
	Shown = 0;
	for (const FSTMonitorRow& Row : View.Items)
	{
		if (Row.Severity == 0 && (Row.Verdict == TEXT("Unused output") || Row.Verdict == TEXT("Surplus")) && Shown < 3)
		{
			if (Shown == 0)
			{
				AddHeading(LOCTEXT("Unused", "Unused output"));
			}
			++Shown;
			AddItemRow(Row, false);
		}
	}
	AddNote(LOCTEXT("SeeNetwork", "The Network tab lists every item made and used on the rail network."), STStyle::Muted);
}

void USTMonitorWindow::ShowNetwork(const FSTMonitorView& View)
{
	if (View.Items.Num() == 0)
	{
		AddNote(LOCTEXT("NoItems", "No items on the rail network yet: give stations Supply and Demand platforms."), STStyle::Muted);
		return;
	}
	AddNote(LOCTEXT("NetworkHow", "Every item train stations supply or demand. Made: what Supply stations' factories make. Used: what Demand stations' machines use at their run level. Only what travels by train counts."), STStyle::Muted);
	AddSortBar(ETab::Network);
	AddHeader({{FText::GetEmpty(), MonitorIconSize}, {LOCTEXT("ColItem", "Item"), 0.f}, {LOCTEXT("ColStatus", "Status"), 110.f}, {LOCTEXT("ColMade", "Made"), 100.f},
		{LOCTEXT("ColUsed", "Used"), 100.f}, {LOCTEXT("ColUsedPerMade", "Used / made"), 80.f}, {LOCTEXT("ColBalance", "Balance"), 100.f},
		{LOCTEXT("ColShort", "Short"), 70.f}, {FText::GetEmpty(), 64.f}});
	for (const FSTMonitorRow* Row : Sorted(ETab::Network, View.Items))
	{
		AddItemRow(*Row, true);
	}
}

void USTMonitorWindow::ShowConsumers(const FSTMonitorView& View)
{
	if (View.Consumers.Num() > 0)
	{
		AddSortBar(ETab::Consumers);
	}
	// Columns shown after the trains: rate, round trip, share, and (index 4) what its suppliers can give.
	const TArray<int32> Shown = {0, 1, 2, 4};
	const TArray<float> Widths = {100.f, 80.f, 60.f, 70.f};
	AddHeader({{LOCTEXT("ColConsumer", "Consumer"), 0.f}, {LOCTEXT("ColPattern", "Pattern"), 150.f}, {LOCTEXT("ColTrains", "Trains"), 150.f},
		{LOCTEXT("ColRate", "Car loads/min"), Widths[0]}, {LOCTEXT("ColRoundTrip", "Round trip"), Widths[1]}, {LOCTEXT("ColShare", "Share"), Widths[2]},
		{LOCTEXT("ColCanGet", "Can get"), Widths[3]}, {FText::GetEmpty(), 64.f}});
	for (const FSTMonitorRow* Each : Sorted(ETab::Consumers, View.Consumers))
	{
		const FSTMonitorRow& Row = *Each;
		UHorizontalBox* Line = AddRowCard(Row.Severity, USTRemoteCallObject::MonitorKey(TEXT('c'), Row.Title), Row.bHasDetails);
		UVerticalBox* Name = MakeVBox(nullptr);
		MakeTinted(Name, FText::FromString(Row.Title), 12, STStyle::Text, true, true);
		MakeTinted(Name, FText::FromString(Row.Verdict), 10, Row.Severity > 0 ? STStyle::SeverityColor(Row.Severity) : STStyle::Muted, false, true);
		AddCell(Line, Name, 0.f);
		// The pattern: one icon per car.
		UHorizontalBox* Pattern = MakeHBox(nullptr);
		for (const TSubclassOf<UFGItemDescriptor>& Item : Row.Pattern)
		{
			Pattern->AddChildToHorizontalBox(MakeItemIcon(Item, 24.f))->SetPadding(FMargin(0.f, 0.f, 3.f, 0.f));
		}
		AddCell(Line, Pattern, 150.f);
		// Trains against its share: a pip per train, filled for those on the service, hollow for the share it lacks.
		UVerticalBox* Trains = MakeVBox(nullptr);
		UHorizontalBox* Pips = MakeHBox(Trains);
		const int32 Count = FMath::Min(FMath::Max(Row.Trains, Row.Target), 10);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const bool bHas = Index < Row.Trains;
			const bool bDepot = bHas && Index >= Row.Trains - Row.AtDepot;
			UBorder* Pip = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			Pip->SetBrush(bHas ? STStyle::Rounded(bDepot ? STStyle::Muted : STStyle::Orange, 3.f) : STStyle::Outlined(FLinearColor::Transparent, STStyle::Muted, 1.f, 3.f));
			USizeBox* PipSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			PipSize->SetWidthOverride(13.f);
			PipSize->SetHeightOverride(8.f);
			Pip->SetContent(PipSize);
			Pips->AddChildToHorizontalBox(Pip)->SetPadding(FMargin(0.f, 0.f, 3.f, 0.f));
		}
		MakeTinted(Trains, FText::FromString(Row.AtDepot > 0 ? FString::Printf(TEXT("%d of %d · %d at depot"), Row.Trains, Row.Target, Row.AtDepot)
			: FString::Printf(TEXT("%d of %d"), Row.Trains, Row.Target)), 9, STStyle::Muted, false, false, FMargin(0.f, 3.f, 0.f, 0.f));
		AddCell(Line, Trains, 150.f);
		for (int32 Index = 0; Index < Widths.Num(); ++Index)
		{
			AddCell(Line, MakeCell(Row.Columns.IsValidIndex(Shown[Index]) ? Row.Columns[Shown[Index]] : FString(), 11, STStyle::Text), Widths[Index]);
		}
		FinishRow(Line);
	}
	if (View.Consumers.Num() == 0)
	{
		AddNote(LOCTEXT("NoConsumers", "No consumers yet: give a station's unloading platforms the Demand role."), STStyle::Muted);
	}
}

void USTMonitorWindow::ShowSuppliers(const FSTMonitorView& View)
{
	if (View.Suppliers.Num() > 0)
	{
		AddSortBar(ETab::Suppliers);
	}
	const TArray<float> Widths = {180.f, 100.f, 100.f, 90.f};
	AddHeader({{FText::GetEmpty(), MonitorIconSize}, {LOCTEXT("ColSupplier", "Supplier"), 0.f}, {LOCTEXT("ColStatus", "Status"), 120.f},
		{LOCTEXT("ColItem", "Item"), Widths[0]}, {LOCTEXT("ColMakes", "Makes"), Widths[1]}, {LOCTEXT("ColTaken", "Taken"), Widths[2]},
		{LOCTEXT("ColTakenPerMade", "Taken / made"), Widths[3]}, {FText::GetEmpty(), 64.f}});
	for (const FSTMonitorRow* Row : Sorted(ETab::Suppliers, View.Suppliers))
	{
		AddRow(*Row, true, Widths, 0.f, 120.f);
	}
	if (View.Suppliers.Num() == 0)
	{
		AddNote(LOCTEXT("NoSuppliers", "No suppliers yet: give a station's loading platforms the Supply role."), STStyle::Muted);
	}
}

void USTMonitorWindow::ShowTrains(const FSTMonitorView& View)
{
	AddHeader({{LOCTEXT("ColTrain", "Train"), 0.f}, {LOCTEXT("ColState", "State"), 150.f}, {LOCTEXT("ColService", "Its service"), 260.f}, {FText::GetEmpty(), 64.f}});
	for (const FSTMonitorRow& Row : View.Trains)
	{
		UHorizontalBox* Line = AddRowCard(Row.Severity, USTRemoteCallObject::MonitorKey(TEXT('t'), Row.Title), Row.bHasDetails);
		AddCell(Line, MakeTinted(nullptr, FText::FromString(Row.Title), 12, STStyle::Text, true, true), 0.f);
		AddCell(Line, MakeCell(Row.Verdict, 11, Row.Severity > 0 ? STStyle::SeverityColor(Row.Severity) : STStyle::Good), 150.f);
		AddCell(Line, MakeCell(Row.Columns.Num() > 0 ? Row.Columns[0] : FString(), 11, STStyle::Text, true), 260.f);
		FinishRow(Line);
	}
	if (View.Trains.Num() == 0)
	{
		AddNote(LOCTEXT("NoTrains", "No managed trains. Switch Managed on in a locomotive menu."), STStyle::Muted);
	}
}

#undef LOCTEXT_NAMESPACE
