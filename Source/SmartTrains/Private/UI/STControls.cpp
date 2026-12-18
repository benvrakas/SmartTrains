#include "UI/STControls.h"
#include "Components/ButtonSlot.h"
#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Components/Button.h"
#include "Components/EditableText.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "SmartTrains.h"
#include "Styling/CoreStyle.h"
#include "UI/STStyle.h"
#include "UI/STWidgetUtils.h"

//~ USTButton

void USTButton::SetText(const FText& Text)
{
	BuildTree();
	mText = Text;
	if (bFitToSlot)
	{
		SetToolTipText(Text);
	}
	mLabel->SetText(Text);
}

void USTButton::SetFont(const FSlateFontInfo& Font)
{
	BuildTree();
	mLabel->SetFont(Font);
}

void USTButton::SetFixedWidth(float Width)
{
	BuildTree();
	if (Width > 0.f)
	{
		mFrame->SetWidthOverride(Width);
	}
	else
	{
		mFrame->ClearWidthOverride();
	}
}

void USTButton::SetFitToSlot(float MaxWidth)
{
	BuildTree();
	bFitToSlot = true;
	mFrame->SetMaxDesiredWidth(MaxWidth);
	mLabel->SetAutoWrapText(false);
	mLabel->SetClipping(EWidgetClipping::ClipToBounds);
	mLabel->SetTextOverflowPolicy(ETextOverflowPolicy::Ellipsis);
	SetText(mText);
}

TSharedRef<SWidget> USTButton::RebuildWidget()
{
	BuildTree();
	return Super::RebuildWidget();
}

void USTButton::BuildTree()
{
	if (!WidgetTree)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"), RF_Transient);
	}
	if (WidgetTree->RootWidget)
	{
		return;
	}
	mFrame = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	WidgetTree->RootWidget = mFrame;
	UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	FButtonStyle Style;
	Style.SetNormal(STStyle::Rounded(STStyle::Card, 3.f));
	Style.SetHovered(STStyle::Outlined(STStyle::Card, STStyle::Orange, 1.5f, 3.f));
	Style.SetPressed(STStyle::Rounded(STStyle::Line, 3.f));
	Style.SetDisabled(STStyle::Rounded(STStyle::Inset, 3.f));
	Style.SetNormalPadding(FMargin(10.f, 6.f));
	Style.SetPressedPadding(FMargin(10.f, 6.f));
	Button->SetStyle(Style);
	Button->OnClicked.AddUniqueDynamic(this, &USTButton::HandleClicked);
	mLabel = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	mLabel->SetJustification(ETextJustify::Center);
	mLabel->SetColorAndOpacity(FSlateColor(STStyle::Text));
	mLabel->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", 11));
	mLabel->SetText(mText);
	if (UButtonSlot* LabelSlot = Cast<UButtonSlot>(Button->AddChild(mLabel)))
	{
		LabelSlot->SetHorizontalAlignment(HAlign_Center);
		LabelSlot->SetVerticalAlignment(VAlign_Center);
	}
	mFrame->AddChild(Button);
}

FReply USTButton::NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() == EKeys::RightMouseButton && OnRightClick)
	{
		ST_LOG(Verbose, TEXT("Button \"%s\" right-clicked"), *mText.ToString());
		OnRightClick();
		return FReply::Handled();
	}
	return Super::NativeOnMouseButtonDown(InGeometry, InMouseEvent);
}

void USTButton::HandleClicked()
{
	ST_LOG(Verbose, TEXT("Button \"%s\" clicked"), *mText.ToString());
	if (OnClick)
	{
		OnClick();
	}
}

//~ USTTextInput

TSharedRef<SWidget> USTTextInput::RebuildWidget()
{
	BuildTree();
	return Super::RebuildWidget();
}

