#pragma once

#include "CoreMinimal.h"
#include "UI/STPanel.h"
#include "STMonitorWindow.generated.h"

class APlayerController;
class UBorder;
class UFGItemDescriptor;
class UHorizontalBox;
class UTextBlock;
class UVerticalBox;
struct FSTMonitorRow;
struct FSTMonitorView;

// The service plan's monitor opened by "/st monitor": tiles on top, then tabs: Overview (the network's health, its
// biggest bottlenecks, what needs a look, unused output), Network (every item made and used on the rail network,
// biggest bottleneck first), Consumers (each consumer's pattern, trains against its share, rate, round trip, what it
// can get), Suppliers (what each makes and services take) and Trains (state and service). Network, Consumers and
// Suppliers have a sort bar. Rows open their details on a click of their toggle. A popup on the viewport, refreshed
// every second; Close or Escape closes it.
UCLASS()
class USTMonitorWindow : public USTPanel
{
	GENERATED_BODY()

public:
	// Opens the window for Controller's local player shortly after the chat closes.
	static void Open(APlayerController* Controller);

	void Close();

protected:
	virtual UWidget* WrapRoot(UVerticalBox* Root) override;
	virtual void BuildContent(UVerticalBox* Root) override;
	virtual void OnHidden() override;
	virtual void RequestView(USTRemoteCallObject* RCO) override;
	virtual void Refresh(USTRemoteCallObject* RCO) override;
	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;

private:
	enum class ETab : uint8
	{
		Overview,
		Network,
		Consumers,
		Suppliers,
		Trains,
	};
	// Row orders of the sort bars. Default: the server's order (status, or biggest bottleneck for items).
	enum class ESort : uint8
	{
		Default,
		// Taken (or got) per made furthest from 1 in either direction first.
		Imbalance,
		Name,
		// Values[Column] high or low first.
		High,
		Low,
	};
	struct FSortChoice
	{
		FText Label;
		ESort Sort = ESort::Default;
		int32 Column = INDEX_NONE;
	};

	static void Create(APlayerController* Controller);

	void SelectTab(ETab Tab);
	void UpdateTabs(const FSTMonitorView& View);
	// Shows the view in the tab: its frame (notes, headings, sort bar, column headings and lists) is made when the tab is
	// first shown (BuildTab), then each readout fills it in place.
	void ShowTab(const FSTMonitorView& View);
	void BuildTab();
	void FillOverview(const FSTMonitorView& View);
	void FillNetwork(const FSTMonitorView& View);
	void FillConsumers(const FSTMonitorView& View);
	void FillSuppliers(const FSTMonitorView& View);
	void FillTrains(const FSTMonitorView& View);
	// The tab's sort choices, and its rows in the order chosen.
	TArray<FSortChoice> SortChoices(ETab Tab) const;
	void AddSortBar(ETab Tab);
	// Marks the tab's sort choice on its sort bar.
	void SelectSort(ETab Tab);
	TArray<const FSTMonitorRow*> Sorted(ETab Tab, const TArray<FSTMonitorRow>& Rows) const;
	void ShowTiles(const FSTMonitorView& View);
	// The details of the open rows as last received, for the refresh check.
	FString OpenDetailsSignature(const USTRemoteCallObject* RCO) const;

	// Table pieces. Width 0 fills the rest of the line.
	UHorizontalBox* AddLine(const FMargin& Spacing = FMargin(0.f, 3.f));
	void AddCell(UHorizontalBox* Line, UWidget* Cell, float Width);
	UTextBlock* MakeCell(int32 Size, const FLinearColor& Color, bool bWrap = false);
	UWidget* AddHeader(const TArray<TPair<FText, float>>& Columns);
	UTextBlock* AddHeading(const FText& Text);
	UTextBlock* AddNote(const FText& Text, const FLinearColor& Color);
	// An item icon with the item's name as its tooltip.
	static void SetItemIcon(UImage* Icon, TSubclassOf<UFGItemDescriptor> Item);

	// A tile on top or a health card on the overview: a big value over its label (and advice).
	struct FTileCard
	{
		UWidget* Root = nullptr;
		UBorder* Box = nullptr;
		UTextBlock* Verdict = nullptr;
		UTextBlock* Title = nullptr;
		UTextBlock* Advice = nullptr;
	};
	FTileCard MakeTileCard(UHorizontalBox* Parent, int32 VerdictSize, bool bAdvice);

