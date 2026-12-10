#include "UI/STStationPanel.h"
#include "Blueprint/WidgetTree.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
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

	MakeLabel(Root, LOCTEXT("PlatformsLabel", "Platforms from the station"));
	mStrip = WidgetTree->ConstructWidget<UWrapBox>(UWrapBox::StaticClass());
	mStrip->SetInnerSlotPadding(FVector2D(4.f, 4.f));
	Root->AddChildToVerticalBox(mStrip);
	mSink = MakeButton(Root, LOCTEXT("SinkStationMake", "Make it a Sink station"), [this]() { ClickSink(); }, FMargin(0.f, 6.f, 0.f, 0.f));
	mSinkHint = MakeTinted(Root, LOCTEXT("SinkStationHint", "Cargo trains no longer need (left over after switching loops, any item or fluid) is deleted here as they dock and counts for AWESOME Sink points. Nothing needs to be connected."),
		10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));
	mArrivalsLabel = MakeLabel(Root, LOCTEXT("ArrivalsLabel", "Trains due"));
	mArrivals = MakeVBox(Root);
	mNoArrivals = MakeTinted(Root, LOCTEXT("NoArrivals", "No train is due here."), 10, STStyle::Muted);

	mConsumer = MakeCard(Root, STStyle::Header, FMargin(10.f, 8.f), FMargin(0.f, 8.f, 0.f, 0.f));
	UHorizontalBox* Top = MakeHBox(mConsumer);
	USizeBox* RingSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	RingSize->SetWidthOverride(72.f);
	RingSize->SetHeightOverride(72.f);
	UOverlay* RingStack = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
	RingSize->AddChild(RingStack);
	mRing = WidgetTree->ConstructWidget<USTRing>(USTRing::StaticClass());
	RingStack->AddChildToOverlay(mRing);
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

	MakeLabel(mConsumer, LOCTEXT("StationPriorityLabel", "Priority of all its Demand platforms"));
	mPrioritySegments = MakeSegments(mConsumer, PriorityLabels(), [this](int32 Index) { SetPriority(static_cast<ESTPriority>(Index)); });
	mPriorityHint = MakeTinted(mConsumer, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));
	mPriorityNote = MakeTinted(mConsumer, FText::GetEmpty(), 10, STStyle::Orange, false, true, FMargin(0.f, 3.f, 0.f, 0.f));

	mSuppliedLabel = MakeLabel(Root, LOCTEXT("SuppliedFrom", "Supplied from"));
	mSupplied = MakeVBox(Root);
	mSourcesLabel = MakeLabel(Root, LOCTEXT("Offers", "Offers"));
	mSources = MakeVBox(Root);
	mLoopsLabel = MakeLabel(Root, LOCTEXT("LoopsTaking", "Loops taking from here"));
	mLoops = MakeVBox(Root);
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
	UE_LOG(LogSmartTrains, Log, TEXT("Station menu for %s"), *STLayout::Name(GetStation()));
	// The game reuses menu widgets: the priority shown is the next readout's.
	mPriority = ESTPriority::Medium;
	bPriorityMixed = false;
	bSinkArmed = false;
	// Nor the trains and loops of the station shown before (the set-up bar has none of these lists).
	for (UVerticalBox* List : {mArrivals.Get(), mSupplied.Get(), mSources.Get(), mLoops.Get()})
	{
		if (List)
		{
			List->ClearChildren();
			List->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	for (UTextBlock* Text : {mArrivalsLabel.Get(), mNoArrivals.Get(), mSuppliedLabel.Get(), mSourcesLabel.Get(), mLoopsLabel.Get()})
	{
		if (Text)
		{
			Text->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	mArrivalsKey.Reset();
	mSuppliedKey.Reset();
	mSourcesKey.Reset();
	mLoopsKey.Reset();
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
	UE_LOG(LogSmartTrains, Log, TEXT("Station menu: %s %s"), *STLayout::Name(Station), bAllSink ? TEXT("no longer a Sink station") : TEXT("made a Sink station"));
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
	UE_LOG(LogSmartTrains, Log, TEXT("Station menu: %s priority -> %s (edit %d)"), *STLayout::Name(Station), STNames::Priority(NewPriority), mPriorityEdit);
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
	UE_LOG(LogSmartTrains, Log, TEXT("Station menu: %s for %s"), bApply ? TEXT("rename") : TEXT("rename preview"), *STLayout::Name(Station));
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
	// The role badge: what the station is to the loops.
	const bool bSupplier = View->Supplies.Num() > 0;
	bAllSink = View->Platforms.Num() > 0 && !View->Platforms.ContainsByPredicate([](const FSTPlatformChip& Chip) { return Chip.Role != ESTRole::Sink; });
	const FText Role = bAllSink ? LOCTEXT("RoleSink", "Sink station") : View->bConsumer && bSupplier ? LOCTEXT("RoleBoth", "Consumer + supplier")
		: View->bConsumer ? LOCTEXT("RoleConsumer", "Consumer") : bSupplier ? LOCTEXT("RoleSupplier", "Supplier") : LOCTEXT("RoleNone", "Not used");
	SetBadge(mRole, Role, bAllSink ? STStyle::Warn : View->bConsumer ? STStyle::Orange : bSupplier ? STStyle::Good : STStyle::Muted);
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
	FString StripKey;
	for (const FSTPlatformChip& Chip : View->Platforms)
	{
		StripKey += FString::Printf(TEXT("%d:%d:%d:%d:%d:"), Chip.Index, static_cast<int32>(Chip.Role), static_cast<int32>(Chip.Distribution), static_cast<int32>(Chip.Priority),
			static_cast<int32>(Chip.Effective));
		for (const TSubclassOf<UFGItemDescriptor>& Item : Chip.Items)
		{
			StripKey += GetNameSafe(Item.Get()) + TEXT(",");
		}
		StripKey += TEXT(";");
	}
	if (StripKey != mStripKey)
	{
		mStripKey = StripKey;
		mStrip->ClearChildren();
		for (const FSTPlatformChip& Chip : View->Platforms)
		{
			const FLinearColor RoleColor = Chip.Role == ESTRole::Demand ? STStyle::Orange : Chip.Role == ESTRole::Supply ? STStyle::Good
				: Chip.Role == ESTRole::Sink ? STStyle::Warn : STStyle::Line;
			USizeBox* Width = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			Width->SetWidthOverride(118.f);
			mStrip->AddChild(Width);
			UBorder* Edge = nullptr;
			UVerticalBox* Outer = MakeCard(nullptr, RoleColor, FMargin(0.f, 3.f, 0.f, 0.f), FMargin(0.f), &Edge);
			Width->AddChild(Edge);
			UVerticalBox* Tile = MakeCard(Outer, Chip.Role == ESTRole::Off ? STStyle::Inset : STStyle::Card, FMargin(7.f, 5.f), FMargin(0.f));
			MakeTinted(Tile, FText::FromString(Chip.Role == ESTRole::Supply ? FString::Printf(TEXT("P%d · %s · %s"), Chip.Index + 1, STNames::Role(Chip.Role), STNames::Distribution(Chip.Distribution))
				: FString::Printf(TEXT("P%d · %s"), Chip.Index + 1, STNames::Role(Chip.Role))), 9, STStyle::Muted, true, false);
			if (Chip.Items.Num() == 0)
			{
				MakeTinted(Tile, Chip.Role == ESTRole::Sink ? LOCTEXT("SinkAny", "Any cargo") : LOCTEXT("NotUsed", "Not used"), 10, STStyle::Muted, false, true,
					FMargin(0.f, 3.f, 0.f, 0.f));
			}
			for (const TSubclassOf<UFGItemDescriptor>& Item : Chip.Items)
			{
				UHorizontalBox* Line = MakeHBox(Tile, FMargin(0.f, 3.f, 0.f, 0.f));
				SetIcon(MakeIcon(Line, 22.f), Item.Get());
				UTextBlock* Name = MakeTinted(Line, FText::FromString(STNames::Item(Item)), 10, STStyle::Text, true, true, FMargin(5.f, 0.f, 0.f, 0.f));
				SetFill(Name);
				SetVAlignCenter(Name);
			}
			// A Demand platform's priority when not the default, or the one it runs at when raised.
			if (Chip.Role == ESTRole::Demand && (Chip.Effective > Chip.Priority || Chip.Priority != ESTPriority::Medium))
			{
				const bool bRaised = Chip.Effective > Chip.Priority;
				MakeTinted(Tile, FText::FromString(bRaised ? FString::Printf(TEXT("Runs as %s"), STNames::Priority(Chip.Effective))
					: FString::Printf(TEXT("%s priority"), STNames::Priority(Chip.Priority))), 9, bRaised ? STStyle::Orange : STStyle::Muted, true, false, FMargin(0.f, 3.f, 0.f, 0.f));
			}
		}
	}

	// The consumer's loop.
	mConsumer->SetVisibility(View->bConsumer ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	if (View->bConsumer)
	{
		mRing->SetValue(View->Target > 0 ? FMath::Clamp(static_cast<float>(View->Trains) / View->Target, 0.f, 1.f) : 0.f);
		mRing->SetColor(View->Trains >= View->Target && View->Trains > 0 ? STStyle::Orange : STStyle::Warn);
		mRingText->SetText(FText::AsNumber(View->Trains));
		mRate.Value->SetText(FText::FromString(FString::Printf(TEXT("%.2f"), View->Rate)));
		mTrip.Value->SetText(FText::FromString(STStyle::Duration(View->RoundTrip)));
		mShare.Value->SetText(FText::FromString(View->Share >= 0.f ? FString::Printf(TEXT("%.0f %%"), 100.f * View->Share) : FString(TEXT("-"))));
		const bool bIdle = View->bIdle;
		mServed.Value->SetText(FText::FromString(bIdle ? FString(TEXT("Idle")) : View->Trains == 0 ? FString(TEXT("Unserved")) : FString::Printf(TEXT("%d of %d"), View->Trains, View->Target)));
		FString Note;
		if (!View->Problem.IsEmpty())
		{
			Note = View->Problem;
		}
		else if (!View->RunNote.IsEmpty())
		{
			Note = View->RunNote;
		}
		else if (View->AtDepot > 0)
		{
			Note = FString::Printf(TEXT("%d of its trains wait at depot signals: its machines want %.0f %% of their input now."), View->AtDepot, 100.f * View->Use);
		}
		mNote->SetText(FText::FromString(Note));
		Tint(mNote, View->Problem.IsEmpty() || bIdle ? STStyle::Muted : STStyle::Orange);
		mNote->SetVisibility(Note.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
		if (View->AppliedEdit >= mPriorityEdit)
		{
			mPriority = View->Priority;
			bPriorityMixed = View->bPriorityMixed;
		}
		SelectSegment(mPrioritySegments, bPriorityMixed ? INDEX_NONE : static_cast<int32>(mPriority));
		mPriorityHint->SetText(bPriorityMixed
			? FText::Format(LOCTEXT("PriorityMixed", "Its Demand platforms have different priorities, so its loop runs at the highest, {0}. Pick one to give it to them all."),
				FText::FromString(STNames::Priority(mPriority)))
			: PriorityHint(mPriority));
		mPriorityNote->SetText(FText::FromString(View->PriorityNote));
		mPriorityNote->SetVisibility(View->PriorityNote.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
	}

	// Trains due here, for every station SmartTrains sends trains to.
	const bool bUsed = View->bConsumer || View->Supplies.Num() > 0 || bAllSink || View->Arrivals.Num() > 0;
	FillArrivalCards(mArrivals, View->Arrivals, MaxArrivals, mArrivalsKey);
	mArrivalsLabel->SetVisibility(bUsed ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mArrivals->SetVisibility(bUsed && View->Arrivals.Num() > 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mNoArrivals->SetVisibility(bUsed && View->Arrivals.Num() == 0 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);

	// A consumer's suppliers, as on its demand platforms.
	FillLinkCards(mSupplied, View->Suppliers, false, mSuppliedKey);
	const bool bSupplied = View->bConsumer && View->Suppliers.Num() > 0;
	mSuppliedLabel->SetVisibility(bSupplied ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mSupplied->SetVisibility(bSupplied ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);

	// What a supplier offers, item by item.
	FString SourcesKey;
	for (const FSTSourceView& Source : View->Supplies)
	{
		SourcesKey += GetNameSafe(Source.Item.Get()) + FString::Printf(TEXT("%.2f:%.2f;"), Source.Rate, Source.Taken);
	}
	if (SourcesKey != mSourcesKey)
	{
		mSourcesKey = SourcesKey;
		mSources->ClearChildren();
		for (const FSTSourceView& Source : View->Supplies)
		{
			UVerticalBox* Row = MakeCard(mSources, STStyle::Inset, FMargin(7.f, 4.f), FMargin(0.f, 1.f));
			UHorizontalBox* Line = MakeHBox(Row);
			SetIcon(MakeIcon(Line, 20.f), Source.Item.Get());
			UTextBlock* Name = MakeTinted(Line, FText::FromString(STNames::Item(Source.Item)), 10, STStyle::Text, true, true, FMargin(6.f, 0.f, 0.f, 0.f));
			SetFill(Name);
			SetVAlignCenter(Name);
			const FString Right = Source.Rate >= 0.f ? FString::Printf(TEXT("makes at most %.2f, loops take %.2f"), Source.Rate, Source.Taken)
				: FString::Printf(TEXT("loops take %.2f"), Source.Taken);
			UTextBlock* Side = MakeTinted(Line, FText::FromString(Right), 9, STStyle::Muted, false, false, FMargin(6.f, 0.f, 0.f, 0.f));
			SetVAlignCenter(Side);
		}
	}
	const bool bOffers = View->Supplies.Num() > 0;
	mSourcesLabel->SetVisibility(bOffers ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mSources->SetVisibility(bOffers ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);

	// The loops taking from a supplier, as on its supply platforms.
	FillLinkCards(mLoops, View->Loops, true, mLoopsKey);
	const bool bLoops = View->Loops.Num() > 0;
	mLoopsLabel->SetVisibility(bLoops ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mLoops->SetVisibility(bLoops ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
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
	UE_LOG(LogSmartTrains, Log, TEXT("Station menu: autodetect all platforms of %s"), *STLayout::Name(Station));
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
	UE_LOG(LogSmartTrains, Log, TEXT("Station set-up bar for %s"), *STLayout::Name(GetStation()));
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