void USTTextInput::BuildTree()
{
	if (!WidgetTree)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"), RF_Transient);
	}
	if (WidgetTree->RootWidget)
	{
		return;
	}
	mVanillaBox = STWidgetUtils::CreateVanillaWidget(WidgetTree, STWidgetUtils::InputBoxClass);
	mVanillaText = mVanillaBox ? Cast<UEditableText>(STWidgetUtils::GetObjectProperty(mVanillaBox, TEXT("mInputBox"))) : nullptr;
	if (mVanillaBox && mVanillaText)
	{
		WidgetTree->RootWidget = mVanillaBox;
		mVanillaText->OnTextCommitted.AddUniqueDynamic(this, &USTTextInput::HandleCommitted);
		mVanillaText->OnTextChanged.AddUniqueDynamic(this, &USTTextInput::HandleChanged);
	}
	else
	{
		ST_LOG(Warning, TEXT("Vanilla input box %s; using a plain text box"), mVanillaBox ? TEXT("has no mInputBox") : TEXT("missing"));
		mVanillaBox = nullptr;
		mFallbackBox = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass());
		mFallbackBox->OnTextCommitted.AddUniqueDynamic(this, &USTTextInput::HandleCommitted);
		mFallbackBox->OnTextChanged.AddUniqueDynamic(this, &USTTextInput::HandleChanged);
		WidgetTree->RootWidget = mFallbackBox;
	}
	SetHint(mHint);
}

FString USTTextInput::GetText() const
{
	if (mVanillaText)
	{
		return mVanillaText->GetText().ToString();
	}
	return mFallbackBox ? mFallbackBox->GetText().ToString() : FString();
}

void USTTextInput::SetTextIfIdle(const FString& Text)
{
	BuildTree();
	if (IsEditing() || GetText() == Text)
	{
		return;
	}
	if (mVanillaText)
	{
		mVanillaText->SetText(FText::FromString(Text));
		// The game's box shows its own copy of the text over the field while it isn't focused.
		STWidgetUtils::CallTextFunction(mVanillaBox, TEXT("UpdateText"), FText::FromString(Text));
	}
	else if (mFallbackBox)
	{
		mFallbackBox->SetText(FText::FromString(Text));
	}
}

void USTTextInput::SetHint(const FText& Hint)
{
	mHint = Hint;
	if (mVanillaBox)
	{
		STWidgetUtils::CallTextFunction(mVanillaBox, TEXT("SetPreviewText"), Hint);
	}
	else if (mFallbackBox)
	{
		mFallbackBox->SetHintText(Hint);
	}
}

bool USTTextInput::IsEditing() const
{
	return (mVanillaText && mVanillaText->HasKeyboardFocus()) || (mFallbackBox && mFallbackBox->HasKeyboardFocus());
}

void USTTextInput::HandleCommitted(const FText& Text, ETextCommit::Type Method)
{
	if (Method == ETextCommit::OnCleared)
	{
		return;
	}
	ST_LOG(Verbose, TEXT("Text input committed: \"%s\" (%d)"), *Text.ToString(), static_cast<int32>(Method));
	if (OnCommitted)
	{
		OnCommitted(Text.ToString());
	}
}

void USTTextInput::HandleChanged(const FText& Text)
{
	if (OnChanged)
	{
		OnChanged(Text.ToString());
	}
}

//~ USTRow

TSharedRef<SWidget> USTRow::RebuildWidget()
{
	BuildTree();
	return Super::RebuildWidget();
}

