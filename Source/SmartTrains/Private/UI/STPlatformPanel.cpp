#include "UI/STPlatformPanel.h"
#include "Blueprint/WidgetTree.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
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
#include "FGInventoryComponent.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STRemoteCallObject.h"
#include "TimerManager.h"
#include "UI/STControls.h"
#include "UI/STWidgetUtils.h"
#include "UI/STStyle.h"
#include "Components/WrapBox.h"

#define LOCTEXT_NAMESPACE "SmartTrains"

namespace
{
	constexpr float PanelWidth = 340.f;
	constexpr float PanelMaxHeight = 640.f;
	constexpr float PickerMaxHeight = 440.f;


	FText RoleHint(ESTRole Role)
	{
		switch (Role)
		{
		case ESTRole::Supply: return LOCTEXT("HintSupply", "Managed trains pick up these items here. The platform is set to load.");
		case ESTRole::Demand: return LOCTEXT("HintDemand", "Managed trains deliver these items here: the car beside this platform carries one of them on every train of this station's loop. Several items make a group. The platform is set to unload.");
		case ESTRole::Sink: return LOCTEXT("HintSink", "Cargo a train no longer needs (left over after switching loops, any item or fluid) is deleted from the car beside this platform as soon as it docks and counts for AWESOME Sink points (fluids as their packaged item). Nothing needs to be connected to the platform.");
		default: return LOCTEXT("HintOff", "Off: the platform keeps its own load/unload setting and SmartTrains leaves it alone.");
		}
	}

	FText DistributionHint(ESTDistribution Distribution)
	{
		return Distribution == ESTDistribution::Push
			? LOCTEXT("HintPush", "Push: this station's own trains load here and take the items round the consumers that need them. Not active yet: consumers' loops still fetch from here until supplier loops are built.")
			: LOCTEXT("HintPull", "Pull: consumers' loops come here and load what their factories need.");
	}

	// Adds Child to Box, filling the rest of the line if bFill.
	void AddToLine(UHorizontalBox* Box, UWidget* Child, bool bFill = false, const FMargin& Padding = FMargin(0.f, 0.f, 4.f, 0.f))
	{
		if (UHorizontalBoxSlot* Slot = Box->AddChildToHorizontalBox(Child))
		{
			Slot->SetPadding(Padding);
			Slot->SetVerticalAlignment(VAlign_Center);
			if (bFill)
			{
				Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			}
		}
	}
}

UWidget* USTPlatformPanel::WrapRoot(UVerticalBox* Root)
{
	UOverlay* Frame = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
	if (UWidget* Background = STWidgetUtils::CreateVanillaWidget(WidgetTree, STWidgetUtils::ContentBackgroundClass))
	{
		if (UOverlaySlot* BackgroundSlot = Frame->AddChildToOverlay(Background))
		{
			BackgroundSlot->SetHorizontalAlignment(HAlign_Fill);
			BackgroundSlot->SetVerticalAlignment(VAlign_Fill);
		}
	}
	USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Size->SetWidthOverride(PanelWidth);
	Size->SetMaxDesiredHeight(PanelMaxHeight);
	UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
	Scroll->AddChild(Root);
	Size->AddChild(Scroll);
	if (UOverlaySlot* ContentSlot = Frame->AddChildToOverlay(Size))
	{
		ContentSlot->SetPadding(FMargin(14.f, 10.f));
	}
	return Frame;
}

