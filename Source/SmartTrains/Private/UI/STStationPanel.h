#pragma once

#include "CoreMinimal.h"
#include "STTypes.h"
#include "UI/STPanel.h"
#include "UI/STStationTab.h"
#include "STStationPanel.generated.h"

class AFGTrainStationIdentifier;
class USTButton;
class UTextBlock;

// "SmartTrains" section added under the train and station lists of the vanilla station menu (Widget_TrainStationNew):
// its platforms in order with their roles and items, and for a consumer its service (trains against its share, rate,
// round trip, use) and suppliers; for a supplier what it offers and what services take.
UCLASS()
class USTStationPanel : public USTPanel
{
	GENERATED_BODY()

protected:
	virtual void BuildContent(UVerticalBox* Root) override;
	virtual bool OnShown() override;
	virtual void RequestView(USTRemoteCallObject* RCO) override;
	virtual void Refresh(USTRemoteCallObject* RCO) override;
	virtual FMargin GetOuterPadding() const override { return FMargin(10.f, 8.f, 10.f, 10.f); }
	virtual FName GetStyleSource() const override { return TEXT("TextBlock_0"); }

	AFGTrainStationIdentifier* GetStation() const;

	// Sends a priority for every Demand platform of the station.
	void SetPriority(ESTPriority NewPriority);

	// A service's cars (an icon each) and its stops in order, on one line.
	struct FRouteLine
	{
		UHorizontalBox* Cars = nullptr;
		TArray<UImage*> Icons;
		UTextBlock* Stops = nullptr;
	};
	FRouteLine MakeRouteLine(UPanelWidget* Parent);
	void SetRouteLine(FRouteLine& Line, const struct FSTServiceView& Service);

	// A card per service loading here (Services without the station's own), in mServices.
	struct FServiceCard
	{
		UWidget* Root = nullptr;
		UTextBlock* Name = nullptr;
		UTextBlock* Trains = nullptr;
		UTextBlock* Detail = nullptr;
		FRouteLine Route;
		UTextBlock* Problem = nullptr;
	};
	void FillServiceCards(const TArray<struct FSTServiceView>& Services);
	TArray<FServiceCard> mServiceCards;

	// A platform's tile in the strip: its number and role, its items (an icon and name each), and its priority.
	struct FTileLine
	{
		UWidget* Root = nullptr;
		UImage* Icon = nullptr;
		UTextBlock* Name = nullptr;
	};
	struct FTile
	{
		UWidget* Root = nullptr;
		UBorder* Edge = nullptr;
		UBorder* Face = nullptr;
		UTextBlock* Label = nullptr;
		UTextBlock* Empty = nullptr;
		UVerticalBox* Lines = nullptr;
		TArray<FTileLine> Items;
		UTextBlock* Priority = nullptr;
	};
	FTile MakeTile();
	void SetTile(FTile& Tile, const struct FSTPlatformChip& Chip);
	TArray<FTile> mTiles;

	// Station name from its factory: shows it (bApply false) or renames the station.
	void SendRename(bool bApply);
	// Shows the lines and turns the rename button into its confirm step while its preview can be applied (Ready 1).
	void ShowSetUp(const TArray<FString>& Lines, uint8 Ready);
	// The station panel's widgets (none of them in the set-up bar, which shares the class).
	FBadge mRole;

	// "Loads Iron Plate · Unloads Iron Ore", from its platforms.
	UPROPERTY()
	TObjectPtr<UTextBlock> mSummary;

	UPROPERTY()
	TObjectPtr<class UWrapBox> mStrip;

	// Sink station: every cargo platform a Sink, or all off again; two clicks either way, as it replaces every
	// platform's settings.
	void ClickSink();

	UPROPERTY()
	TObjectPtr<USTButton> mSink;

	UPROPERTY()
	TObjectPtr<UTextBlock> mSinkHint;

	bool bAllSink = false;
	bool bSinkArmed = false;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mConsumer;

	UPROPERTY()
	TObjectPtr<class USTRing> mRing;

	UPROPERTY()
	TObjectPtr<UTextBlock> mRingText;

	FStat mRate;
	FStat mTrip;
	FStat mShare;
	FStat mServed;

	UPROPERTY()
	TObjectPtr<UTextBlock> mNote;