void USTRow::BuildTree()
{
	if (!WidgetTree)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"), RF_Transient);
	}
	if (WidgetTree->RootWidget)
	{
		return;
	}
	mButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	FButtonStyle Style;
	Style.SetNormal(FSlateNoResource());
	Style.SetHovered(STStyle::Rounded(FLinearColor(1.f, 1.f, 1.f, 0.08f), 3.f));
	Style.SetPressed(STStyle::Rounded(FLinearColor(1.f, 1.f, 1.f, 0.16f), 3.f));
	Style.SetDisabled(FSlateNoResource());
	Style.SetNormalPadding(FMargin(4.f, 2.f));
	Style.SetPressedPadding(FMargin(4.f, 2.f));
	mButton->SetStyle(Style);
	mButton->OnClicked.AddUniqueDynamic(this, &USTRow::HandleClicked);
	WidgetTree->RootWidget = mButton;

	UHorizontalBox* Line = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	// A button centres its content by default; rows read from the left.
	if (UButtonSlot* LineSlot = Cast<UButtonSlot>(mButton->AddChild(Line)))
	{
		LineSlot->SetHorizontalAlignment(HAlign_Fill);
		LineSlot->SetVerticalAlignment(VAlign_Center);
	}
	mIconBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	mIconBox->SetWidthOverride(24.f);
	mIconBox->SetHeightOverride(24.f);
	mIconBox->SetVisibility(ESlateVisibility::Collapsed);
	mIcon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
	mIconBox->AddChild(mIcon);
	if (UHorizontalBoxSlot* IconSlot = Line->AddChildToHorizontalBox(mIconBox))
	{
		IconSlot->SetPadding(FMargin(0.f, 0.f, 6.f, 0.f));
		IconSlot->SetVerticalAlignment(VAlign_Center);
	}
	mText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	mText->SetAutoWrapText(true);
	mText->SetJustification(ETextJustify::Left);
	FSlateFontInfo Font = mText->GetFont();
	Font.Size = 11;
	mText->SetFont(Font);
	if (UHorizontalBoxSlot* TextSlot = Line->AddChildToHorizontalBox(mText))
	{
		TextSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		TextSlot->SetVerticalAlignment(VAlign_Center);
	}
}

void USTRow::SetText(const FText& Text)
{
	BuildTree();
	mText->SetText(Text);
}

void USTRow::SetIcon(UTexture2D* Icon)
{
	BuildTree();
	if (Icon)
	{
		mIcon->SetBrushFromTexture(Icon);
	}
	mIconBox->SetVisibility(Icon ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
}

void USTRow::SetStyle(const FSlateFontInfo& Font, const FSlateColor& Color)
{
	BuildTree();
	mText->SetFont(Font);
	mText->SetColorAndOpacity(Color);
}

void USTRow::HandleClicked()
{
	ST_LOG(Verbose, TEXT("Row \"%s\" clicked"), *mText->GetText().ToString());
	if (OnClick)
	{
		OnClick();
	}
}

//~ USTSegment

TSharedRef<SWidget> USTSegment::RebuildWidget()
{
	BuildTree();
	return Super::RebuildWidget();
}

void USTSegment::BuildTree()
{
	if (!WidgetTree)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"), RF_Transient);
	}
	if (WidgetTree->RootWidget)
	{
		return;
	}
	mButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	mButton->OnClicked.AddUniqueDynamic(this, &USTSegment::HandleClicked);
	WidgetTree->RootWidget = mButton;
	mText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	mText->SetJustification(ETextJustify::Center);
	if (UButtonSlot* TextSlot = Cast<UButtonSlot>(mButton->AddChild(mText)))
	{
		TextSlot->SetHorizontalAlignment(HAlign_Center);
		TextSlot->SetVerticalAlignment(VAlign_Center);
	}
	ApplyLook();
}

void USTSegment::ApplyLook()
{
	FButtonStyle Style;
	const FLinearColor Base = bSelected ? STStyle::Orange : STStyle::Inset;
	Style.SetNormal(STStyle::Rounded(Base, 3.f));
	Style.SetHovered(STStyle::Rounded(bSelected ? STStyle::Orange : STStyle::Card, 3.f));
	Style.SetPressed(STStyle::Rounded(bSelected ? STStyle::Orange : STStyle::Line, 3.f));
	Style.SetDisabled(STStyle::Rounded(STStyle::Inset, 3.f));
	Style.SetNormalPadding(FMargin(6.f, 7.f));
	Style.SetPressedPadding(FMargin(6.f, 7.f));
	mButton->SetStyle(Style);
	mText->SetColorAndOpacity(FSlateColor(bSelected ? STStyle::Dark : STStyle::Text));
}

void USTSegment::SetText(const FText& Text)
{
	BuildTree();
	mText->SetText(Text);
}

