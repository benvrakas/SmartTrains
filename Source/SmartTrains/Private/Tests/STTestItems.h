#pragma once

#include "CoreMinimal.h"
#include "Resources/FGItemDescriptor.h"
#include "STTestItems.generated.h"

// Items for SmartTrains' automation tests (Private/Tests): abstract, so nothing in the game lists or makes them.

// A solid with stacks of 100.
UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolid : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolid()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 100;
	}
};

// A second solid, with stacks of 500.
UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolidB : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolidB()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 500;
	}
};

// More solids for a seven-item sushi group, with stacks of 50, 200, 1000, 100 and 100.
UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolidC : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolidC()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 50;
	}
};

UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolidD : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolidD()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 200;
	}
};

UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolidE : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolidE()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 1000;
	}
};

UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolidF : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolidF()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 100;
	}
};

UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestSolidG : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestSolidG()
	{
		mForm = EResourceForm::RF_SOLID;
		mCachedStackSize = 100;
	}
};

// A fluid whose stack stands in for a whole fluid platform or car (2,400 m3), since the editor's inventories don't
// report slot sizes.
UCLASS(Abstract, NotBlueprintable, HideDropdown)
class USTTestFluid : public UFGItemDescriptor
{
	GENERATED_BODY()

public:
	USTTestFluid()
	{
		mForm = EResourceForm::RF_LIQUID;
		mCachedStackSize = 2400000;
	}
};