void USTPlatformPanel::BuildContent(UVerticalBox* Root)
{
	mMain = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Root->AddChildToVerticalBox(mMain);
	if (ShowsHeading())
	{
		MakeTitleBar(mMain, FText::GetEmpty(), 20.f);
	}
	mTitle = MakeTinted(mMain, LOCTEXT("Loading", "Asking the server..."), 13, STStyle::Text, true, true);

	MakeLabel(mMain, LOCTEXT("RoleLabel", "Role"));
	TArray<FText> RoleLabels;
	for (int32 Index = 0; Index <= static_cast<int32>(ESTRole::Sink); ++Index)
	{
		RoleLabels.Add(FText::FromString(STNames::Role(static_cast<ESTRole>(Index))));
	}
	mRoleSegments = MakeSegments(mMain, RoleLabels, [this](int32 Index) { SetRole(static_cast<ESTRole>(Index)); });
	mRoleHint = MakeTinted(mMain, RoleHint(ESTRole::Off), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));

	mItemsLabel = MakeLabel(mMain, LOCTEXT("ItemsLabel", "Items"));
	mNoItems = MakeTinted(mMain, LOCTEXT("NoItems", "No items yet. Add the item this platform supplies or demands."), 10, STStyle::Muted);
	mNoItems->SetVisibility(ESlateVisibility::Collapsed);
	mItemBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	mMain->AddChildToVerticalBox(mItemBox);
	mAddItem = MakeButton(mMain, LOCTEXT("AddItem", "Add item..."), [this]() { OpenPicker(); }, FMargin(0.f, 4.f));

	mDistributionLabel = MakeLabel(mMain, LOCTEXT("DistributionLabel", "Push or pull"));
	UHorizontalBox* Distributions = nullptr;
	mDistributionSegments = MakeSegments(mMain, {FText::FromString(STNames::Distribution(ESTDistribution::Pull)), FText::FromString(STNames::Distribution(ESTDistribution::Push))},
		[this](int32 Index) { SetDistribution(static_cast<ESTDistribution>(Index)); }, &Distributions);
	mDistributionRow = Distributions;
	mDistributionHint = MakeTinted(mMain, DistributionHint(ESTDistribution::Pull), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));

	mPriorityLabel = MakeLabel(mMain, LOCTEXT("PlatformPriorityLabel", "Priority"));
	UHorizontalBox* Priorities = nullptr;
	mPrioritySegments = MakeSegments(mMain, PriorityLabels(), [this](int32 Index) { SetPriority(static_cast<ESTPriority>(Index)); }, &Priorities);
	mPriorityRow = Priorities;
	mPriorityHint = MakeTinted(mMain, PriorityHint(ESTPriority::Medium), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));
	mPriorityNote = MakeTinted(mMain, FText::GetEmpty(), 10, STStyle::Orange, false, true, FMargin(0.f, 3.f, 0.f, 0.f));

	UHorizontalBox* Tools = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	mMain->AddChildToVerticalBox(Tools)->SetPadding(FMargin(0.f, 8.f, 0.f, 2.f));
	AddToLine(Tools, MakeButton(nullptr, LOCTEXT("Copy", "Copy"), [this]()
	{
		if (USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this))
		{
			RCO->CopyPlatformFromMenu(GetPlatform());
		}
	}), true);
	mPaste = MakeButton(nullptr, LOCTEXT("Paste", "Paste"), [this]()
	{
		USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
		if (RCO && GetPlatform())
		{
			mLastEdit = RCO->PastePlatformFromMenu(GetPlatform());
		}
	});
	AddToLine(Tools, mPaste, true, FMargin(0.f));
	MakeButton(mMain, LOCTEXT("Autodetect", "Autodetect from its belts and pipes"), [this]()
	{
		if (USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this))
		{
			UE_LOG(LogSmartTrains, Log, TEXT("Platform menu: autodetect %s"), *GetNameSafe(GetPlatform()));
			RCO->Server_AutodetectPlatform(GetPlatform(), RCO->NextEdit());
		}
	}, FMargin(0.f, 4.f, 0.f, 2.f));
	mCopyToStation = MakeButton(mMain, LOCTEXT("CopyToStation", "Copy to the station's other platforms"), [this]()
	{
		USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
		if (RCO && GetPlatform())
		{
			mLastEdit = RCO->NextEdit();
			UE_LOG(LogSmartTrains, Log, TEXT("Platform menu: copy %s to its station (edit %d)"), *GetPlatform()->GetName(), mLastEdit);
			RCO->Server_CopyPlatformToStation(GetPlatform(), mLastEdit);
		}
	}, FMargin(0.f, 4.f, 0.f, 2.f));
	mCopyHint = MakeTinted(mMain, LOCTEXT("CopyHint", "Gives every platform of this kind in the station these settings, once."), 9, STStyle::Muted);

	UHorizontalBox* Stats = MakeHBox(mMain, FMargin(0.f, 10.f, 0.f, 0.f));
	UVerticalBox* A = MakeVBox(Stats);
	SetFill(A);
	mStatRate = MakeStat(A, LOCTEXT("PlatformRate", "per minute at most"));
	UVerticalBox* B = MakeVBox(Stats, FMargin(4.f, 0.f, 0.f, 0.f));
	SetFill(B);
	mStatLoops = MakeStat(B, LOCTEXT("PlatformLoops", "loops"));
	mNext = MakeTinted(mMain, FText::GetEmpty(), 10, STStyle::Text, false, true, FMargin(0.f, 6.f, 0.f, 0.f));
	mLinksLabel = MakeLabel(mMain, LOCTEXT("LinksLabel", "Taken from here by"));
	mLinks = MakeVBox(mMain);
	mLinksHint = MakeTinted(mMain, LOCTEXT("LinksHint", "Loops belong to the station: its menu's SmartTrains tab shows each loop's cars, route and trains."), 9, STStyle::Muted,
		false, true, FMargin(0.f, 3.f, 0.f, 0.f));
	mLines = MakeTinted(mMain, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));
	mEditedBy = MakeTinted(mMain, FText::GetEmpty(), 9, STStyle::Muted, false, true, FMargin(0.f, 4.f, 0.f, 0.f));

	mPicker = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Root->AddChildToVerticalBox(mPicker);
	mPicker->SetVisibility(ESlateVisibility::Collapsed);
	MakeTitleBar(mPicker, LOCTEXT("PickHeading", "Pick an item"), 20.f);
	mSearch = MakeInput(mPicker, LOCTEXT("SearchHint", "Search items"));
	mSearch->OnChanged = [this](const FString& Text) { FilterPicker(Text); };
	MakeButton(mPicker, LOCTEXT("Cancel", "Cancel"), [this]() { ClosePicker(); });
	USizeBox* ListBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	ListBox->SetMaxDesiredHeight(PickerMaxHeight);
	UScrollBox* ListScroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
	mPickerList = WidgetTree->ConstructWidget<UWrapBox>(UWrapBox::StaticClass());
	mPickerList->SetInnerSlotPadding(FVector2D(4.f, 4.f));
	ListScroll->AddChild(mPickerList);
	ListBox->AddChild(ListScroll);
	mPicker->AddChildToVerticalBox(ListBox)->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));
}

