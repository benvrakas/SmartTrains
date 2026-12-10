#pragma once

#include "CoreMinimal.h"
#include "UI/STPanel.h"
#include "STMigrationWindow.generated.h"

class APlayerController;
class UBorder;
class UFGItemDescriptor;
class UHorizontalBox;
class USTButton;
class USTRow;
class USTTextInput;
enum class ESTRole : uint8;
class UTextBlock;
class UVerticalBox;
struct FSTMigrationPlatformRow;
struct FSTMigrationRow;
struct FSTMigrationView;

// Migration window opened by "/st migrate". A toolbar (Preview, Undo, and with beta tools Test copy and Backup), three
// tabs and an apply bar:
// - Stations: a search field and filters (what changes, what to check, role, ticked), then one row per station (tick,
//   station, new name while names are applied, platforms, status); clicking a station opens its platforms with role,
//   item icons and confidence. Stations applying would leave as they are show "No change" and can't be ticked.
// - Trains: the same search and tick filter, one row per train, ticked to be managed.
// - Result: what the last step said.
// - Apply bar: what Apply changes (platform roles, station names, managed trains, any mix), what it would do with the
//   ticks and filters as they are, and one Apply button.
// A full-screen popup; Close or Escape closes it.
UCLASS()
class USTMigrationWindow : public USTPanel
{
	GENERATED_BODY()

public:
	// Opens the window for Controller's local player shortly after the chat closes, or brings an open one up to date.
	static void Open(APlayerController* Controller);

	void Close();

protected:
	virtual UWidget* WrapRoot(UVerticalBox* Root) override;
	virtual void BuildContent(UVerticalBox* Root) override;
	virtual bool OnShown() override;
	virtual void OnHidden() override;
	virtual void Refresh(USTRemoteCallObject* RCO) override;
	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;

private:
	enum class ETab : uint8
	{
		Stations,
		Trains,
		Result,
	};
	// Which stations the Stations tab shows by what applying does to them.
	enum class EShow : uint8
	{
		Changes,
		NeedsLook,
		NoChange,
		All,
	};
	enum class ERoleFilter : uint8
	{
		Any,
		Supply,
		Demand,
	};
	enum class ETickFilter : uint8
	{
		Any,
		Ticked,
		NotTicked,
	};
	// What the ticks and the Change switches would apply.
	struct FPlan
	{
		TArray<int32> Stations;
		TArray<int32> Trains;
		int32 Platforms = 0;
		int32 Renames = 0;
		// Renamed stations whose new name the server is still working out.
		int32 NamesPending = 0;
	};

	static void Create(APlayerController* Controller);

	void SendMigration(uint8 Step, const TArray<FString>& Selection = TArray<FString>());
	// Asks the server for a preview.
	void SendPreview();
	void ApplyTicked();
	FPlan MakePlan(const FSTMigrationView& View) const;
	// The apply bar: the Change switches' state, what Apply would do, and the button's label.
	void ShowApplyBar(const FSTMigrationView& View);
	// The filter chips of the open tab (the search field stays, so typing keeps its focus).
	void ShowFilters(const FSTMigrationView& View);
	void RestoreGameInput();

	void SelectTab(ETab Tab);
	void UpdateTabs(const FSTMigrationView& View);
	// Rebuilds the open tab from the latest view.
	void ShowTab();
	void ShowStations(const FSTMigrationView& View);
	void ShowTrains(const FSTMigrationView& View);
	void ShowResult(const FSTMigrationView& View);
	// A row of choice chips: Label, then one segment per choice, Selected highlighted.
	void AddChips(UVerticalBox* Box, const FText& Label, const TArray<FText>& Choices, int32 Selected, TFunction<void(int32)> OnPick);
	// Column headings of the stations table.
	void AddStationHeadings();
	void AddStation(const FSTMigrationRow& Row);
	// Sends a platform's role and items set by hand, and ticks its station.
	// The item picker under a platform being changed: a search field and every item that fits, its items first.
	void AddTrain(const FSTMigrationRow& Row);
	// Ticks or unticks every row of a kind that the filters show and applying would change.
	void SetAllTicks(bool bStations, bool bTicked);
	// True if the filters and search show Row.
	bool Passes(const FSTMigrationRow& Row) const;
	// True if applying with the Change switches as set would change Row (a train: when trains are applied).
	bool Changes(const FSTMigrationRow& Row) const;
	bool MatchesSearch(const FSTMigrationRow& Row) const;

	// Table pieces. Width 0 fills the rest of the line.
	UHorizontalBox* AddLine(const FMargin& Spacing = FMargin(0.f, 3.f));
	void AddCell(UHorizontalBox* Line, UWidget* Cell, float Width);
	UTextBlock* MakeCell(const FString& Text, int32 Size, const FLinearColor& Color, bool bWrap = false);
	UWidget* MakeIcon(TSubclassOf<UFGItemDescriptor> Item, float Size);
	void AddDivider();
	void AddHeading(const FText& Text);
	void AddNote(const FString& Text, const FLinearColor& Color, float Indent = 0.f);

	UPROPERTY()
	TObjectPtr<USTButton> mApply;

	UPROPERTY()
	TObjectPtr<USTButton> mUndo;

	UPROPERTY()
	TObjectPtr<UWidget> mBetaRow;

	UPROPERTY()
	TObjectPtr<UTextBlock> mStatus;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mContent;

	UPROPERTY()
	TObjectPtr<UWidget> mFilterArea;

	UPROPERTY()
	TObjectPtr<class USTTextInput> mSearch;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mFilterChips;

	UPROPERTY()
	TObjectPtr<UWidget> mApplyBar;

	UPROPERTY()
	TObjectPtr<UTextBlock> mSummary;

	UPROPERTY()
	TArray<TObjectPtr<class USTSegment>> mScope;

	struct FTabWidgets
	{
		TWeakObjectPtr<USTButton> Button;
		TWeakObjectPtr<UBorder> Underline;
	};
	TArray<FTabWidgets> mTabs;

	// Ticks per row, keyed "S3" / "T5", and the stations opened to their platforms.
	TMap<FString, bool> mTicked;
	TSet<FString> mExpanded;

	// The platform whose items are being picked ("S3/2": station row key and platform number), the picker's search
	// text and its rows with their item names.

	// What Apply changes: platform roles, station names (station set-up names), managed trains.
	static bool sApplyPlatforms;
	static bool sApplyNames;
	static bool sApplyTrains;
	static ETab sTab;
	static EShow sShow;
	static ERoleFilter sRole;
	static ETickFilter sStationTicks;
	static ETickFilter sTrainTicks;
	static FString sSearch;

	TWeakObjectPtr<APlayerController> mController;
	bool bInputTaken = false;
	// Applying without a test copy or backup takes a second click.
	bool bApplyArmed = false;
	// A preview was asked for and hasn't come back yet (FPlatformTime seconds when asked; 0: none).
	double mPreviewSentAt = 0.0;
	int32 mShownSerial = -1;

	static TWeakObjectPtr<USTMigrationWindow> sOpen;
};
