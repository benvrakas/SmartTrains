#pragma once

#include "CoreMinimal.h"
#include "STTypes.h"
#include "UI/STPanel.h"
#include "STPlatformPanel.generated.h"

class AFGBuildableTrainPlatformCargo;
class UHorizontalBox;
class UImage;
class USTButton;
class USTRow;
class USTTextInput;
class UTextBlock;
class UFGItemDescriptor;

// SmartTrains settings of one freight or fluid platform: role, items, an item picker, copy/paste, the station switch,
// and the live readout. Shown in its own window
// (USTPlatformWindow), opened from the platform menu. Edits are sent at once; the panel keeps its own copy
// until the server's readout includes them.
UCLASS()
class USTPlatformPanel : public USTPanel
{
	GENERATED_BODY()

protected:
	virtual void BuildContent(UVerticalBox* Root) override;
	virtual UWidget* WrapRoot(UVerticalBox* Root) override;
	virtual bool OnShown() override;
	virtual void RequestView(USTRemoteCallObject* RCO) override;
	virtual void Refresh(USTRemoteCallObject* RCO) override;
	virtual FName GetStyleSource() const override { return TEXT("StationSettingText"); }
	// False in a window that has a title of its own.
	virtual bool ShowsHeading() const { return true; }

private:
	// Widgets of one item's rows.
	struct FItemWidgets
	{
		TWeakObjectPtr<UTextBlock> Name;
		TWeakObjectPtr<UImage> Icon;
		TWeakObjectPtr<UTextBlock> Readout;
	};

	AFGBuildableTrainPlatformCargo* GetPlatform() const;

	// Sends the panel's copy of the settings to the server.
	void SendEdit(const TCHAR* What);

	void SetRole(ESTRole NewRole);
	// Supply platforms: push or pull; Demand platforms: priority. Each sent to the server on its own.
	void SetDistribution(ESTDistribution NewDistribution);
	void SetPriority(ESTPriority NewPriority);
	void AddItem(TSubclassOf<UFGItemDescriptor> Item);
	void RemoveItem(int32 Index);

	// Rebuilds the item rows if the item list changed, then updates all texts.
	void RefreshEditor();
	// Rebuilds the service or supplier cards when the view's rows change; shown only for Supply and Demand.
	void RefreshLinks(const struct FSTPlatformView& View, bool bWorks);
	void RebuildItemRows();

	void OpenPicker();
	void ClosePicker();
	void FilterPicker(const FString& Search);

	// Settings as the player last set them (or as the server last reported them).
	ESTRole mRole = ESTRole::Off;
	TArray<FSTItemRule> mItems;
	ESTDistribution mDistribution = ESTDistribution::Pull;
	ESTPriority mPriority = ESTPriority::Medium;
	bool bHasSettings = false;
	bool bFluid = false;
	// Edit number of this panel's last change; older readouts don't overwrite the panel's copy.
	int32 mLastEdit = 0;
	TArray<FString> mItemLines;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mMain;

	// Push or pull, shown for Supply platforms: its label, Pull and Push segments, and what the choice does.
	UPROPERTY()
	TObjectPtr<UWidget> mDistributionLabel;

	UPROPERTY()
	TObjectPtr<UWidget> mDistributionRow;

	UPROPERTY()
	TArray<TObjectPtr<class USTSegment>> mDistributionSegments;

	UPROPERTY()
	TObjectPtr<UTextBlock> mDistributionHint;

	// Priority, shown for Demand platforms: its label, Low, Medium and High segments, what the choice does, and why it
	// runs at a higher one (FSTPlatformView::PriorityNote).
	UPROPERTY()
	TObjectPtr<UWidget> mPriorityLabel;

	UPROPERTY()
	TObjectPtr<UWidget> mPriorityRow;

	UPROPERTY()
	TArray<TObjectPtr<class USTSegment>> mPrioritySegments;

	UPROPERTY()
	TObjectPtr<UTextBlock> mPriorityHint;

	UPROPERTY()
	TObjectPtr<UTextBlock> mPriorityNote;

	UPROPERTY()
	TObjectPtr<UTextBlock> mTitle;

	// Off, Supply, Demand, Sink.
	UPROPERTY()
	TArray<TObjectPtr<class USTSegment>> mRoleSegments;

	FStat mStatRate;
	FStat mStatServices;

	UPROPERTY()
	TObjectPtr<UTextBlock> mNext;

	// Supply: the services taking its items from its station; Demand: its items' suppliers. One card each.
	UPROPERTY()
	TObjectPtr<UTextBlock> mLinksLabel;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mLinks;

	// Where the services are shown: the station menu.
	UPROPERTY()
	TObjectPtr<UTextBlock> mLinksHint;

	// What the cards were built for.
	FString mLinksKey;

	// The "Items" heading, hidden with the item list where a role has no items (Off, Sink).
	UPROPERTY()
	TObjectPtr<UTextBlock> mItemsLabel;

	UPROPERTY()
	TObjectPtr<UTextBlock> mRoleHint;

	UPROPERTY()
	TObjectPtr<UTextBlock> mNoItems;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mItemBox;

	UPROPERTY()
	TObjectPtr<USTButton> mAddItem;

	UPROPERTY()
	TObjectPtr<USTButton> mPaste;

	UPROPERTY()
	TObjectPtr<USTButton> mCopyToStation;

	UPROPERTY()
	TObjectPtr<UTextBlock> mCopyHint;

	UPROPERTY()
	TObjectPtr<UTextBlock> mLines;

	UPROPERTY()
	TObjectPtr<UTextBlock> mEditedBy;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mPicker;

	UPROPERTY()
	TObjectPtr<USTTextInput> mSearch;

	UPROPERTY()
	TObjectPtr<class UWrapBox> mPickerList;

	TArray<FItemWidgets> mRows;
	// Items the rows were built for.
	TArray<TSubclassOf<UFGItemDescriptor>> mRowItems;
	// Picker rows and the item each stands for (null: any item).
	TArray<TPair<TWeakObjectPtr<UWidget>, TSubclassOf<UFGItemDescriptor>>> mPickerRows;
	bool bPickerBuiltFluid = false;
	bool bPickerBuilt = false;
};