AFGBuildableTrainPlatformCargo* USTPlatformPanel::GetPlatform() const
{
	return STWidgetUtils::GetMenuPlatform(GetMenu());
}

bool USTPlatformPanel::OnShown()
{
	// The game reuses menu widgets, so the panel may still show another platform.
	bHasSettings = false;
	mLastEdit = 0;
	mRole = ESTRole::Off;
	mItems.Reset();
	mDistribution = ESTDistribution::Pull;
	mPriority = ESTPriority::Medium;
	mPriorityNote->SetText(FText::GetEmpty());
	mItemLines.Reset();
	mRowItems.Reset();
	mRows.Reset();
	mItemBox->ClearChildren();
	mLines->SetText(FText::GetEmpty());
	mLinks->ClearChildren();
	mLinksKey.Reset();
	mLinksLabel->SetVisibility(ESlateVisibility::Collapsed);
	mLinks->SetVisibility(ESlateVisibility::Collapsed);
	mTitle->SetText(LOCTEXT("Loading", "Asking the server..."));
	// No number from the platform shown before until this one's arrives.
	mStatRate.Value->SetText(FText::FromString(TEXT("-")));
	mStatLoops.Value->SetText(FText::FromString(TEXT("-")));
	mNext->SetVisibility(ESlateVisibility::Collapsed);
	ClosePicker();
	const AFGBuildableTrainPlatformCargo* Platform = GetPlatform();
	UE_LOG(LogSmartTrains, Log, TEXT("Platform menu for %s"), *GetNameSafe(Platform));
	// The window's layout is still being built during construction; log where the panel landed once it is drawn.
	if (UWorld* World = GetWorld())
	{
		FTimerHandle Handle;
		World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			const UUserWidget* Menu = GetMenu();
			UE_LOG(LogSmartTrains, Log, TEXT("Platform panel geometry: panel at %s size %s; menu %s at %s size %s"),
				*GetCachedGeometry().GetAbsolutePosition().ToString(), *GetCachedGeometry().GetLocalSize().ToString(), *GetNameSafe(Menu),
				Menu ? *Menu->GetCachedGeometry().GetAbsolutePosition().ToString() : TEXT("-"), Menu ? *Menu->GetCachedGeometry().GetLocalSize().ToString() : TEXT("-"));
		}), 0.5f, false);
	}
	return Platform != nullptr;
}

