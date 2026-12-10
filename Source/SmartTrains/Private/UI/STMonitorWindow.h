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
	void ShowTab(const FSTMonitorView& View);
	void ShowOverview(const FSTMonitorView& View);
	void ShowNetwork(const FSTMonitorView& View);
	// The tab's sort choices, and its rows in the order chosen.
	TArray<FSortChoice> SortChoices(ETab Tab) const;
	void AddSortBar(ETab Tab);
	TArray<const FSTMonitorRow*> Sorted(ETab Tab, const TArray<FSTMonitorRow>& Rows) const;
	// An item row (Network tab and overview): icon, item, verdict and the tab's cells, its advice under it.
	void AddItemRow(const FSTMonitorRow& Row, bool bCells);
	void ShowConsumers(const FSTMonitorView& View);
	void ShowSuppliers(const FSTMonitorView& View);
	void ShowTrains(const FSTMonitorView& View);

	// Table pieces. Width 0 fills the rest of the line.
	UHorizontalBox* AddLine(const FMargin& Spacing = FMargin(0.f, 3.f));
	void AddCell(UHorizontalBox* Line, UWidget* Cell, float Width);
	UTextBlock* MakeCell(const FString& Text, int32 Size, const FLinearColor& Color, bool bWrap = false);
	UWidget* MakeItemIcon(TSubclassOf<UFGItemDescriptor> Item, float Size);
	// A row card: severity on its left edge, and a More toggle when it has details (bHasDetails: the server's, asked
	// for while open; Extra: lines the window adds). Key: USTRemoteCallObject::MonitorKey, or any text for a row
	// without details.
	UHorizontalBox* AddRowCard(uint8 Severity, const FString& Key, bool bHasDetails, const TArray<FString>& Extra = TArray<FString>());
	void ShowTiles(const FSTMonitorView& View);
	// Puts the row's More toggle (from AddRowCard), or a gap as wide, at the end of Line, so all rows' cells line up.
	void FinishRow(UHorizontalBox* Line);
	// The details of the open rows as last received, for the rebuild check.
	FString OpenDetailsSignature(const USTRemoteCallObject* RCO) const;

	UPROPERTY()
	TObjectPtr<UHorizontalBox> mPendingToggle;
	void AddHeader(const TArray<TPair<FText, float>>& Columns);
	void AddDivider();
	void AddHeading(const FText& Text);
	void AddDetails(const TArray<FString>& Lines, float Indent);
	void AddNote(const FText& Text, const FLinearColor& Color);
	// A row's Title, Verdict and cells with the tab's widths, and its details for rows that aren't fine.
	void AddRow(const FSTMonitorRow& Row, bool bIcon, const TArray<float>& Widths, float TitleWidth, float VerdictWidth);
	void RestoreGameInput();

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
	// The text of the view shown and the tab it was shown in, to rebuild only when either changes.
	FString mShown;
	ETab mShownTab = ETab::Overview;

	// The tab and each tab's sort choice (index into SortChoices), kept while the game runs.
	static ETab sTab;
	static int32 sSort[5];
	static TWeakObjectPtr<USTMonitorWindow> sOpen;
};
