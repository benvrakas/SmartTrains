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
#include "STTypes.h"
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
	// Cell widths after the status: the Network tab's items, the overview's items and the Suppliers tab.
	constexpr float ItemWidths[] = {100.f, 100.f, 80.f, 100.f, 70.f};
	constexpr float OverviewItemWidths[] = {100.f, 100.f};
	constexpr float SupplierWidths[] = {180.f, 100.f, 100.f, 90.f};
	// The Consumers tab's cells after the trains: rate, round trip, share and what its suppliers can give (the row's
	// Columns 0, 1, 2 and 4), and their widths.
	constexpr int32 ConsumerColumns[] = {0, 1, 2, 4};
	constexpr float ConsumerWidths[] = {100.f, 80.f, 60.f, 70.f};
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
		ST_LOG(Error, TEXT("Monitor window could not be created"));
		return;
	}
	Window->mController = Controller;
	Window->SetIsFocusable(true);
	Window->AddToViewport(100);
	sOpen = Window;
	UWidgetBlueprintLibrary::SetInputMode_UIOnlyEx(Controller, Window, EMouseLockMode::DoNotLock);
	Controller->SetShowMouseCursor(true);
	Window->bInputTaken = true;
	ST_LOG(Log, TEXT("Monitor window opened"));
}

void USTMonitorWindow::Close()
{
	ST_LOG(Log, TEXT("Monitor window closed"));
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
	ST_LOG(Log, TEXT("Monitor window: tab %d"), static_cast<int32>(Tab));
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
	SyncRows<FTileCard>(mTileCards, View.Tiles.Num(), [this]() { return MakeTileCard(mTiles, 22, false); });
	for (int32 Index = 0; Index < View.Tiles.Num(); ++Index)
	{
		const FSTMonitorRow& Tile = View.Tiles[Index];
		const FTileCard& Card = mTileCards[Index];
		Card.Box->SetBrush(Tile.Severity > 0 ? STStyle::Outlined(STStyle::Alert, STStyle::OrangeDeep, 1.f, 4.f) : STStyle::Rounded(STStyle::Header));
		Card.Verdict->SetText(FText::FromString(Tile.Verdict));
		Tint(Card.Verdict, Tile.Severity > 0 ? STStyle::Orange : STStyle::Text);
		Card.Title->SetText(FText::FromString(Tile.Title));
	}
}

USTMonitorWindow::FTileCard USTMonitorWindow::MakeTileCard(UHorizontalBox* Parent, int32 VerdictSize, bool bAdvice)
{
	FTileCard Card;
	UVerticalBox* Inside = MakeCard(Parent, STStyle::Header, FMargin(12.f, 8.f), FMargin(0.f), &Card.Box);
	Card.Root = Card.Box;
	SetFill(Card.Box);
	SetSlotPadding(Card.Box, FMargin(Parent->GetChildrenCount() > 1 ? 6.f : 0.f, 0.f, 0.f, 0.f));
	Card.Verdict = MakeTinted(Inside, FText::GetEmpty(), VerdictSize, STStyle::Text, true, false);
	Card.Title = MakeTinted(Inside, FText::GetEmpty(), bAdvice ? 10 : 9, bAdvice ? STStyle::Text : STStyle::Muted, false, true);
	if (bAdvice)
	{
		Card.Advice = MakeTinted(Inside, FText::GetEmpty(), 9, STStyle::Muted, false, true, FMargin(0.f, 2.f, 0.f, 0.f));
	}
	return Card;
}

void USTMonitorWindow::ShowTab(const FSTMonitorView& View)
{
	if (!bTabBuilt || mBuiltTab != sTab)
	{
		BuildTab();
	}
	switch (sTab)
	{
	case ETab::Network: FillNetwork(View); break;
	case ETab::Consumers: FillConsumers(View); break;
	case ETab::Suppliers: FillSuppliers(View); break;
	case ETab::Trains: FillTrains(View); break;
	default: FillOverview(View); break;
	}
}