void USTPlatformPanel::RequestView(USTRemoteCallObject* RCO)
{
	if (AFGBuildableTrainPlatformCargo* Platform = GetPlatform())
	{
		RCO->Server_RequestPlatform(Platform);
	}
}

void USTPlatformPanel::Refresh(USTRemoteCallObject* RCO)
{
	const FSTPlatformView* View = RCO->GetPlatformView(GetPlatform());
	if (!View)
	{
		return;
	}
	mTitle->SetText(FText::FromString(View->Title));
	bFluid = View->bFluid;
	if (View->AppliedEdit >= mLastEdit)
	{
		mRole = View->Role;
		mItems = View->Items;
		mDistribution = View->Distribution;
		mPriority = View->Priority;
		mItemLines = View->ItemLines;
		bHasSettings = true;
	}
	mPriorityNote->SetText(FText::FromString(View->PriorityNote));
	// Long readouts stay in /st status; the panel shows the numbers and the next train.
	const bool bWorks = View->Role == ESTRole::Supply || View->Role == ESTRole::Demand;
	mStatRate.Value->SetText(FText::FromString(View->RatePerMinute >= 0.f ? FString::Printf(TEXT("%.0f%s"), View->RatePerMinute, View->bFluid ? TEXT(" m³") : TEXT(""))
		: FString(TEXT("-"))));
	mStatRate.Label->SetText(View->Role == ESTRole::Supply ? LOCTEXT("PlatformRateSupply", "the station makes per minute at most")
		: LOCTEXT("PlatformRateDemand", "the station uses per minute at most"));
	mStatLoops.Value->SetText(FText::AsNumber(View->Loops));
	mStatLoops.Label->SetText(View->Role == ESTRole::Supply ? LOCTEXT("PlatformLoopsSupply", "loops take from here") : LOCTEXT("PlatformLoopsDemand", "trains on its loop"));
	mStatRate.Value->GetParent()->GetParent()->SetVisibility(bWorks ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mStatLoops.Value->GetParent()->GetParent()->SetVisibility(bWorks ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	RefreshLinks(*View, bWorks);
	// The train docked here and the next one due, for any role trains come to (Sink included).
	const bool bNext = bWorks || View->Arrivals.Num() > 0;
	SetLines(mNext, DescribeNextTrains(View->Arrivals));
	mNext->SetVisibility(bNext ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	// Only the reason a consumer gets no train (its problem), not the history.
	TArray<FString> Notes;
	for (const FString& Line : View->Lines)
	{
		if (!Line.StartsWith(TEXT("Recent: ")) && !Line.StartsWith(TEXT("Its station's loop")))
		{
			Notes.Add(Line);
		}
	}
	SetLines(mLines, Notes);
	mCopyToStation->SetVisibility(View->bOnStation ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	mCopyHint->SetVisibility(View->bOnStation ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mEditedBy->SetText(View->EditedBy.IsEmpty() ? FText::GetEmpty() : FText::Format(LOCTEXT("EditedBy", "Last changed by {0}"), FText::FromString(View->EditedBy)));
	RefreshEditor();
}

void USTPlatformPanel::RefreshLinks(const FSTPlatformView& View, bool bWorks)
{
	const bool bSupply = View.Role == ESTRole::Supply;
	FillLinkCards(mLinks, View.Links, bSupply, mLinksKey);
	mLinksLabel->SetText(FText::FromString((bSupply ? FString(TEXT("Taken from here by")) : FString(TEXT("Supplied from"))).ToUpper()));
	const bool bShow = bWorks && View.Links.Num() > 0;
	mLinksLabel->SetVisibility(bShow ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mLinks->SetVisibility(bShow ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mLinksHint->SetVisibility(bWorks && View.bOnStation ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
}

void USTPlatformPanel::SendEdit(const TCHAR* What)
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGBuildableTrainPlatformCargo* Platform = GetPlatform();
	if (!RCO || !Platform)
	{
		return;
	}
	// "Any item" is the Sink role's own rule.
	if (mRole != ESTRole::Sink)
	{
		mItems.RemoveAll([](const FSTItemRule& Rule) { return !Rule.Item; });
	}
	mLastEdit = RCO->NextEdit();
	UE_LOG(LogSmartTrains, Log, TEXT("Platform menu: %s on %s -> %s, %d items (edit %d)"), What, *Platform->GetName(), STNames::Role(mRole), mItems.Num(), mLastEdit);
	RCO->Server_SetPlatform(Platform, mRole, mItems, mLastEdit);
	RefreshEditor();
}

void USTPlatformPanel::SetRole(ESTRole NewRole)
{
	if (!bHasSettings || NewRole == mRole)
	{
		return;
	}
	mRole = NewRole;
	SendEdit(TEXT("role"));
}

void USTPlatformPanel::SetDistribution(ESTDistribution NewDistribution)
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGBuildableTrainPlatformCargo* Platform = GetPlatform();
	if (!bHasSettings || NewDistribution == mDistribution || !RCO || !Platform)
	{
		return;
	}
	mDistribution = NewDistribution;
	mLastEdit = RCO->NextEdit();
	UE_LOG(LogSmartTrains, Log, TEXT("Platform menu: %s on %s (edit %d)"), STNames::Distribution(mDistribution), *Platform->GetName(), mLastEdit);
	RCO->Server_SetPlatformDistribution(Platform, mDistribution, mLastEdit);
	RefreshEditor();
}

void USTPlatformPanel::SetPriority(ESTPriority NewPriority)
{
	USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	AFGBuildableTrainPlatformCargo* Platform = GetPlatform();
	if (!bHasSettings || NewPriority == mPriority || !RCO || !Platform)
	{
		return;
	}
	mPriority = NewPriority;
	mLastEdit = RCO->NextEdit();
	UE_LOG(LogSmartTrains, Log, TEXT("Platform menu: %s priority on %s (edit %d)"), STNames::Priority(mPriority), *Platform->GetName(), mLastEdit);
	RCO->Server_SetPlatformPriority(Platform, mPriority, mLastEdit);
	RefreshEditor();
}

void USTPlatformPanel::AddItem(TSubclassOf<UFGItemDescriptor> Item)
{
	ClosePicker();
	if (mItems.ContainsByPredicate([Item](const FSTItemRule& Rule) { return Rule.Item == Item; }))
	{
		return;
	}
	FSTItemRule& Rule = mItems.AddDefaulted_GetRef();
	Rule.Item = Item;
	SendEdit(TEXT("add item"));
}

void USTPlatformPanel::RemoveItem(int32 Index)
{
	if (mItems.IsValidIndex(Index))
	{
		mItems.RemoveAt(Index);
		SendEdit(TEXT("remove item"));
	}
}

void USTPlatformPanel::RefreshEditor()
{
	SelectSegment(mRoleSegments, static_cast<int32>(mRole), bHasSettings);
	mRoleHint->SetText(RoleHint(mRole));
	const ESlateVisibility DistributionShown = mRole == ESTRole::Supply ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed;
	mDistributionLabel->SetVisibility(DistributionShown);
	mDistributionRow->SetVisibility(DistributionShown);
	mDistributionHint->SetVisibility(DistributionShown);
	mDistributionHint->SetText(DistributionHint(mDistribution));
	SelectSegment(mDistributionSegments, static_cast<int32>(mDistribution), bHasSettings);
	const ESlateVisibility PriorityShown = mRole == ESTRole::Demand ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed;
	mPriorityLabel->SetVisibility(PriorityShown);
	mPriorityRow->SetVisibility(PriorityShown);
	mPriorityHint->SetVisibility(PriorityShown);
	mPriorityHint->SetText(PriorityHint(mPriority));
	SelectSegment(mPrioritySegments, static_cast<int32>(mPriority), bHasSettings);
	mPriorityNote->SetVisibility(mRole == ESTRole::Demand && !mPriorityNote->GetText().IsEmpty() ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	const bool bHasItems = mRole == ESTRole::Supply || mRole == ESTRole::Demand;
	mItemsLabel->SetVisibility(bHasItems ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mItemBox->SetVisibility(bHasItems ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	mAddItem->SetVisibility(bHasItems ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	mAddItem->SetIsEnabled(bHasSettings);
	const USTRemoteCallObject* RCO = USTRemoteCallObject::GetLocal(this);
	mPaste->SetIsEnabled(bHasSettings && RCO && RCO->HasClipboard(bFluid));

	TArray<TSubclassOf<UFGItemDescriptor>> Items;
	for (const FSTItemRule& Rule : mItems)
	{
		Items.Add(Rule.Item);
	}
	if (Items != mRowItems)
	{
		mRowItems = Items;
		RebuildItemRows();
	}
	for (int32 Index = 0; Index < mRows.Num() && Index < mItems.Num(); ++Index)
	{
		const FSTItemRule& Rule = mItems[Index];
		FItemWidgets& Row = mRows[Index];
		if (Row.Readout.IsValid())
		{
			Row.Readout->SetText(mItemLines.IsValidIndex(Index) ? FText::FromString(mItemLines[Index]) : FText::GetEmpty());
		}
	}
	mNoItems->SetVisibility(bHasSettings && mItems.Num() == 0 && bHasItems ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
}

void USTPlatformPanel::RebuildItemRows()
{
	mItemBox->ClearChildren();
	mRows.Reset();
	for (int32 Index = 0; Index < mItems.Num(); ++Index)
	{
		const TSubclassOf<UFGItemDescriptor> Item = mItems[Index].Item;
		FItemWidgets& Row = mRows.AddDefaulted_GetRef();
		UVerticalBox* Box = MakeCard(mItemBox, STStyle::Card, FMargin(8.f, 6.f), FMargin(0.f, 2.f));

		UHorizontalBox* Head = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		Box->AddChildToVerticalBox(Head);
		USizeBox* IconBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		IconBox->SetWidthOverride(28.f);
		IconBox->SetHeightOverride(28.f);
		UImage* Icon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
		if (UTexture2D* Texture = Item ? UFGItemDescriptor::GetSmallIcon(Item) : nullptr)
		{
			Icon->SetBrushFromTexture(Texture);
		}
		else
		{
			IconBox->SetVisibility(ESlateVisibility::Collapsed);
		}
		IconBox->AddChild(Icon);
		AddToLine(Head, IconBox, false, FMargin(0.f, 0.f, 6.f, 0.f));
		UTextBlock* Name = MakeTinted(nullptr, Item ? UFGItemDescriptor::GetItemName(Item) : LOCTEXT("AnyItem", "Any item"), 12, STStyle::Text, true, true);
		AddToLine(Head, Name, true);
		AddToLine(Head, MakeButton(nullptr, LOCTEXT("Remove", "Remove"), [this, Index]() { RemoveItem(Index); }), false, FMargin(0.f));
		Row.Name = Name;
		Row.Icon = Icon;

		Row.Readout = MakeTinted(Box, FText::GetEmpty(), 10, STStyle::Muted, false, true, FMargin(0.f, 3.f, 0.f, 0.f));

	}
	UE_LOG(LogSmartTrains, Verbose, TEXT("Platform menu: %d item rows built"), mRows.Num());
}

void USTPlatformPanel::OpenPicker()
{
	const AFGBuildableTrainPlatformCargo* Platform = GetPlatform();
	mPickerList->ClearChildren();
	mPickerRows.Reset();
	TSet<UClass*> Shown;
	for (const FSTItemRule& Rule : mItems)
	{
		Shown.Add(Rule.Item.Get());
	}
	auto AddRow = [this, &Shown](TSubclassOf<UFGItemDescriptor> Item, const FText& Text)
	{
		Shown.Add(Item.Get());
		USTIconTile* Tile = WidgetTree->ConstructWidget<USTIconTile>(USTIconTile::StaticClass());
		Tile->SetItem(Item ? UFGItemDescriptor::GetSmallIcon(Item) : nullptr, Text);
		Tile->OnClick = [this, Item]() { AddItem(Item); };
		mPickerList->AddChild(Tile);
		mPickerRows.Add({Tile, Item});
	};
	// Items on the platform now come first.
	if (const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr)
	{
		TArray<FInventoryStack> Stacks;
		Inventory->GetInventoryStacks(Stacks);
		for (const FInventoryStack& Stack : Stacks)
		{
			const TSubclassOf<UFGItemDescriptor> Item = Stack.Item.GetItemClass();
			if (Item && !Shown.Contains(Item.Get()))
			{
				AddRow(Item, FText::Format(LOCTEXT("PickHere", "{0} (on this platform)"), UFGItemDescriptor::GetItemName(Item)));
			}
		}
	}
	for (const TSubclassOf<UFGItemDescriptor>& Item : STWidgetUtils::GetPickableItems(this, bFluid))
	{
		if (!Shown.Contains(Item.Get()))
		{
			AddRow(Item, UFGItemDescriptor::GetItemName(Item));
		}
	}
	mSearch->SetTextIfIdle(FString());
	FilterPicker(FString());
	mMain->SetVisibility(ESlateVisibility::Collapsed);
	mPicker->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	UE_LOG(LogSmartTrains, Log, TEXT("Platform menu: item picker opened with %d items"), mPickerRows.Num());
}

void USTPlatformPanel::ClosePicker()
{
	if (mPicker)
	{
		mPicker->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (mMain)
	{
		mMain->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	}
}

void USTPlatformPanel::FilterPicker(const FString& Search)
{
	const FString Wanted = Search.TrimStartAndEnd();
	for (const TPair<TWeakObjectPtr<UWidget>, TSubclassOf<UFGItemDescriptor>>& Each : mPickerRows)
	{
		if (UWidget* Row = Each.Key.Get())
		{
			const FString Name = Each.Value ? UFGItemDescriptor::GetItemName(Each.Value).ToString() : FString(TEXT("Any item"));
			Row->SetVisibility(Wanted.IsEmpty() || Name.Contains(Wanted, ESearchCase::IgnoreCase) ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		}
	}
}

#undef LOCTEXT_NAMESPACE
