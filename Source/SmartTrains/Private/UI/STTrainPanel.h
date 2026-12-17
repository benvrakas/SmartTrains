#pragma once

#include "CoreMinimal.h"
#include "STViews.h"
#include "UI/STPanel.h"
#include "STTrainPanel.generated.h"

class AFGTrain;
class UBorder;
class UImage;
class USTBar;
class USTButton;
class UTextBlock;
class UWidget;
class UWrapBox;

// What the locomotive panel and the ride HUD both show of a managed train: its state, its pattern as car tiles with
// fill bars, its service's stops and its consumer's numbers (Docs/Architecture.md, "UI").
UCLASS(Abstract)
class USTTrainDisplay : public USTPanel
{
	GENERATED_BODY()

protected:
	// Adds the state line, the pattern, the stops and the numbers to Root.
	void BuildTrainContent(UVerticalBox* Root);
	// Shows View in them.
	void ShowTrain(const FSTTrainView& View);

	virtual AFGTrain* GetTrain() const { return nullptr; }
	virtual void RequestView(USTRemoteCallObject* RCO) override;

	// The state's badge text and colour.
	static FText StateText(uint8 State);
	static FLinearColor StateColor(uint8 State);

	FBadge mState;

	UPROPERTY()
	TObjectPtr<UTextBlock> mServes;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mTrainSection;

	UPROPERTY()
	TObjectPtr<UWrapBox> mCars;

	UPROPERTY()
	TObjectPtr<UVerticalBox> mStops;

	FStat mStatTrains;
	FStat mStatRate;
	FStat mStatTrip;

	UPROPERTY()
	TObjectPtr<UTextBlock> mDepotLine;

private:
	// A vehicle's tile: its place ("Car 2", "Locomotive"), its item, how full it is and where it loads and unloads.
	struct FCarWidgets
	{
		UWidget* Root = nullptr;
		class USizeBox* Width = nullptr;
		UBorder* Face = nullptr;
		UTextBlock* Label = nullptr;
		UWidget* Top = nullptr;
		UImage* Icon = nullptr;
		UTextBlock* Name = nullptr;
		USTBar* Bar = nullptr;
		UTextBlock* Amount = nullptr;
		UTextBlock* Work = nullptr;
	};
	struct FStopWidgets
	{
		UWidget* Root = nullptr;
		UBorder* Row = nullptr;
		FBadge Number;
		UTextBlock* Name = nullptr;
		UTextBlock* Right = nullptr;
	};
	TArray<FCarWidgets> mCarWidgets;
	TArray<FStopWidgets> mStopWidgets;
};

// SmartTrains section in the Timetable column of the vanilla locomotive menu (Widget_Locomotive_Menu), under the
// stop list: the managed switch, the train's state, pattern, service and numbers, and Hold / Resume. While the train is
// managed, the vanilla "Edit timetable" button is switched off, so the timetable shows read-only.
UCLASS()
class USTTrainPanel : public USTTrainDisplay
{
	GENERATED_BODY()

protected:
	virtual UWidget* WrapRoot(UVerticalBox* Root) override;
	virtual void BuildContent(UVerticalBox* Root) override;
	virtual bool OnShown() override;
	virtual void OnHidden() override;
	virtual void Refresh(USTRemoteCallObject* RCO) override;
	virtual FName GetStyleSource() const override { return TEXT("TextBlock_185"); }
	virtual AFGTrain* GetTrain() const override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
	// Caps the panel's height so the column's stop list above keeps room for its stops (the column's height is fixed).
	void FitHeight();

	// Switches the vanilla timetable edit button off (locked) or back on.
	void SetEditLocked(bool bLocked);

	void Send(uint8 Action);

	UPROPERTY()
	TObjectPtr<class USTSegment> mManage;

	UPROPERTY()
	TObjectPtr<USTButton> mHold;

	UPROPERTY()
	TObjectPtr<UTextBlock> mFooter;

	UPROPERTY()
	TObjectPtr<class USizeBox> mHeight;

	TWeakObjectPtr<UWidget> mEditButton;
	bool bEditLocked = false;
	bool bManaged = false;
	bool bHeld = false;
};