void USTSegment::SetSelected(bool bInSelected)
{
	BuildTree();
	if (bSelected != bInSelected)
	{
		bSelected = bInSelected;
		ApplyLook();
	}
}

void USTSegment::SetFont(const FSlateFontInfo& Font)
{
	BuildTree();
	mText->SetFont(Font);
}

void USTSegment::HandleClicked()
{
	if (OnClick)
	{
		OnClick();
	}
}

//~ USTIconTile

TSharedRef<SWidget> USTIconTile::RebuildWidget()
{
	BuildTree();
	return Super::RebuildWidget();
}

void USTIconTile::BuildTree()
{
	if (!WidgetTree)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"), RF_Transient);
	}
	if (WidgetTree->RootWidget)
	{
		return;
	}
	mButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	FButtonStyle Style;
	Style.SetNormal(STStyle::Rounded(STStyle::Header, 3.f));
	Style.SetHovered(STStyle::Outlined(STStyle::Card, STStyle::Orange, 1.5f, 3.f));
	Style.SetPressed(STStyle::Rounded(STStyle::Line, 3.f));
	Style.SetDisabled(STStyle::Rounded(STStyle::Inset, 3.f));
	Style.SetNormalPadding(FMargin(5.f));
	Style.SetPressedPadding(FMargin(5.f));
	mButton->SetStyle(Style);
	mButton->OnClicked.AddUniqueDynamic(this, &USTIconTile::HandleClicked);
	USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Size->SetWidthOverride(52.f);
	Size->SetHeightOverride(52.f);
	Size->AddChild(mButton);
	WidgetTree->RootWidget = Size;
	mIcon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
	mButton->AddChild(mIcon);
}

void USTIconTile::SetItem(UTexture2D* Icon, const FText& Name)
{
	BuildTree();
	if (Icon)
	{
		mIcon->SetBrushFromTexture(Icon);
	}
	mIcon->SetVisibility(Icon ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Hidden);
	SetToolTipText(Name);
}

void USTIconTile::HandleClicked()
{
	if (OnClick)
	{
		OnClick();
	}
}

//~ USTClickCard

UVerticalBox* USTClickCard::GetContent()
{
	BuildTree();
	return mContent;
}

void USTClickCard::SetInnerPadding(const FMargin& Padding)
{
	mPadding = Padding;
	if (mButton)
	{
		FButtonStyle Style = mButton->GetStyle();
		Style.SetNormalPadding(Padding);
		Style.SetPressedPadding(Padding);
		mButton->SetStyle(Style);
	}
}

TSharedRef<SWidget> USTClickCard::RebuildWidget()
{
	BuildTree();
	return Super::RebuildWidget();
}

void USTClickCard::BuildTree()
{
	if (!WidgetTree)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"), RF_Transient);
	}
	if (WidgetTree->RootWidget)
	{
		return;
	}
	mButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	FButtonStyle Style;
	Style.SetNormal(STStyle::Rounded(STStyle::Inset));
	Style.SetHovered(STStyle::Outlined(STStyle::Inset, STStyle::Orange, 1.5f));
	Style.SetPressed(STStyle::Rounded(STStyle::Line));
	Style.SetDisabled(STStyle::Rounded(STStyle::Inset));
	Style.SetNormalPadding(mPadding);
	Style.SetPressedPadding(mPadding);
	mButton->SetStyle(Style);
	mButton->OnClicked.AddUniqueDynamic(this, &USTClickCard::HandleClicked);
	WidgetTree->RootWidget = mButton;
	mContent = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	// A button centres its content by default; cards fill it.
	if (UButtonSlot* ContentSlot = Cast<UButtonSlot>(mButton->AddChild(mContent)))
	{
		ContentSlot->SetHorizontalAlignment(HAlign_Fill);
		ContentSlot->SetVerticalAlignment(VAlign_Fill);
	}
}

void USTClickCard::HandleClicked()
{
	if (OnClick)
	{
		OnClick();
	}
}