void USTMonitorWindow::BuildTab()
{
	mContent->ClearChildren();
	mParts = FTabParts();
	mBuiltTab = sTab;
	bTabBuilt = true;
	// A list and the note shown while it is empty.
	auto AddList = [this](int32 Index)
	{
		mParts.Lists[Index] = MakeVBox(mContent);
		mParts.Empty[Index] = AddNote(FText::GetEmpty(), STStyle::Muted);
	};
	switch (sTab)
	{
	case ETab::Overview:
		mParts.Health = MakeHBox(mContent, FMargin(0.f, 0.f, 0.f, 4.f));
		mParts.Headings[0] = AddHeading(LOCTEXT("Bottlenecks", "Biggest bottlenecks"));
		AddList(0);
		mParts.Headings[1] = AddHeading(LOCTEXT("NeedsALook", "What needs a look"));
		AddList(1);
		mParts.Headings[2] = AddHeading(LOCTEXT("Unused", "Unused output"));
		AddList(2);
		AddNote(LOCTEXT("SeeNetwork", "The Network tab lists every item made and used on the rail network."), STStyle::Muted);
		break;
	case ETab::Network:
		mParts.Empty[0] = AddNote(LOCTEXT("MonitorNoItems", "No items on the rail network yet: give stations Supply and Demand platforms."), STStyle::Muted);
		mParts.Intro = AddNote(LOCTEXT("NetworkHow", "Every item train stations supply or demand. Made: what Supply stations' factories make. Used: what Demand stations' machines use at their run level. Only what travels by train counts."), STStyle::Muted);
		AddSortBar(ETab::Network);
		mParts.Header = AddHeader({{FText::GetEmpty(), MonitorIconSize}, {LOCTEXT("ColItem", "Item"), 0.f}, {LOCTEXT("ColStatus", "Status"), 110.f}, {LOCTEXT("ColMade", "Made"), 100.f},
			{LOCTEXT("ColUsed", "Used"), 100.f}, {LOCTEXT("ColUsedPerMade", "Used / made"), 80.f}, {LOCTEXT("ColBalance", "Balance"), 100.f},
			{LOCTEXT("ColShort", "Short"), 70.f}, {FText::GetEmpty(), 64.f}});
		mParts.Lists[0] = MakeVBox(mContent);
		break;
	case ETab::Consumers:
		AddSortBar(ETab::Consumers);
		mParts.Header = AddHeader({{LOCTEXT("ColConsumer", "Consumer"), 0.f}, {LOCTEXT("ColPattern", "Pattern"), 150.f}, {LOCTEXT("ColTrains", "Trains"), 150.f},
			{LOCTEXT("ColRate", "Car loads/min"), ConsumerWidths[0]}, {LOCTEXT("ColRoundTrip", "Round trip"), ConsumerWidths[1]}, {LOCTEXT("ColShare", "Share"), ConsumerWidths[2]},
			{LOCTEXT("ColCanGet", "Can get"), ConsumerWidths[3]}, {FText::GetEmpty(), 64.f}});
		AddList(0);
		break;
	case ETab::Suppliers:
		AddSortBar(ETab::Suppliers);
		mParts.Header = AddHeader({{FText::GetEmpty(), MonitorIconSize}, {LOCTEXT("ColSupplier", "Supplier"), 0.f}, {LOCTEXT("ColStatus", "Status"), 120.f},
			{LOCTEXT("ColItem", "Item"), SupplierWidths[0]}, {LOCTEXT("ColMakes", "Makes"), SupplierWidths[1]}, {LOCTEXT("ColTaken", "Taken"), SupplierWidths[2]},
			{LOCTEXT("ColTakenPerMade", "Taken / made"), SupplierWidths[3]}, {FText::GetEmpty(), 64.f}});
		AddList(0);
		break;
	case ETab::Trains:
		mParts.Header = AddHeader({{LOCTEXT("ColTrain", "Train"), 0.f}, {LOCTEXT("ColState", "State"), 150.f}, {LOCTEXT("ColService", "Its service"), 260.f}, {FText::GetEmpty(), 64.f}});
		AddList(0);
		break;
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

UTextBlock* USTMonitorWindow::MakeCell(int32 Size, const FLinearColor& Color, bool bWrap)
{
	return MakeTinted(nullptr, FText::GetEmpty(), Size, Color, false, bWrap);
}

void USTMonitorWindow::SetItemIcon(UImage* Icon, TSubclassOf<UFGItemDescriptor> Item)
{
	SetIcon(Icon, Item.Get());
	if (Icon && Item)
	{
		Icon->SetToolTipText(UFGItemDescriptor::GetItemName(Item));
		Icon->SetVisibility(ESlateVisibility::Visible);
	}
}

UWidget* USTMonitorWindow::AddHeader(const TArray<TPair<FText, float>>& Columns)
{
	UHorizontalBox* Line = AddLine(FMargin(10.f, 0.f, 10.f, 4.f));
	for (const TPair<FText, float>& Column : Columns)
	{
		AddCell(Line, MakeTinted(nullptr, FText::FromString(Column.Key.ToString().ToUpper()), 9, STStyle::Muted, true, false), Column.Value);
	}
	return Line;
}

UTextBlock* USTMonitorWindow::AddHeading(const FText& Text)
{
	return MakeLabel(mContent, Text, FMargin(0.f, 12.f, 0.f, 6.f));
}

UTextBlock* USTMonitorWindow::AddNote(const FText& Text, const FLinearColor& Color)
{
	return MakeTinted(mContent, Text, 11, Color, false, true, FMargin(0.f, 4.f));
}

void USTMonitorWindow::SetEmpty(int32 List, bool bEmpty, const FText& Text, const FLinearColor& Color)
{
	if (UTextBlock* Note = mParts.Empty[List])
	{
		Note->SetText(Text);
		Tint(Note, Color);
		Note->SetVisibility(bEmpty ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
}

//~ Rows

USTMonitorWindow::FRow USTMonitorWindow::MakeRowFrame(UVerticalBox* List)
{
	FRow Row;
	UVerticalBox* Inside = MakeCard(List, STStyle::Header, FMargin(10.f, 6.f), FMargin(0.f, 2.f), &Row.Card);
	Row.Root = Row.Card;
	Row.Line = MakeHBox(Inside);
	Row.Details = MakeTinted(Inside, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 6.f, 0.f, 0.f));
	Row.Details->SetVisibility(ESlateVisibility::Collapsed);
	return Row;
}

void USTMonitorWindow::AddToggle(FRow& Row)
{
	// At the row's end, as wide whether shown or not, so all rows' cells line up.
	UHorizontalBox* Tail = MakeHBox(nullptr);
	Row.Toggle = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
	Row.Toggle->SetFont(GetFont(10, true));
	Tail->AddChildToHorizontalBox(Row.Toggle);
	AddCell(Row.Line, Tail, 64.f);
}

void USTMonitorWindow::SetRowFrame(FRow& Row, uint8 Severity, const FString& Key, bool bHasDetails, const TArray<FString>& Extra)
{
	Row.Card->SetBrush(Severity > 0 ? STStyle::Outlined(Severity >= 2 ? STStyle::Alert : STStyle::Header, Severity >= 2 ? STStyle::OrangeDeep : STStyle::Line, 1.f, 4.f)
		: STStyle::Rounded(STStyle::Header));
	const bool bToggle = Row.Toggle && (bHasDetails || Extra.Num() > 0);
	const bool bOpen = bToggle && mExpanded.Contains(Key);
	if (Row.Toggle)
	{
		Row.Toggle->SetVisibility(bToggle ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		Row.Toggle->SetText(bOpen ? LOCTEXT("Less", "Less") : LOCTEXT("More", "More"));
		Row.Toggle->SetSelected(bOpen);
		// Set again only for another row: a click runs this refresh from inside the toggle's handler.
		if (Row.Key != Key || Row.bHasDetails != bHasDetails || !Row.Toggle->OnClick)
		{
			Row.Key = Key;
			Row.bHasDetails = bHasDetails;
			Row.Toggle->OnClick = [this, Key, bHasDetails]()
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
		}
	}
	TArray<FString> Lines;
	if (bOpen)
	{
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
	}
	SetLines(Row.Details, Lines);
}

USTMonitorWindow::FRow USTMonitorWindow::MakeIconRow(UVerticalBox* List, float VerdictWidth, TArrayView<const float> Widths)
{
	FRow Row = MakeRowFrame(List);
	Row.Icon = MakeIcon(nullptr, MonitorIconSize);
	AddCell(Row.Line, Row.Icon->GetParent(), MonitorIconSize);
	UVerticalBox* Name = MakeVBox(nullptr);
	Row.Title = MakeTinted(Name, FText::GetEmpty(), 12, STStyle::Text, true, true);
	Row.Sub = MakeTinted(Name, FText::GetEmpty(), 10, STStyle::Muted, false, true);
	AddCell(Row.Line, Name, 0.f);
	Row.Cells.Add(MakeCell(11, STStyle::Muted, true));
	AddCell(Row.Line, Row.Cells.Last(), VerdictWidth);
	for (const float Width : Widths)
	{
		Row.Cells.Add(MakeCell(11, STStyle::Text));
		AddCell(Row.Line, Row.Cells.Last(), Width);
	}
	AddToggle(Row);
	return Row;
}

void USTMonitorWindow::FillIconRow(FRow& Row, const FSTMonitorRow& Data, TCHAR Kind, bool bAdviceUnder)
{
	TArray<FString> Extra;
	if (!Data.Advice.IsEmpty())
	{
		Extra.Add(TEXT("What to do: ") + Data.Advice);
	}
	SetRowFrame(Row, Data.Severity, USTRemoteCallObject::MonitorKey(Kind, Data.Title), Data.bHasDetails, Extra);
	SetItemIcon(Row.Icon, Data.Item);
	Row.Title->SetText(FText::FromString(Data.Title));
	const bool bSub = bAdviceUnder && !Data.Advice.IsEmpty();
	Row.Sub->SetText(FText::FromString(bSub ? Data.Advice : FString()));
	Row.Sub->SetVisibility(bSub ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	Row.Cells[0]->SetText(FText::FromString(Data.Verdict));
	Tint(Row.Cells[0], Data.Severity > 0 ? STStyle::SeverityColor(Data.Severity) : STStyle::Muted);
	for (int32 Index = 1; Index < Row.Cells.Num(); ++Index)
	{
		Row.Cells[Index]->SetText(FText::FromString(Data.Columns.IsValidIndex(Index - 1) ? Data.Columns[Index - 1] : FString()));
	}
}

USTMonitorWindow::FRow USTMonitorWindow::MakeConsumerRow(UVerticalBox* List)
{
	FRow Row = MakeRowFrame(List);
	UVerticalBox* Name = MakeVBox(nullptr);
	Row.Title = MakeTinted(Name, FText::GetEmpty(), 12, STStyle::Text, true, true);
	Row.Sub = MakeTinted(Name, FText::GetEmpty(), 10, STStyle::Muted, false, true);
	AddCell(Row.Line, Name, 0.f);
	// The pattern: one icon per car.
	Row.Pattern = MakeHBox(nullptr);
	AddCell(Row.Line, Row.Pattern, 150.f);
	// Trains against its share: a pip per train, filled for those on the service, hollow for the share it lacks.
	UVerticalBox* Trains = MakeVBox(nullptr);
	Row.Pips = MakeHBox(Trains);
	Row.PipText = MakeTinted(Trains, FText::GetEmpty(), 9, STStyle::Muted, false, false, FMargin(0.f, 3.f, 0.f, 0.f));
	AddCell(Row.Line, Trains, 150.f);
	for (const float Width : ConsumerWidths)
	{
		Row.Cells.Add(MakeCell(11, STStyle::Text));
		AddCell(Row.Line, Row.Cells.Last(), Width);
	}
	AddToggle(Row);
	return Row;
}

void USTMonitorWindow::FillConsumerRow(FRow& Row, const FSTMonitorRow& Data)
{
	SetRowFrame(Row, Data.Severity, USTRemoteCallObject::MonitorKey(TEXT('c'), Data.Title), Data.bHasDetails, TArray<FString>());
	Row.Title->SetText(FText::FromString(Data.Title));
	Row.Sub->SetText(FText::FromString(Data.Verdict));
	Tint(Row.Sub, Data.Severity > 0 ? STStyle::SeverityColor(Data.Severity) : STStyle::Muted);
	while (Row.PatternIcons.Num() > Data.Pattern.Num())
	{
		Row.PatternIcons.Pop()->GetParent()->RemoveFromParent();
	}
	while (Row.PatternIcons.Num() < Data.Pattern.Num())
	{
		Row.PatternIcons.Add(MakeIcon(Row.Pattern, 24.f, FMargin(0.f, 0.f, 3.f, 0.f)));
	}
	for (int32 Index = 0; Index < Data.Pattern.Num(); ++Index)
	{
		SetItemIcon(Row.PatternIcons[Index], Data.Pattern[Index]);
	}
	const int32 Pips = FMath::Min(FMath::Max(Data.Trains, Data.Target), 10);
	while (Row.PipBoxes.Num() > Pips)
	{
		Row.PipBoxes.Pop()->RemoveFromParent();
	}
	while (Row.PipBoxes.Num() < Pips)
	{
		UBorder* Pip = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		USizeBox* PipSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		PipSize->SetWidthOverride(13.f);
		PipSize->SetHeightOverride(8.f);
		Pip->SetContent(PipSize);
		Row.Pips->AddChildToHorizontalBox(Pip)->SetPadding(FMargin(0.f, 0.f, 3.f, 0.f));
		Row.PipBoxes.Add(Pip);
	}
	for (int32 Index = 0; Index < Pips; ++Index)
	{
		const bool bHas = Index < Data.Trains;
		const bool bDepot = bHas && Index >= Data.Trains - Data.AtDepot;
		Row.PipBoxes[Index]->SetBrush(bHas ? STStyle::Rounded(bDepot ? STStyle::Muted : STStyle::Orange, 3.f) : STStyle::Outlined(FLinearColor::Transparent, STStyle::Muted, 1.f, 3.f));
	}
	Row.PipText->SetText(FText::FromString(Data.AtDepot > 0 ? FString::Printf(TEXT("%s · %d at depot"), *STNames::TrainCount(Data.Trains, Data.Target), Data.AtDepot)
		: STNames::TrainCount(Data.Trains, Data.Target)));
	for (int32 Index = 0; Index < Row.Cells.Num(); ++Index)
	{
		const int32 Column = ConsumerColumns[Index];
		Row.Cells[Index]->SetText(FText::FromString(Data.Columns.IsValidIndex(Column) ? Data.Columns[Column] : FString()));
	}
}

USTMonitorWindow::FRow USTMonitorWindow::MakeTrainRow(UVerticalBox* List)
{
	FRow Row = MakeRowFrame(List);
	Row.Title = MakeTinted(nullptr, FText::GetEmpty(), 12, STStyle::Text, true, true);
	AddCell(Row.Line, Row.Title, 0.f);
	Row.Cells.Add(MakeCell(11, STStyle::Good, true));
	AddCell(Row.Line, Row.Cells.Last(), 150.f);
	Row.Cells.Add(MakeCell(11, STStyle::Text, true));
	AddCell(Row.Line, Row.Cells.Last(), 260.f);
	AddToggle(Row);
	return Row;
}

void USTMonitorWindow::FillTrainRow(FRow& Row, const FSTMonitorRow& Data)
{
	SetRowFrame(Row, Data.Severity, USTRemoteCallObject::MonitorKey(TEXT('t'), Data.Title), Data.bHasDetails, TArray<FString>());
	Row.Title->SetText(FText::FromString(Data.Title));
	Row.Cells[0]->SetText(FText::FromString(Data.Verdict));
	Tint(Row.Cells[0], Data.Severity > 0 ? STStyle::SeverityColor(Data.Severity) : STStyle::Good);
	Row.Cells[1]->SetText(FText::FromString(Data.Columns.Num() > 0 ? Data.Columns[0] : FString()));
}

USTMonitorWindow::FRow USTMonitorWindow::MakeLookRow(UVerticalBox* List)
{
	FRow Row = MakeRowFrame(List);
	Row.Title = MakeTinted(nullptr, FText::GetEmpty(), 12, STStyle::Text, true, true);
	AddCell(Row.Line, Row.Title, 240.f);
	// The verdict wraps: a consumer's names its priority and cause too ("Unserved · High priority · ...").
	Row.Cells.Add(MakeCell(11, STStyle::Muted, true));
	AddCell(Row.Line, Row.Cells.Last(), 200.f);
	Row.Cells.Add(MakeCell(10, STStyle::Muted, true));
	AddCell(Row.Line, Row.Cells.Last(), 0.f);
	return Row;
}

void USTMonitorWindow::FillLookRow(FRow& Row, const FSTMonitorRow& Data)
{
	SetRowFrame(Row, Data.Severity, TEXT("look:") + Data.Title, false, TArray<FString>());
	Row.Title->SetText(FText::FromString(Data.Title));
	Row.Cells[0]->SetText(FText::FromString(Data.Verdict));
	Tint(Row.Cells[0], STStyle::SeverityColor(Data.Severity));
	Row.Cells[1]->SetText(FText::FromString(!Data.Advice.IsEmpty() ? Data.Advice : (Data.Details.Num() > 0 ? Data.Details[0] : FString())));
}

void USTMonitorWindow::FillItemRows(int32 List, const TArray<const FSTMonitorRow*>& Rows, bool bCells)
{
	UVerticalBox* Box = mParts.Lists[List];
	SyncRows<FRow>(mParts.Rows[List], Rows.Num(), [this, Box, bCells]()
	{
		return MakeIconRow(Box, 110.f, bCells ? MakeArrayView(ItemWidths) : MakeArrayView(OverviewItemWidths));
	});
	for (int32 Index = 0; Index < Rows.Num(); ++Index)
	{
		FillIconRow(mParts.Rows[List][Index], *Rows[Index], TEXT('n'), !bCells);
	}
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
	UHorizontalBox* Bar = MakeHBox(mContent, FMargin(0.f, 0.f, 0.f, 8.f));
	mParts.SortBar = Bar;
	SetVAlignCenter(MakeTinted(Bar, LOCTEXT("SortBy", "SORT"), 9, STStyle::Muted, true, false, FMargin(0.f, 0.f, 10.f, 0.f)));
	for (int32 Index = 0; Index < Choices.Num(); ++Index)
	{
		USTSegment* Segment = WidgetTree->ConstructWidget<USTSegment>(USTSegment::StaticClass());
		Segment->SetText(Choices[Index].Label);
		Segment->SetFont(GetFont(10, true));
		Segment->OnClick = [this, Tab, Index]()
		{
			sSort[static_cast<int32>(Tab)] = Index;
			ST_LOG(Log, TEXT("Monitor window: tab %d sorted by choice %d"), static_cast<int32>(Tab), Index);
			mShown.Reset();
			RefreshSoon();
		};
		Bar->AddChildToHorizontalBox(Segment);
		SetSlotPadding(Segment, FMargin(0.f, 0.f, 4.f, 0.f));
		mParts.SortSegments.Add(Segment);
	}
}

void USTMonitorWindow::SelectSort(ETab Tab)
{
	int32& Chosen = sSort[static_cast<int32>(Tab)];
	Chosen = SortChoices(Tab).IsValidIndex(Chosen) ? Chosen : 0;
	for (int32 Index = 0; Index < mParts.SortSegments.Num(); ++Index)
	{
		mParts.SortSegments[Index]->SetSelected(Index == Chosen);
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

void USTMonitorWindow::FillOverview(const FSTMonitorView& View)
{
	// Health cards: the network in a few numbers.
	SyncRows<FTileCard>(mParts.HealthCards, View.Health.Num(), [this]() { return MakeTileCard(mParts.Health, 20, true); });
	for (int32 Index = 0; Index < View.Health.Num(); ++Index)
	{
		const FSTMonitorRow& Health = View.Health[Index];
		const FTileCard& Card = mParts.HealthCards[Index];
		Card.Box->SetBrush(Health.Severity > 0 ? STStyle::Outlined(STStyle::Alert, Health.Severity >= 2 ? STStyle::OrangeDeep : STStyle::Line, 1.f, 4.f)
			: STStyle::Rounded(STStyle::Header));
		Card.Verdict->SetText(FText::FromString(Health.Verdict));
		Tint(Card.Verdict, Health.Severity > 0 ? STStyle::SeverityColor(Health.Severity) : STStyle::Text);
		Card.Title->SetText(FText::FromString(Health.Title));
		Card.Advice->SetText(FText::FromString(Health.Advice));
	}
	mParts.Health->SetVisibility(View.Health.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);

	// The biggest bottlenecks: the Network tab's first items that are short.
	TArray<const FSTMonitorRow*> Bottlenecks;
	for (const FSTMonitorRow& Row : View.Items)
	{
		if (Row.Severity >= 1 && Bottlenecks.Num() < 5)
		{
			Bottlenecks.Add(&Row);
		}
	}
	FillItemRows(0, Bottlenecks, false);
	SetEmpty(0, Bottlenecks.Num() == 0, View.Items.Num() > 0 ? LOCTEXT("NoBottlenecks", "Every item consumers use is made enough on the rail network.")
		: LOCTEXT("NoItemsYet", "No items on the rail network yet."), STStyle::Good);

	// What needs a look: unserved consumers and trains without a service.
	TArray<const FSTMonitorRow*> Look;
	for (const TArray<FSTMonitorRow>* Rows : {&View.Consumers, &View.Trains})
	{
		for (const FSTMonitorRow& Row : *Rows)
		{
			if (Row.Severity >= 1 && Look.Num() < 12)
			{
				Look.Add(&Row);
			}
		}
	}
	UVerticalBox* LookBox = mParts.Lists[1];
	SyncRows<FRow>(mParts.Rows[1], Look.Num(), [this, LookBox]() { return MakeLookRow(LookBox); });
	for (int32 Index = 0; Index < Look.Num(); ++Index)
	{
		FillLookRow(mParts.Rows[1][Index], *Look[Index]);
	}
	SetEmpty(1, Look.Num() == 0, View.Consumers.Num() > 0 ? LOCTEXT("AllServed", "Every consumer has trains on its service.")
		: LOCTEXT("NoConsumersYet", "No consumers yet. Give a station's unloading platforms the Demand role in their menus, or use /st migrate."), STStyle::Good);

	// Output nothing uses: room for a new factory.
	TArray<const FSTMonitorRow*> Unused;
	for (const FSTMonitorRow& Row : View.Items)
	{
		if (Row.Severity == 0 && (Row.Verdict == TEXT("Unused output") || Row.Verdict == TEXT("Surplus")) && Unused.Num() < 3)
		{
			Unused.Add(&Row);
		}
	}
	FillItemRows(2, Unused, false);
	mParts.Headings[2]->SetVisibility(Unused.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	SetEmpty(2, false, FText::GetEmpty(), STStyle::Muted);
}

void USTMonitorWindow::FillNetwork(const FSTMonitorView& View)
{
	const bool bAny = View.Items.Num() > 0;
	SetEmpty(0, !bAny, LOCTEXT("MonitorNoItems", "No items on the rail network yet: give stations Supply and Demand platforms."), STStyle::Muted);
	for (UWidget* Part : {static_cast<UWidget*>(mParts.Intro), mParts.SortBar, mParts.Header})
	{
		Part->SetVisibility(bAny ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	SelectSort(ETab::Network);
	FillItemRows(0, Sorted(ETab::Network, View.Items), true);
}

void USTMonitorWindow::FillConsumers(const FSTMonitorView& View)
{
	mParts.SortBar->SetVisibility(View.Consumers.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	SelectSort(ETab::Consumers);
	const TArray<const FSTMonitorRow*> Rows = Sorted(ETab::Consumers, View.Consumers);
	UVerticalBox* Box = mParts.Lists[0];
	SyncRows<FRow>(mParts.Rows[0], Rows.Num(), [this, Box]() { return MakeConsumerRow(Box); });
	for (int32 Index = 0; Index < Rows.Num(); ++Index)
	{
		FillConsumerRow(mParts.Rows[0][Index], *Rows[Index]);
	}
	SetEmpty(0, Rows.Num() == 0, LOCTEXT("NoConsumers", "No consumers yet: give a station's unloading platforms the Demand role."), STStyle::Muted);
}

void USTMonitorWindow::FillSuppliers(const FSTMonitorView& View)
{
	mParts.SortBar->SetVisibility(View.Suppliers.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	SelectSort(ETab::Suppliers);
	const TArray<const FSTMonitorRow*> Rows = Sorted(ETab::Suppliers, View.Suppliers);
	UVerticalBox* Box = mParts.Lists[0];
	SyncRows<FRow>(mParts.Rows[0], Rows.Num(), [this, Box]() { return MakeIconRow(Box, 120.f, MakeArrayView(SupplierWidths)); });
	for (int32 Index = 0; Index < Rows.Num(); ++Index)
	{
		FillIconRow(mParts.Rows[0][Index], *Rows[Index], TEXT('s'), false);
	}
	SetEmpty(0, Rows.Num() == 0, LOCTEXT("NoSuppliers", "No suppliers yet: give a station's loading platforms the Supply role."), STStyle::Muted);
}

void USTMonitorWindow::FillTrains(const FSTMonitorView& View)
{
	UVerticalBox* Box = mParts.Lists[0];
	SyncRows<FRow>(mParts.Rows[0], View.Trains.Num(), [this, Box]() { return MakeTrainRow(Box); });
	for (int32 Index = 0; Index < View.Trains.Num(); ++Index)
	{
		FillTrainRow(mParts.Rows[0][Index], View.Trains[Index]);
	}
	SetEmpty(0, View.Trains.Num() == 0, LOCTEXT("NoTrains", "No managed trains. Switch Managed on in a locomotive menu."), STStyle::Muted);
}

#undef LOCTEXT_NAMESPACE
