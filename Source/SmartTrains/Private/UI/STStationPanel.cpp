#include "UI/STStationPanel.h"
#include "Blueprint/WidgetTree.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "FGTrainStationIdentifier.h"
#include "SmartTrains.h"
#include "STLayout.h"
#include "STRemoteCallObject.h"
#include "UI/STControls.h"
#include "UI/STStyle.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"
#include "Components/WrapBox.h"
#include "UI/STWidgetUtils.h"
#include "UI/STStationTab.h"
#include "Components/Button.h"
#include "Components/PanelWidget.h"
#include "Components/ScrollBox.h"
#include "Engine/World.h"
#include "TimerManager.h"

#define LOCTEXT_NAMESPACE "SmartTrains"

namespace
{
	// Width of the SmartTrains tab's page in the station menu, as wide as the Timetable page (its list and map), so the
	// window keeps room for three tab buttons. [slate units]
	constexpr float StationTabPageWidth = 900.f;
	// Wait before the tabs work out their page positions again, so the new page has its size. [s]
	constexpr float StationTabOffsetDelay = 0.3f;
}

namespace
{
	// Width each set-up bar button asks for at most; the row shares out whatever the station menu gives it. [px]
	constexpr float BarButtonMaxWidth = 120.f;
	// How long the Autodetect all button shows its result. [s]
	constexpr double BarResultSeconds = 8.0;
	// Most due trains the station panel lists.
	constexpr int32 MaxArrivals = 6;
}

void USTStationPanel::BuildContent(UVerticalBox* Root)
{
	UHorizontalBox* Bar = MakeTitleBar(Root, FText::GetEmpty(), 20.f);
	mRole = MakeBadge(Bar, FMargin(6.f, 0.f, 0.f, 0.f));
	mSummary = MakeTinted(Root, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));

	MakeLabel(Root, LOCTEXT("PlatformsLabel", "Platforms from the station"));
	mStrip = WidgetTree->ConstructWidget<UWrapBox>(UWrapBox::StaticClass());
	mStrip->SetInnerSlotPadding(FVector2D(4.f, 4.f));
	Root->AddChildToVerticalBox(mStrip);
	mSink = MakeButton(Root, LOCTEXT("SinkStationMake", "Make it a Sink station"), [this]() { ClickSink(); }, FMargin(0.f, 6.f, 0.f, 0.f));
	mSinkHint = MakeTinted(Root, LOCTEXT("SinkStationHint", "Cargo trains no longer need (left over after switching services, any item or fluid) is deleted here as they dock and counts for AWESOME Sink points. Nothing needs to be connected."),
		10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));
	mServicesLabel = MakeLabel(Root, LOCTEXT("ServicesLabel", "Services"));
	mConsumer = MakeCard(Root, STStyle::Header, FMargin(10.f, 8.f), FMargin(0.f, 2.f, 0.f, 0.f));
	UHorizontalBox* Top = MakeHBox(mConsumer);
	USizeBox* RingSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	RingSize->SetWidthOverride(72.f);
	RingSize->SetHeightOverride(72.f);
	UOverlay* RingStack = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
	RingSize->AddChild(RingStack);
	mRing = WidgetTree->ConstructWidget<USTRing>(USTRing::StaticClass());
	if (UOverlaySlot* RingSlot = RingStack->AddChildToOverlay(mRing))
	{
		// Overlay slots start at left/top, which gives the painted ring its own desired size: none.
		RingSlot->SetHorizontalAlignment(HAlign_Fill);
		RingSlot->SetVerticalAlignment(VAlign_Fill);
	}
	mRingText = MakeTinted(nullptr, FText::FromString(TEXT("-")), 16, STStyle::Text, true, false);
	if (UOverlaySlot* TextSlot = RingStack->AddChildToOverlay(mRingText))
	{
		TextSlot->SetHorizontalAlignment(HAlign_Center);
		TextSlot->SetVerticalAlignment(VAlign_Center);
	}
	Top->AddChildToHorizontalBox(RingSize);
	SetVAlignCenter(RingSize);
	UVerticalBox* Grid = MakeVBox(Top, FMargin(10.f, 0.f, 0.f, 0.f));
	SetFill(Grid);
	UHorizontalBox* RowA = MakeHBox(Grid);
	UVerticalBox* A1 = MakeVBox(RowA);
	SetFill(A1);
	mRate = MakeStat(A1, LOCTEXT("StationRate", "car loads / min at most"));
	UVerticalBox* A2 = MakeVBox(RowA, FMargin(4.f, 0.f, 0.f, 0.f));
	SetFill(A2);
	mTrip = MakeStat(A2, LOCTEXT("StationTrip", "round trip"));
	UHorizontalBox* RowB = MakeHBox(Grid, FMargin(0.f, 4.f, 0.f, 0.f));
	UVerticalBox* B1 = MakeVBox(RowB);
	SetFill(B1);
	mShare = MakeStat(B1, LOCTEXT("StationShare", "of the network's need"));
	UVerticalBox* B2 = MakeVBox(RowB, FMargin(4.f, 0.f, 0.f, 0.f));
	SetFill(B2);
	mServed = MakeStat(B2, LOCTEXT("StationServed", "trains of its share"));
	mNote = MakeTinted(mConsumer, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 6.f, 0.f, 0.f));
	mOwnRoute = MakeRouteLine(mConsumer);

	MakeLabel(mConsumer, LOCTEXT("StationPriorityLabel", "Priority of all its Demand platforms"));
	mPrioritySegments = MakeSegments(mConsumer, PriorityLabels(), [this](int32 Index) { SetPriority(static_cast<ESTPriority>(Index)); });
	mPriorityHint = MakeTinted(mConsumer, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));
	mPriorityNote = MakeTinted(mConsumer, FText::GetEmpty(), 10, STStyle::Orange, false, true, FMargin(0.f, 3.f, 0.f, 0.f));

	mServices = MakeVBox(Root);

	mArrivalsLabel = MakeLabel(Root, LOCTEXT("ArrivalsLabel", "Trains due"));
	mArrivals = MakeVBox(Root);
	mArrivalsMore = MakeTinted(Root, FText::GetEmpty(), 9, STStyle::Muted, false, true, FMargin(0.f, 2.f, 0.f, 0.f));
	mArrivalsMore->SetVisibility(ESlateVisibility::Collapsed);
	mNoArrivals = MakeTinted(Root, LOCTEXT("NoArrivals", "No train is due here."), 10, STStyle::Muted);
	mSuppliedLabel = MakeLabel(Root, LOCTEXT("SuppliedFrom", "Supplied from"));
	mSupplied = MakeVBox(Root);
	mSourcesLabel = MakeLabel(Root, LOCTEXT("Offers", "Offers"));
	mSources = MakeVBox(Root);
}