	// A table row: a card with severity on its edge, a line of cells, a More toggle at its end (rows made with one) and
	// the details under it while open. Each kind fills the cells it made.
	struct FRow
	{
		UWidget* Root = nullptr;
		UBorder* Card = nullptr;
		UHorizontalBox* Line = nullptr;
		UImage* Icon = nullptr;
		UTextBlock* Title = nullptr;
		UTextBlock* Sub = nullptr;
		TArray<UTextBlock*> Cells;
		UHorizontalBox* Pattern = nullptr;
		TArray<UImage*> PatternIcons;
		UHorizontalBox* Pips = nullptr;
		TArray<UBorder*> PipBoxes;
		UTextBlock* PipText = nullptr;
		class USTSegment* Toggle = nullptr;
		// What the toggle was last set up for.
		FString Key;
		bool bHasDetails = false;
		UTextBlock* Details = nullptr;
	};
	FRow MakeRowFrame(UVerticalBox* List);
	void AddToggle(FRow& Row);
	// The card's severity, and the toggle and details for Key (USTRemoteCallObject::MonitorKey; bHasDetails: the
	// server's, asked for while open; Extra: lines the window adds).
	void SetRowFrame(FRow& Row, uint8 Severity, const FString& Key, bool bHasDetails, const TArray<FString>& Extra);
	// Item rows (Network tab, overview) and supplier rows: icon, name (and advice under it), verdict and cells.
	FRow MakeIconRow(UVerticalBox* List, float VerdictWidth, TArrayView<const float> Widths);
	void FillIconRow(FRow& Row, const FSTMonitorRow& Data, TCHAR Kind, bool bAdviceUnder);
	// Consumer rows: name over verdict, pattern, trains against share as pips, and cells.
	FRow MakeConsumerRow(UVerticalBox* List);
	void FillConsumerRow(FRow& Row, const FSTMonitorRow& Data);
	// Train rows: name, state and service.
	FRow MakeTrainRow(UVerticalBox* List);
	void FillTrainRow(FRow& Row, const FSTMonitorRow& Data);
	// The overview's rows needing a look: name, verdict and advice, no toggle.
	FRow MakeLookRow(UVerticalBox* List);
	void FillLookRow(FRow& Row, const FSTMonitorRow& Data);
	// Fills List with an item row per entry (bCells: the Network tab's cells, else the overview's).
	void FillItemRows(int32 List, const TArray<const FSTMonitorRow*>& Rows, bool bCells);
	// Shows the note of an empty list (Text in Color), or hides it.
	void SetEmpty(int32 List, bool bEmpty, const FText& Text, const FLinearColor& Color);
	void RestoreGameInput();

	// The frame of the tab shown (BuildTab).
	struct FTabParts
	{
		// Overview: health cards.
		UHorizontalBox* Health = nullptr;
		TArray<FTileCard> HealthCards;
		// Network: how to read it.
		UTextBlock* Intro = nullptr;
		UWidget* SortBar = nullptr;
		TArray<USTSegment*> SortSegments;
		UWidget* Header = nullptr;
		// Overview: bottlenecks, rows needing a look, unused output. Other tabs: their rows in the first. Each with a
		// heading (overview) and the note shown while it is empty.
		UVerticalBox* Lists[3] = {};
		TArray<FRow> Rows[3];
		UTextBlock* Headings[3] = {};
		UTextBlock* Empty[3] = {};
	};
	FTabParts mParts;
	ETab mBuiltTab = ETab::Overview;
	bool bTabBuilt = false;
	TArray<FTileCard> mTileCards;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mContent;

	UPROPERTY()
	TObjectPtr<UTextBlock> mWindowText;

	UPROPERTY()
	TArray<TObjectPtr<class USTSegment>> mTabs;

	UPROPERTY()
	TObjectPtr<UHorizontalBox> mTiles;

	// Rows whose details are open, by key.
	TSet<FString> mExpanded;

	TWeakObjectPtr<APlayerController> mController;
	bool bInputTaken = false;
	// The text of the view shown and the tab it was shown in, to refresh only when either changes.
	FString mShown;
	ETab mShownTab = ETab::Overview;

	// The tab and each tab's sort choice (index into SortChoices), kept while the game runs.
	static ETab sTab;
	static int32 sSort[5];
	static TWeakObjectPtr<USTMonitorWindow> sOpen;
};