	// Its own service's cars and route.
	FRouteLine mOwnRoute;

	// Its Demand platforms' priority: Low, Medium and High (none selected while they differ), what the choice does, and
	// why its service runs at a higher one (FSTStationView::PriorityNote).
	UPROPERTY()
	TArray<TObjectPtr<class USTSegment>> mPrioritySegments;

	UPROPERTY()
	TObjectPtr<UTextBlock> mPriorityHint;

	UPROPERTY()
	TObjectPtr<UTextBlock> mPriorityNote;

	ESTPriority mPriority = ESTPriority::Medium;
	bool bPriorityMixed = false;
	// Edit number of the last priority click; older readouts don't undo it.
	int32 mPriorityEdit = 0;

	// Trains due here (FillArrivalCards), or a line saying none is.
	UPROPERTY()
	TObjectPtr<UTextBlock> mArrivalsLabel;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mArrivals;

	TArray<FCard> mArrivalCards;

	UPROPERTY()
	TObjectPtr<UTextBlock> mArrivalsMore;

	UPROPERTY()
	TObjectPtr<UTextBlock> mNoArrivals;

	// A consumer's suppliers (FillLinkCards).
	UPROPERTY()
	TObjectPtr<UTextBlock> mSuppliedLabel;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mSupplied;

	TArray<FCard> mSuppliedCards;

	// What a supplier offers, item by item.
	UPROPERTY()
	TObjectPtr<UTextBlock> mSourcesLabel;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mSources;

	TArray<FCard> mSourceCards;

	// Every service it takes part in: its own (mConsumer), then a card per service loading here (FillServiceCards).
	UPROPERTY()
	TObjectPtr<UTextBlock> mServicesLabel;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mServices;

	UPROPERTY()
	TObjectPtr<USTButton> mRename;

	UPROPERTY()
	TObjectPtr<UTextBlock> mSetUpLines;

	// 1 while the rename button may confirm its preview.
	uint8 mSetupReady = 0;
};

// Autodetect all platforms and Rename from factory, side by side under the station name on the station menu's first
// tab (Widget_TrainStationNew, VerticalBox_0). One row: that box doesn't push the rest of the menu down. It also adds
// the menu's SmartTrains tab (STStationTab) with the station panel as its page.
UCLASS()
class USTStationSetupBar : public USTStationPanel
{
	GENERATED_BODY()

protected:
	// Adds the SmartTrains tab once per menu widget; without the menu's tabs, the panel goes under this bar instead.
	void InstallTab();

	// The tab's page: a canvas with the content background and a scroll box with the station panel.
	UPROPERTY()
	TObjectPtr<class UCanvasPanel> mTabPage;

	// The station panel under this bar when the menu has no room for a tab.
	UPROPERTY()
	TObjectPtr<USTStationPanel> mFallbackPanel;

	FTimerHandle mOffsetTimer;

	// The menu's tab parts once the tab is added (they live as long as the menu, which holds this bar).
	STStationTab::FParts mTabParts;

	// Bound to the sliding tabs' OnActiveTabChanged: the tabs switch pages after remaking their buttons and on each click,
	// and the drawn row of pages is checked against the menu's then (STStationTab::SyncRow).
	UFUNCTION()
	void OnStationTabChanged(UWidget* PreviouslyActiveWidget, UWidget* ActiveWidget);

	virtual void BuildContent(UVerticalBox* Root) override;
	virtual bool OnShown() override;
	virtual FMargin GetOuterPadding() const override { return FMargin(0.f, 6.f, 0.f, 0.f); }

	// The bar has no room for the message line (the SmartTrains section further down shows it in full): the Autodetect
	// button shows its own result for a few seconds instead.
	virtual void ShowServerMessage(USTRemoteCallObject* RCO) override;

	// First click asks to confirm (it overwrites platforms set up already), the second runs it.
	void ClickAutodetect();

	UPROPERTY()
	TObjectPtr<USTButton> mAutodetect;

	bool bAutodetectArmed = false;
	// When Autodetect all was sent (world seconds); its answer is the first server message after it. -1: none awaited.
	double mAutodetectSentAt = -1.0;
	// Until when the button shows the result (world seconds).
	double mResultUntil = -1.0;
};