AFGTrainStationIdentifier* USTStationPanel::GetStation() const
{
	const AFGBuildableRailroadStation* Station = Cast<AFGBuildableRailroadStation>(STWidgetUtils::GetObjectProperty(GetMenu(), TEXT("RailroadStation")));
	if (!Station)
	{
		Station = Cast<AFGBuildableRailroadStation>(STWidgetUtils::GetObjectProperty(GetMenu(), TEXT("mInteractObject")));
	}
	return STLayout::GetIdentifier(Station);
}

bool USTStationPanel::OnShown()
{
	ST_LOG(Log, TEXT("Station menu for %s"), *STLayout::Name(GetStation()));
	// The game reuses menu widgets: the priority shown is the next readout's.
	mPriority = ESTPriority::Medium;
	bPriorityMixed = false;
	bSinkArmed = false;
	// Nor the trains and services of the station shown before (the set-up bar has none of these lists).
	for (UVerticalBox* List : {mArrivals.Get(), mSupplied.Get(), mSources.Get(), mServices.Get()})
	{
		if (List)
		{
			List->ClearChildren();
			List->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	mArrivalCards.Reset();
	mSuppliedCards.Reset();
	mSourceCards.Reset();
	mServiceCards.Reset();
	for (UTextBlock* Text : {mArrivalsLabel.Get(), mArrivalsMore.Get(), mNoArrivals.Get(), mSuppliedLabel.Get(), mSourcesLabel.Get(), mServicesLabel.Get()})
	{
		if (Text)
		{
			Text->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	if (mConsumer)
	{
		mConsumer->SetVisibility(ESlateVisibility::Collapsed);
	}
	return true;
}

void USTStationPanel::ClickSink()
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGTrainStationIdentifier* Station = GetStation();
	if (!RCO || !Station || !mSink)
	{
		return;
	}
	if (!bSinkArmed)
	{
		bSinkArmed = true;
		mSink->SetText(bAllSink ? LOCTEXT("SinkStationOffConfirm", "Click again: turn every platform off") : LOCTEXT("SinkStationConfirm", "Click again: every platform becomes a Sink"));
		return;
	}
	bSinkArmed = false;
	ST_LOG(Log, TEXT("Station menu: %s %s"), *STLayout::Name(Station), bAllSink ? TEXT("no longer a Sink station") : TEXT("made a Sink station"));
	RCO->Server_SetStationSink(Station, !bAllSink, RCO->NextEdit());
	RefreshSoon();
}

void USTStationPanel::SetPriority(ESTPriority NewPriority)
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGTrainStationIdentifier* Station = GetStation();
	if (!RCO || !Station || (NewPriority == mPriority && !bPriorityMixed))
	{
		return;
	}
	mPriority = NewPriority;
	bPriorityMixed = false;
	mPriorityEdit = RCO->NextEdit();
	ST_LOG(Log, TEXT("Station menu: %s priority -> %s (edit %d)"), *STLayout::Name(Station), STNames::Priority(NewPriority), mPriorityEdit);
	RCO->Server_SetStationPriority(Station, NewPriority, mPriorityEdit);
	RefreshSoon();
}

void USTStationPanel::RequestView(USTRemoteCallObject* RCO)
{
	if (AFGTrainStationIdentifier* Station = GetStation())
	{
		RCO->Server_RequestStation(Station);
	}
}

void USTStationPanel::SendRename(bool bApply)
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGTrainStationIdentifier* Station = GetStation();
	if (!RCO || !Station)
	{
		return;
	}
	ST_LOG(Log, TEXT("Station menu: %s for %s"), bApply ? TEXT("rename") : TEXT("rename preview"), *STLayout::Name(Station));
	RCO->Server_SetUpStation(Station, bApply ? 1 : 0, RCO->NextEdit());
	if (mRename && !bApply)
	{
		mRename->SetText(LOCTEXT("RenameAsking", "Working out the name..."));
	}
	if (mSetUpLines)
	{
		mSetUpLines->SetText(LOCTEXT("SetUpAsking", "Tracing belts and pipes..."));
		mSetUpLines->SetVisibility(ESlateVisibility::Visible);
	}
}

void USTStationPanel::ShowSetUp(const TArray<FString>& Lines, uint8 Ready)
{
	if (!mRename)
	{
		return;
	}
	// The preview's first line is "Name: Old -> New", "Name: Old (unchanged)" or "Name: Old (kept: why)"; only a new name
	// can be confirmed, and the button says it.
	const FString First = Lines.Num() > 0 ? Lines[0] : FString();
	FString NewName;
	const bool bNew = Ready == 1 && First.StartsWith(TEXT("Name: ")) && First.Split(TEXT(" -> "), nullptr, &NewName);
	mSetupReady = bNew ? 1 : 0;
	if (bNew)
	{
		mRename->SetText(FText::Format(LOCTEXT("RenameTo", "Click again: rename to {0}"), FText::FromString(NewName)));
	}
	else if (Ready == 1 && First.EndsWith(TEXT("(unchanged)")))
	{
		mRename->SetText(LOCTEXT("RenameSame", "Name is up to date"));
	}
	else if (Ready == 1 && First.Contains(TEXT("(kept")))
	{
		mRename->SetText(LOCTEXT("RenameNone", "No name found from its factory"));
	}
	else
	{
		mRename->SetText(LOCTEXT("Rename", "Rename from factory..."));
	}
	if (mSetUpLines)
	{
		SetLines(mSetUpLines, Lines);
		mSetUpLines->SetVisibility(Lines.Num() > 0 ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
}

void USTStationPanel::Refresh(USTRemoteCallObject* RCO)
{
	const FSTStationView* View = RCO->GetStationView(GetStation());
	if (!View)
	{
		return;
	}
	ShowSetUp(View->SetupLines, View->SetupReady);
	if (!mStrip)
	{
		return;
	}
	// The role badge: what the station is to the services; under it what it loads and unloads.
	const FSTServiceView* Own = View->GetOwnService();
	const bool bConsumer = Own != nullptr || View->Suppliers.Num() > 0;
	const bool bSupplier = View->Supplies.Num() > 0;
	bAllSink = View->Platforms.Num() > 0 && !View->Platforms.ContainsByPredicate([](const FSTPlatformChip& Chip) { return Chip.Role != ESTRole::Sink; });
	const FText Role = bAllSink ? LOCTEXT("RoleSink", "Sink station") : bConsumer && bSupplier ? LOCTEXT("RoleBoth", "Consumer + supplier")
		: bConsumer ? LOCTEXT("RoleConsumer", "Consumer") : bSupplier ? LOCTEXT("RoleSupplier", "Supplier") : LOCTEXT("RoleNone", "Not used");
	SetBadge(mRole, Role, bAllSink ? STStyle::Warn : bConsumer ? STStyle::Orange : bSupplier ? STStyle::Good : STStyle::Muted);
	TArray<FString> Loads;
	TArray<FString> Unloads;
	for (const FSTPlatformChip& Chip : View->Platforms)
	{
		if (Chip.Items.Num() > 0 && (Chip.Role == ESTRole::Supply || Chip.Role == ESTRole::Demand))
		{
			(Chip.Role == ESTRole::Supply ? Loads : Unloads).AddUnique(STNames::Cargo(Chip.Items[0], Chip.Items.Num()));
		}
	}
	TArray<FString> Summary;
	if (Loads.Num() > 0)
	{
		Summary.Add(TEXT("Loads ") + FString::Join(Loads, TEXT(", ")));
	}
	if (Unloads.Num() > 0)
	{
		Summary.Add(TEXT("Unloads ") + FString::Join(Unloads, TEXT(", ")));
	}
	mSummary->SetText(FText::FromString(FString::Join(Summary, TEXT(" · "))));
	mSummary->SetVisibility(Summary.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	if (mSink && !bSinkArmed)
	{
		mSink->SetText(bAllSink ? LOCTEXT("SinkStationOff", "Sink station: turn off") : LOCTEXT("SinkStationMake", "Make it a Sink station"));
	}
	if (mSink)
	{
		mSink->SetVisibility(View->Platforms.Num() > 0 ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
	if (mSinkHint)
	{
		mSinkHint->SetVisibility(bAllSink ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}

	// Platforms in order from the station: a tile each with its role's colour, icon and item.
	SyncRows<FTile>(mTiles, View->Platforms.Num(), [this]() { return MakeTile(); });
	for (int32 Index = 0; Index < View->Platforms.Num(); ++Index)
	{
		SetTile(mTiles[Index], View->Platforms[Index]);
	}

	// Its services: its own (the consumer card), then a card per service loading or unloading here.
	mServicesLabel->SetVisibility(View->Services.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mConsumer->SetVisibility(Own ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	FillServiceCards(View->Services);
	if (Own)
	{
		mRing->SetValue(Own->Target > 0 ? FMath::Clamp(static_cast<float>(Own->Trains) / Own->Target, 0.f, 1.f) : 0.f);
		mRing->SetColor(Own->Trains >= Own->Target && Own->Trains > 0 ? STStyle::Orange : STStyle::Warn);
		mRingText->SetText(FText::AsNumber(Own->Trains));
		mRate.Value->SetText(FText::FromString(STNames::Loads(Own->Rate)));
		mTrip.Value->SetText(FText::FromString(STStyle::Duration(Own->RoundTrip)));
		mShare.Value->SetText(FText::FromString(Own->Share >= 0.f ? FString::Printf(TEXT("%.0f %%"), 100.f * Own->Share) : FString(TEXT("-"))));
		const bool bIdle = Own->bIdle;
		mServed.Value->SetText(FText::FromString(bIdle ? FString(TEXT("Idle")) : Own->Trains == 0 ? FString(TEXT("Unserved")) : STNames::TrainCount(Own->Trains, Own->Target)));
		FString Note;
		if (!Own->Problem.IsEmpty())
		{
			Note = Own->Problem;
		}
		else if (!Own->RunNote.IsEmpty())
		{
			Note = Own->RunNote;
		}
		else if (Own->AtDepot > 0)
		{
			Note = FString::Printf(TEXT("%d of its trains wait at depot signals: its machines want %.0f %% of their input now."), Own->AtDepot, 100.f * Own->Use);
		}
		mNote->SetText(FText::FromString(Note));
		Tint(mNote, Own->Problem.IsEmpty() || bIdle ? STStyle::Muted : STStyle::Orange);
		mNote->SetVisibility(Note.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
		SetRouteLine(mOwnRoute, *Own);
		if (View->AppliedEdit >= mPriorityEdit)
		{
			mPriority = View->Priority;
			bPriorityMixed = View->bPriorityMixed;
		}
		SelectSegment(mPrioritySegments, bPriorityMixed ? INDEX_NONE : static_cast<int32>(mPriority));
		mPriorityHint->SetText(bPriorityMixed
			? FText::Format(LOCTEXT("PriorityMixed", "Its Demand platforms have different priorities, so its service runs at the highest, {0}. Pick one to give it to them all."),
				FText::FromString(STNames::Priority(mPriority)))
			: PriorityHint(mPriority));
		mPriorityNote->SetText(FText::FromString(Own->PriorityNote));
		mPriorityNote->SetVisibility(Own->PriorityNote.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
	}

	// Trains due here, for every station SmartTrains sends trains to.
	const bool bUsed = bConsumer || bSupplier || bAllSink || View->Arrivals.Num() > 0;
	FillArrivalCards(mArrivals, mArrivalCards, mArrivalsMore, View->Arrivals, MaxArrivals);
	mArrivalsLabel->SetVisibility(bUsed ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mArrivals->SetVisibility(bUsed && View->Arrivals.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mNoArrivals->SetVisibility(bUsed && View->Arrivals.Num() == 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);

	// A consumer's suppliers, as on its demand platforms.
	FillLinkCards(mSupplied, mSuppliedCards, View->Suppliers, false);
	const bool bSupplied = View->Suppliers.Num() > 0;
	mSuppliedLabel->SetVisibility(bSupplied ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mSupplied->SetVisibility(bSupplied ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);

	// What a supplier offers, item by item.
	SyncRows<FCard>(mSourceCards, View->Supplies.Num(), [this]() { return MakeCardRow(mSources, true); });
	for (int32 Index = 0; Index < View->Supplies.Num(); ++Index)
	{
		const FSTSourceView& Source = View->Supplies[Index];
		const FString Right = Source.Rate >= 0.f ? FString::Printf(TEXT("makes at most %s%s, services take %s"), *STNames::Rate(Source.Item, Source.ItemCount, Source.Rate), *STNames::Now(Source.Running),
				*STNames::Rate(Source.Item, Source.ItemCount, Source.Taken))
			: FString::Printf(TEXT("services take %s"), *STNames::Rate(Source.Item, Source.ItemCount, Source.Taken));
		SetCardRow(mSourceCards[Index], Source.Item.Get(), STNames::Cargo(Source.Item, Source.ItemCount), Right, STStyle::Muted, false, FString());
	}
	const bool bOffers = View->Supplies.Num() > 0;
	mSourcesLabel->SetVisibility(bOffers ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mSources->SetVisibility(bOffers ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
}

USTStationPanel::FRouteLine USTStationPanel::MakeRouteLine(UPanelWidget* Parent)
{
	FRouteLine Line;
	UHorizontalBox* Box = MakeHBox(Parent, FMargin(0.f, 5.f, 0.f, 0.f));
	Line.Cars = MakeHBox(Box);
	SetVAlignCenter(Line.Cars);
	Line.Stops = MakeTinted(Box, FText::GetEmpty(), 9, STStyle::Muted, false, true, FMargin(6.f, 0.f, 0.f, 0.f));
	SetFill(Line.Stops);
	SetVAlignCenter(Line.Stops);
	return Line;
}

void USTStationPanel::SetRouteLine(FRouteLine& Line, const FSTServiceView& Service)
{
	while (Line.Icons.Num() > Service.Cars.Num())
	{
		Line.Icons.Pop()->GetParent()->RemoveFromParent();
	}
	while (Line.Icons.Num() < Service.Cars.Num())
	{
		Line.Icons.Add(MakeIcon(Line.Cars, 18.f, FMargin(0.f, 0.f, 2.f, 0.f)));
	}
	for (int32 Index = 0; Index < Service.Cars.Num(); ++Index)
	{
		SetIcon(Line.Icons[Index], Service.Cars[Index].Get());
	}
	Line.Stops->SetText(FText::FromString(FString::Join(Service.Route, TEXT(" > "))));
}

void USTStationPanel::FillServiceCards(const TArray<FSTServiceView>& Services)
{
	TArray<const FSTServiceView*> Others;
	for (const FSTServiceView& Service : Services)
	{
		if (!Service.bOwn)
		{
			Others.Add(&Service);
		}
	}
	mServices->SetVisibility(Others.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	SyncRows<FServiceCard>(mServiceCards, Others.Num(), [this]()
	{
		FServiceCard Card;
		UBorder* Border = nullptr;
		UVerticalBox* Box = MakeCard(mServices, STStyle::Inset, FMargin(8.f, 6.f), FMargin(0.f, 2.f), &Border);
		Card.Root = Border;
		UHorizontalBox* Top = MakeHBox(Box);
		Card.Name = MakeTinted(Top, FText::GetEmpty(), 11, STStyle::Text, true, true);
		SetFill(Card.Name);
		SetVAlignCenter(Card.Name);
		Card.Trains = MakeTinted(Top, FText::GetEmpty(), 9, STStyle::Muted, true, false, FMargin(6.f, 0.f, 0.f, 0.f));
		SetVAlignCenter(Card.Trains);
		Card.Detail = MakeTinted(Box, FText::GetEmpty(), 9, STStyle::Muted, false, true, FMargin(0.f, 2.f, 0.f, 0.f));
		Card.Route = MakeRouteLine(Box);
		Card.Problem = MakeTinted(Box, FText::GetEmpty(), 9, STStyle::Orange, false, true, FMargin(0.f, 3.f, 0.f, 0.f));
		return Card;
	});
	for (int32 Index = 0; Index < Others.Num(); ++Index)
	{
		const FSTServiceView& Service = *Others[Index];
		FServiceCard& Card = mServiceCards[Index];
		Card.Name->SetText(FText::FromString(Service.Name));
		const FString Trains = Service.bIdle ? FString(TEXT("idle")) : FString::Printf(TEXT("%s trains%s"), *STNames::TrainCount(Service.Trains, Service.Target),
			Service.AtDepot > 0 ? *FString::Printf(TEXT(", %d at a depot"), Service.AtDepot) : TEXT(""));
		Card.Trains->SetText(FText::FromString(Trains));
		Tint(Card.Trains, Service.Trains == 0 && !Service.bIdle ? STStyle::Orange : STStyle::Muted);
		FString Detail = FString::Printf(TEXT("Loads %s here: %s car loads/min"), *FString::Join(Service.Items, TEXT(", ")), *STNames::Loads(Service.Taken));
		if (Service.RoundTrip > 0.f)
		{
			Detail += FString::Printf(TEXT(" · round trip %s"), *STStyle::Duration(Service.RoundTrip));
		}
		if (Service.Priority != ESTPriority::Medium || !Service.PriorityNote.IsEmpty())
		{
			Detail += FString::Printf(TEXT(" · %s priority%s"), STNames::Priority(Service.Priority), Service.PriorityNote.IsEmpty() ? TEXT("") : TEXT(" (raised)"));
		}
		Card.Detail->SetText(FText::FromString(Detail));
		SetRouteLine(Card.Route, Service);
		Card.Problem->SetText(FText::FromString(Service.Problem));
		Card.Problem->SetVisibility(Service.Problem.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
	}
}

USTStationPanel::FTile USTStationPanel::MakeTile()
{
	FTile Tile;
	USizeBox* Width = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Width->SetWidthOverride(118.f);
	mStrip->AddChild(Width);
	Tile.Root = Width;
	UVerticalBox* Outer = MakeCard(nullptr, STStyle::Line, FMargin(0.f, 3.f, 0.f, 0.f), FMargin(0.f), &Tile.Edge);
	Width->AddChild(Tile.Edge);
	UVerticalBox* Face = MakeCard(Outer, STStyle::Card, FMargin(7.f, 5.f), FMargin(0.f), &Tile.Face);
	Tile.Label = MakeTinted(Face, FText::GetEmpty(), 9, STStyle::Muted, true, false);
	Tile.Empty = MakeTinted(Face, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 3.f, 0.f, 0.f));
	Tile.Lines = MakeVBox(Face);
	Tile.Priority = MakeTinted(Face, FText::GetEmpty(), 9, STStyle::Muted, true, false, FMargin(0.f, 3.f, 0.f, 0.f));
	return Tile;
}

void USTStationPanel::SetTile(FTile& Tile, const FSTPlatformChip& Chip)
{
	const FLinearColor RoleColor = Chip.Role == ESTRole::Demand ? STStyle::Orange : Chip.Role == ESTRole::Supply ? STStyle::Good
		: Chip.Role == ESTRole::Sink ? STStyle::Warn : STStyle::Line;
	Tile.Edge->SetBrush(STStyle::Rounded(RoleColor));
	Tile.Face->SetBrush(STStyle::Rounded(Chip.Role == ESTRole::Off ? STStyle::Inset : STStyle::Card));
	Tile.Label->SetText(FText::FromString(FString::Printf(TEXT("P%d · %s"), Chip.Index + 1, STNames::Role(Chip.Role))));
	Tile.Empty->SetText(Chip.Role == ESTRole::Sink ? LOCTEXT("SinkAny", "Any cargo") : LOCTEXT("NotUsed", "Not used"));
	Tile.Empty->SetVisibility(Chip.Items.Num() == 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	UVerticalBox* Lines = Tile.Lines;
	// Its cargo on one line (a sushi group as one).
	SyncRows<FTileLine>(Tile.Items, FMath::Min(Chip.Items.Num(), 1), [this, Lines]()
	{
		FTileLine Line;
		UHorizontalBox* Box = MakeHBox(Lines, FMargin(0.f, 3.f, 0.f, 0.f));
		Line.Root = Box;
		Line.Icon = MakeIcon(Box, 22.f);
		Line.Name = MakeTinted(Box, FText::GetEmpty(), 10, STStyle::Text, true, true, FMargin(5.f, 0.f, 0.f, 0.f));
		SetFill(Line.Name);
		SetVAlignCenter(Line.Name);
		return Line;
	});
	if (Chip.Items.Num() > 0)
	{
		SetIcon(Tile.Items[0].Icon, Chip.Items[0].Get());
		Tile.Items[0].Name->SetText(FText::FromString(STNames::Cargo(Chip.Items[0], Chip.Items.Num())));
	}
	// A Demand platform's priority when not the default, or the one it runs at when raised.
	const bool bRaised = Chip.Effective > Chip.Priority;
	const bool bPriority = Chip.Role == ESTRole::Demand && (bRaised || Chip.Priority != ESTPriority::Medium);
	Tile.Priority->SetText(FText::FromString(bRaised ? FString::Printf(TEXT("Runs as %s"), STNames::Priority(Chip.Effective))
		: FString::Printf(TEXT("%s priority"), STNames::Priority(Chip.Priority))));
	Tint(Tile.Priority, bRaised ? STStyle::Orange : STStyle::Muted);
	Tile.Priority->SetVisibility(bPriority ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
}

void USTStationSetupBar::BuildContent(UVerticalBox* Root)
{
	// One row, as tall as a single button: the space under the name plate doesn't push the rest of the menu down.
	UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	Root->AddChildToVerticalBox(Row);
	mAutodetect = MakeButton(nullptr, LOCTEXT("AutodetectAll", "Autodetect all platforms"), [this]() { ClickAutodetect(); }, FMargin(0.f));
	// Shows the name it would give first (in its own text); a second click renames.
	mRename = MakeButton(nullptr, FText::GetEmpty(), [this]() { SendRename(mSetupReady == 1); }, FMargin(0.f));
	for (USTButton* Button : {mAutodetect.Get(), mRename.Get()})
	{
		// Both share the width under the name plate whatever their text; asking for more widened the menu past its frame.
		Button->SetFitToSlot(BarButtonMaxWidth);
		if (UHorizontalBoxSlot* ButtonSlot = Row->AddChildToHorizontalBox(Button))
		{
			ButtonSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			ButtonSlot->SetPadding(FMargin(0.f, 0.f, Button == mAutodetect ? 4.f : 0.f, 0.f));
		}
	}
	ShowSetUp(TArray<FString>(), 0);
}

void USTStationSetupBar::ClickAutodetect()
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGTrainStationIdentifier* Station = GetStation();
	if (!RCO || !Station)
	{
		return;
	}
	if (!bAutodetectArmed)
	{
		bAutodetectArmed = true;
		mAutodetect->SetText(LOCTEXT("AutodetectAllConfirm", "Click again: redo every platform"));
		return;
	}
	bAutodetectArmed = false;
	mAutodetect->SetText(LOCTEXT("AutodetectAllWorking", "Autodetecting..."));
	const UWorld* World = GetWorld();
	mAutodetectSentAt = World ? World->GetTimeSeconds() : 0.0;
	ST_LOG(Log, TEXT("Station menu: autodetect all platforms of %s"), *STLayout::Name(Station));
	RCO->Server_AutodetectStation(Station, RCO->NextEdit());
}

void USTStationSetupBar::InstallTab()
{
	UUserWidget* Menu = GetMenu();
	if (!Menu || mFallbackPanel)
	{
		return;
	}
	const FText Title = LOCTEXT("SmartTrainsTab", "SmartTrains");
	STStationTab::FParts Parts;
	const bool bFound = STStationTab::FindParts(Menu, this, Parts);
	if (bFound && STStationTab::HasTab(Parts, Title))
	{
		return;
	}
	USTStationPanel* Panel = CreateWidget<USTStationPanel>(GetOwningPlayer(), USTStationPanel::StaticClass());
	if (!Panel)
	{
		return;
	}
	Panel->SetMenu(Menu);
	if (bFound)
	{
		// The page: the game's dark content background under a scroll box with the panel, as wide as the Timetable page.
		// Like the Timetable page it is a canvas whose content stretches over the page's height, so it asks for its width
		// only and the window keeps the Train Station page's height.
		mTabPage = Menu->WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
		UOverlay* Layers = Menu->WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
		if (UCanvasPanelSlot* LayersSlot = mTabPage->AddChildToCanvas(Layers))
		{
			LayersSlot->SetAnchors(FAnchors(0.f, 0.f, 0.f, 1.f));
			LayersSlot->SetOffsets(FMargin(0.f, 0.f, StationTabPageWidth, 0.f));
		}
		if (UWidget* Background = STWidgetUtils::CreateVanillaWidget(Menu->WidgetTree, STWidgetUtils::ContentBackgroundClass))
		{
			if (UOverlaySlot* BackgroundSlot = Layers->AddChildToOverlay(Background))
			{
				BackgroundSlot->SetHorizontalAlignment(HAlign_Fill);
				BackgroundSlot->SetVerticalAlignment(VAlign_Fill);
			}
		}
		UScrollBox* Scroll = Menu->WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
		Scroll->AddChild(Panel);
		if (UOverlaySlot* ScrollSlot = Layers->AddChildToOverlay(Scroll))
		{
			ScrollSlot->SetHorizontalAlignment(HAlign_Fill);
			ScrollSlot->SetVerticalAlignment(VAlign_Fill);
		}
		if (STStationTab::AddTab(Parts, mTabPage, Title))
		{
			mTabParts = Parts;
			if (FMulticastDelegateProperty* Changed = FindFProperty<FMulticastDelegateProperty>(Parts.Tabs->GetClass(), TEXT("OnActiveTabChanged")))
			{
				FScriptDelegate Delegate;
				Delegate.BindUFunction(this, GET_FUNCTION_NAME_CHECKED(USTStationSetupBar, OnStationTabChanged));
				Changed->AddDelegate(MoveTemp(Delegate), Parts.Tabs);
			}
			// Once the new page has its size, the tabs work out where each page sits again.
			if (UWorld* World = GetWorld())
			{
				const STStationTab::FParts Kept = Parts;
				TWeakObjectPtr<UUserWidget> WeakTabs = Parts.Tabs;
				World->GetTimerManager().SetTimer(mOffsetTimer, FTimerDelegate::CreateWeakLambda(this, [WeakTabs, Kept]()
				{
					if (WeakTabs.IsValid())
					{
						STStationTab::UpdateOffsets(Kept);
					}
				}), StationTabOffsetDelay, false);
			}
			return;
		}
		mTabPage->RemoveFromParent();
		Scroll->RemoveChild(Panel);
		mTabPage = nullptr;
	}
	if (UVerticalBox* Box = Cast<UVerticalBox>(GetParent()))
	{
		Box->AddChildToVerticalBox(Panel);
		mFallbackPanel = Panel;
	}
}

void USTStationSetupBar::OnStationTabChanged(UWidget* PreviouslyActiveWidget, UWidget* ActiveWidget)
{
	STStationTab::SyncRow(mTabParts, TEXT("tab changed"));
}

bool USTStationSetupBar::OnShown()
{
	ST_LOG(Log, TEXT("Station set-up bar for %s"), *STLayout::Name(GetStation()));
	InstallTab();
	bAutodetectArmed = false;
	mAutodetectSentAt = -1.0;
	mResultUntil = -1.0;
	if (mAutodetect)
	{
		mAutodetect->SetText(LOCTEXT("AutodetectAll", "Autodetect all platforms"));
	}
	return GetStation() != nullptr;
}

void USTStationSetupBar::ShowServerMessage(USTRemoteCallObject* RCO)
{
	if (mMessage)
	{
		mMessage->SetVisibility(ESlateVisibility::Collapsed);
	}
	const UWorld* World = GetWorld();
	if (!World || !mAutodetect)
	{
		return;
	}
	const double Time = World->GetTimeSeconds();
	if (mAutodetectSentAt >= 0.0 && RCO && RCO->GetLastMessageTime() >= mAutodetectSentAt)
	{
		// "Autodetect all: P1 Demand Copper Ingot; ... (3 changed)." or an error such as "Only admins may ...".
		mAutodetectSentAt = -1.0;
		mResultUntil = Time + BarResultSeconds;
		const FString& Message = RCO->GetLastMessage();
		FString Changed;
		if (RCO->IsLastMessageError() || !Message.StartsWith(TEXT("Autodetect all")))
		{
			mAutodetect->SetText(FText::FromString(Message));
		}
		else if (Message.Split(TEXT("("), nullptr, &Changed, ESearchCase::CaseSensitive, ESearchDir::FromEnd) && Changed.StartsWith(TEXT("0 ")))
		{
			mAutodetect->SetText(LOCTEXT("AutodetectAllSame", "Done: nothing changed"));
		}
		else
		{
			mAutodetect->SetText(FText::Format(LOCTEXT("AutodetectAllDone", "Done: {0} platforms changed"), FText::FromString(Changed.Left(Changed.Find(TEXT(" "))))));
		}
	}
	else if (mResultUntil >= 0.0 && Time > mResultUntil && !bAutodetectArmed)
	{
		mResultUntil = -1.0;
		mAutodetect->SetText(LOCTEXT("AutodetectAll", "Autodetect all platforms"));
	}
}

#undef LOCTEXT_NAMESPACE
