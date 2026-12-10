// Automation tests for the station set-up: names, the belt network's maximum flow, sharing items out and a factory's
// rate (Docs/Testing.md).

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Components/SceneComponent.h"
#include "STFactoryMath.h"
#include "STMigration.h"
#include "STMinCostFlow.h"
#include "STStationSetup.h"
#include "STTypes.h"
#include "Tests/STTestItems.h"

namespace
{
	constexpr EAutomationTestFlags SetupTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	const FString DefaultFormat = FSTNamingConfig().Format;
}

// Names fill the format, drop empty values with their brackets, and format rates like the game's numbers.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTSetupFormatTest, "SmartTrains.Setup.Format", SetupTestFlags)
bool FSTSetupFormatTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("all values"), STSetup::FormatName(DefaultFormat, TEXT("Grass Fields"), TEXT("Caterium Ingot"), TEXT("SRC"), 1, TEXT("240")),
		FString(TEXT("Grass Fields Caterium Ingot SRC 1 (240)")));
	TestEqual(TEXT("no rate: the brackets go"), STSetup::FormatName(DefaultFormat, TEXT("Grass Fields"), TEXT("Coal"), TEXT("In"), 2, FString()),
		FString(TEXT("Grass Fields Coal In 2")));
	TestEqual(TEXT("no area, no role, no number"), STSetup::FormatName(DefaultFormat, FString(), TEXT("Modular Frame"), FString(), 0, TEXT("288")),
		FString(TEXT("Modular Frame (288)")));
	TestEqual(TEXT("a leading separator goes"), STSetup::FormatName(TEXT("{area} - {product}"), FString(), TEXT("Rotor"), FString(), 0, FString()),
		FString(TEXT("Rotor")));
	TestEqual(TEXT("{for} filled"), STSetup::FormatName(STSetup::WithFor(DefaultFormat, TEXT("Silica")), TEXT("Rocky Desert"), TEXT("Nitric Acid"), TEXT("In"), 1, TEXT("150")),
		FString(TEXT("Rocky Desert Nitric Acid Silica In 1 (150)")));
	TestEqual(TEXT("{for} empty drops out"), STSetup::FormatName(STSetup::WithFor(DefaultFormat, FString()), TEXT("Rocky Desert"), TEXT("Nitric Acid"), TEXT("In"), 1, FString()),
		FString(TEXT("Rocky Desert Nitric Acid In 1")));
	TestEqual(TEXT("small rate keeps a decimal"), STSetup::FormatRate(7.5), FString(TEXT("7.5")));
	TestEqual(TEXT("whole small rate has none"), STSetup::FormatRate(2.0), FString(TEXT("2")));
	TestEqual(TEXT("no rate"), STSetup::FormatRate(0.0), FString());
	return true;
}

// A station keeps its number when it already has it; a new one takes the smallest free number, whatever rate the
// others carry.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTSetupNumberTest, "SmartTrains.Setup.Number", SetupTestFlags)
bool FSTSetupNumberTest::RunTest(const FString& Parameters)
{
	const FString Area = TEXT("Grass Fields");
	const FString Product = TEXT("Caterium Ingot");
	const FString Role = TEXT("Out");
	TestTrue(TEXT("matches with another rate"), STSetup::MatchesName(TEXT("Grass Fields Caterium Ingot Out 1 (1,200)"), DefaultFormat, Area, Product, Role, 1));
	TestTrue(TEXT("matches without a rate"), STSetup::MatchesName(TEXT("Grass Fields Caterium Ingot Out 1"), DefaultFormat, Area, Product, Role, 1));
	TestFalse(TEXT("1 is not 10"), STSetup::MatchesName(TEXT("Grass Fields Caterium Ingot Out 10 (240)"), DefaultFormat, Area, Product, Role, 1));
	TestFalse(TEXT("other product"), STSetup::MatchesName(TEXT("Grass Fields Copper Ingot Out 1 (240)"), DefaultFormat, Area, Product, Role, 1));
	TestFalse(TEXT("words in the rate"), STSetup::MatchesName(TEXT("Grass Fields Caterium Ingot Out 1 (old)"), DefaultFormat, Area, Product, Role, 1));

	TSet<FString> Taken = {TEXT("Grass Fields Caterium Ingot Out 1 (240)"), TEXT("Grass Fields Caterium Ingot Out 3"), TEXT("Train Station 12")};
	TestEqual(TEXT("first free number"), STSetup::PickNumber(DefaultFormat, Area, Product, Role, TEXT("Train Station 7"), Taken), 2);
	TestEqual(TEXT("keeps its own number"), STSetup::PickNumber(DefaultFormat, Area, Product, Role, TEXT("Grass Fields Caterium Ingot Out 5 (100)"), Taken), 5);
	TestEqual(TEXT("its number taken by another: next free"), STSetup::PickNumber(DefaultFormat, Area, Product, Role, TEXT("Grass Fields Caterium Ingot Out 3 (90)"), Taken), 2);
	const FString ForSilica = STSetup::WithFor(DefaultFormat, TEXT("Silica"));
	TestFalse(TEXT("other {for}"), STSetup::MatchesName(TEXT("Rocky Desert Nitric Acid Silica In 1 (150)"), STSetup::WithFor(DefaultFormat, TEXT("Rubber")), TEXT("Rocky Desert"), TEXT("Nitric Acid"), TEXT("In"), 1));
	TestTrue(TEXT("same {for}"), STSetup::MatchesName(TEXT("Rocky Desert Nitric Acid Silica In 1 (150)"), ForSilica, TEXT("Rocky Desert"), TEXT("Nitric Acid"), TEXT("In"), 1));
	TestEqual(TEXT("no {n}: no number"), STSetup::PickNumber(TEXT("{area} {product}"), Area, Product, Role, FString(), Taken), 0);
	return true;
}

// Belt capacity's max flow: two platforms' belts (780 each) and a third merged onto two belts before a manifold of
// machine belts; the two belts are the narrowest cut (the Dune Desert Circuit Board case, 2026-11-11).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTBeltMaxFlowTest, "SmartTrains.Setup.BeltMaxFlow", SetupTestFlags)
bool FSTBeltMaxFlowTest::RunTest(const FString& Parameters)
{
	// 0 source, 1 sink, 2..4 platform outputs, 5 merger, 6 manifold, 7..9 machines.
	FSTMinCostFlow Flow(10);
	for (int32 Platform = 2; Platform <= 4; ++Platform)
	{
		Flow.AddEdge(0, Platform, 1e12, 0.0);
		Flow.AddEdge(Platform, 5, 780.0, 0.0);
	}
	Flow.AddEdge(5, 6, 780.0, 0.0);
	Flow.AddEdge(5, 6, 780.0, 0.0);
	for (int32 Machine = 7; Machine <= 9; ++Machine)
	{
		Flow.AddEdge(6, Machine, 780.0, 0.0);
		Flow.AddEdge(Machine, 1, 1e12, 0.0);
	}
	TestEqual(TEXT("two belts carry 1,560/min"), Flow.SolveMaxFlow(0, 1), 1560.0, 0.01);
	const TArray<bool> Side = Flow.GetSourceSide(0);
	TestTrue(TEXT("the merger is on the source side"), Side[5]);
	TestFalse(TEXT("the manifold is past the cut"), Side[6]);
	return true;
}

// Platforms of two stations feeding the same machines share their items out in proportion to car loads per minute:
// a fast item gets most of them, a slow one still gets one; a platform set up before counts and is left alone.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTShareOutByRateTest, "SmartTrains.Setup.ShareOutByRate", SetupTestFlags)
bool FSTShareOutByRateTest::RunTest(const FString& Parameters)
{
	UClass* Fast = USTTestSolid::StaticClass();
	UClass* Slow = USTTestSolidB::StaticClass();
	AActor* Machine = NewObject<AActor>(GetTransientPackage());
	auto MakePreview = [&](bool bKeptSlow)
	{
		STMigration::FPreview Preview;
		for (int32 StationIndex = 0; StationIndex < 2; ++StationIndex)
		{
			STMigration::FStationProposal& Station = Preview.Stations.AddDefaulted_GetRef();
			for (int32 Index = 0; Index < 2; ++Index)
			{
				STMigration::FPlatformProposal& Platform = Station.Platforms.AddDefaulted_GetRef();
				Platform.Index = Index;
				Platform.Role = ESTRole::Demand;
				Platform.Machines.Add(Machine);
				if (bKeptSlow && StationIndex == 1 && Index == 1)
				{
					Platform.bKept = true;
					Platform.Items = {Slow};
					continue;
				}
				Platform.Items = {Fast};
				Platform.SpreadChoices = {Fast, Slow};
				Platform.SpreadRates = {1440.f, 144.f};
			}
		}
		STMigration::ShareOutItems(Preview);
		return Preview;
	};
	auto Count = [](const STMigration::FPreview& Preview, UClass* Item)
	{
		int32 Found = 0;
		for (const STMigration::FStationProposal& Station : Preview.Stations)
		{
			for (const STMigration::FPlatformProposal& Platform : Station.Platforms)
			{
				Found += Platform.Items.Num() == 1 && Platform.Items[0].Get() == Item ? 1 : 0;
			}
		}
		return Found;
	};
	const STMigration::FPreview Shared = MakePreview(false);
	TestEqual(TEXT("the fast item gets three of the four platforms"), Count(Shared, Fast), 3);
	TestEqual(TEXT("the slow item still gets one"), Count(Shared, Slow), 1);
	TestTrue(TEXT("the first station's platforms all take the fast item"), Count(Shared, Fast) >= 2
		&& Shared.Stations[0].Platforms[0].Items[0].Get() == Fast && Shared.Stations[0].Platforms[1].Items[0].Get() == Fast);
	const STMigration::FPreview Kept = MakePreview(true);
	TestEqual(TEXT("with a platform set up for the slow item, the other three take the fast one"), Count(Kept, Fast), 3);
	TestTrue(TEXT("the set-up platform keeps its item"), Kept.Stations[1].Platforms[1].Items[0].Get() == Slow);
	return true;
}

// Lanes: four platforms reach the same machines, one through their second input and three through their first (a
// balancer per ingredient, IB Dune Desert Computer In 1). The three-platform lane takes the item used most, the
// single one the other, whatever their order; a lane with a platform set up already gives its item to the rest.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTShareOutLanesTest, "SmartTrains.Setup.ShareOutLanes", SetupTestFlags)
bool FSTShareOutLanesTest::RunTest(const FString& Parameters)
{
	UClass* Boards = USTTestSolid::StaticClass();
	UClass* Oscillators = USTTestSolidB::StaticClass();
	AActor* Machine = NewObject<AActor>(GetTransientPackage());
	auto MakePreview = [&](bool bKeptBoard)
	{
		STMigration::FPreview Preview;
		STMigration::FStationProposal& Station = Preview.Stations.AddDefaulted_GetRef();
		for (int32 Index = 0; Index < 4; ++Index)
		{
			STMigration::FPlatformProposal& Platform = Station.Platforms.AddDefaulted_GetRef();
			Platform.Index = Index;
			Platform.Role = ESTRole::Demand;
			Platform.Machines.Add(Machine);
			Platform.MachineInputs = {Index == 0 ? TEXT("Assembler|Input1") : TEXT("Assembler|Input0")};
			Platform.BeltRate = 1560.0;
			if (bKeptBoard && Index == 2)
			{
				Platform.bKept = true;
				Platform.Items = {Boards};
				continue;
			}
			// What the share-out by car loads alone would give: alternating.
			Platform.Items = {Index % 2 == 0 ? Boards : Oscillators};
			Platform.SpreadChoices = {Boards, Oscillators};
			Platform.SpreadRates = {810.f, 270.f};
		}
		STMigration::ShareOutItems(Preview);
		return Preview;
	};
	for (const bool bKept : {false, true})
	{
		const STMigration::FPreview Preview = MakePreview(bKept);
		const TArray<STMigration::FPlatformProposal>& Platforms = Preview.Stations[0].Platforms;
		TestTrue(FString::Printf(TEXT("the single-platform lane takes the less used item (kept: %d)"), bKept), Platforms[0].Items[0].Get() == Oscillators);
		for (int32 Index = 1; Index < 4; ++Index)
		{
			TestTrue(FString::Printf(TEXT("platform %d in the three-platform lane takes the most used item (kept: %d)"), Index + 1, bKept), Platforms[Index].Items[0].Get() == Boards);
		}
	}
	return true;
}

// Two stations feed one group of blenders through different inputs (IB Rocky Desert Plutonium Fuel Rod In 1 and 2):
// the one set up already brings the second fluid, so all three platforms of the other take the first, as if the two
// were one station.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTShareOutTwoStationsTest, "SmartTrains.Setup.ShareOutTwoStations", SetupTestFlags)
bool FSTShareOutTwoStationsTest::RunTest(const FString& Parameters)
{
	UClass* Sulfuric = USTTestSolid::StaticClass();
	UClass* Nitric = USTTestSolidB::StaticClass();
	AActor* Blenders = NewObject<AActor>(GetTransientPackage());
	for (const bool bLanes : {true, false})
	{
		STMigration::FPreview Preview;
		STMigration::FStationProposal& Free = Preview.Stations.AddDefaulted_GetRef();
		for (int32 Index = 0; Index < 3; ++Index)
		{
			STMigration::FPlatformProposal& Platform = Free.Platforms.AddDefaulted_GetRef();
			Platform.Index = Index;
			Platform.Role = ESTRole::Demand;
			Platform.Machines.Add(Blenders);
			if (bLanes)
			{
				Platform.MachineInputs = {TEXT("Blender|Input0")};
			}
			Platform.Items = {Nitric};
			Platform.SpreadChoices = {Sulfuric, Nitric};
			Platform.SpreadRates = {450.f, 270.f};
		}
		STMigration::FStationProposal& Set = Preview.Stations.AddDefaulted_GetRef();
		for (int32 Index = 0; Index < 2; ++Index)
		{
			STMigration::FPlatformProposal& Platform = Set.Platforms.AddDefaulted_GetRef();
			Platform.Index = Index + 2;
			Platform.Role = ESTRole::Demand;
			Platform.bKept = true;
			Platform.Machines.Add(Blenders);
			if (bLanes)
			{
				Platform.MachineInputs = {TEXT("Blender|Input1")};
			}
			Platform.Items = {Nitric};
		}
		STMigration::ShareOutItems(Preview);
		for (int32 Index = 0; Index < 3; ++Index)
		{
			TestTrue(FString::Printf(TEXT("platform %d takes the fluid the other station doesn't bring (lanes: %d)"), Index + 1, bLanes),
				Preview.Stations[0].Platforms[Index].Items[0].Get() == Sulfuric);
		}
		TestTrue(FString::Printf(TEXT("the set-up station keeps its fluid (lanes: %d)"), bLanes), Preview.Stations[1].Platforms[0].Items[0].Get() == Nitric);
	}
	return true;
}

namespace
{
	// A group of Count machines of one recipe at Runs per minute each; the first product is the main one.
	STFactoryMath::FMachineGroup MakeGroup(int32 Count, double Runs, const TArray<TPair<UClass*, double>>& Products, const TArray<TPair<UClass*, double>>& Ingredients)
	{
		STFactoryMath::FMachineGroup Group;
		Group.Count = Count;
		Group.Capacity = Count * Runs;
		for (const TPair<UClass*, double>& Each : Products)
		{
			Group.Products.Add(Each.Key, Each.Value);
			Group.Main = Group.Main ? Group.Main : Each.Key;
		}
		for (const TPair<UClass*, double>& Each : Ingredients)
		{
			Group.Ingredients.Add(Each.Key, Each.Value);
		}
		return Group;
	}
}

// The IB plutonium factory (2026-12-10): 24 blenders at 75 % make non-fissile uranium and water, 24 particle
// accelerators make cells from it and aluminum casings, 24 assemblers make fuel rods from the cells and pressure cubes.
// The fuel rod is the product whatever the machines' order, not the water (as many machines make it, and nothing uses
// it either), and every item trains bring gets its use. Any classes stand in for items: the math only tells them apart.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTFactoryProductTest, "SmartTrains.Setup.FactoryProduct", SetupTestFlags)
bool FSTFactoryProductTest::RunTest(const FString& Parameters)
{
	UClass* Uranium = UObject::StaticClass();
	UClass* Waste = UClass::StaticClass();
	UClass* Nitric = UPackage::StaticClass();
	UClass* Sulfuric = UStruct::StaticClass();
	UClass* NonFissile = UEnum::StaticClass();
	UClass* Water = UFunction::StaticClass();
	UClass* Casing = AActor::StaticClass();
	UClass* Cell = UActorComponent::StaticClass();
	UClass* Cube = USceneComponent::StaticClass();
	UClass* Rod = UScriptStruct::StaticClass();
	const STFactoryMath::FMachineGroup Blenders = MakeGroup(24, 3.75, {{NonFissile, 20.0}, {Water, 8.0}}, {{Uranium, 5.0}, {Waste, 5.0}, {Nitric, 3.0}, {Sulfuric, 5.0}});
	const STFactoryMath::FMachineGroup Accelerators = MakeGroup(24, 0.5, {{Cell, 20.0}}, {{NonFissile, 150.0}, {Casing, 20.0}});
	const STFactoryMath::FMachineGroup Assemblers = MakeGroup(24, 0.5, {{Rod, 1.0}}, {{Cell, 20.0}, {Cube, 1.0}});
	const TMap<UClass*, double> Caps = {{Nitric, 1200.0}, {Sulfuric, 1800.0}, {Casing, 2400.0}, {Cube, 1200.0}};
	for (const TArray<STFactoryMath::FMachineGroup>& Groups : {TArray<STFactoryMath::FMachineGroup>{Blenders, Accelerators, Assemblers},
		TArray<STFactoryMath::FMachineGroup>{Assemblers, Accelerators, Blenders}})
	{
		for (const TSet<UClass*>& ToPlatforms : {TSet<UClass*>(), TSet<UClass*>{Water}})
		{
			TArray<UClass*> Ends;
			const TArray<UClass*> Order = STFactoryMath::RankProducts(Groups, ToPlatforms, Ends);
			TestTrue(FString::Printf(TEXT("the fuel rod is the product (water to a platform: %d)"), ToPlatforms.Num()), Order.Num() > 0 && Order[0] == Rod);
			TestEqual(TEXT("the water from blending is no end product to make"), Ends, TArray<UClass*>{Rod});
		}
		const STFactoryMath::FRates Rates = STFactoryMath::Solve(Groups, Caps, {}, {Rod});
		TestEqual(TEXT("12 fuel rods/min"), Rates.Made[0], 12.0, 0.01);
		TestEqual(TEXT("pressure cubes"), Rates.Imported.FindRef(Cube), 12.0, 0.01);
		TestEqual(TEXT("aluminum casings"), Rates.Imported.FindRef(Casing), 240.0, 0.01);
		TestEqual(TEXT("nitric acid"), Rates.Imported.FindRef(Nitric), 270.0, 0.01);
		TestEqual(TEXT("sulfuric acid"), Rates.Imported.FindRef(Sulfuric), 450.0, 0.01);
		TestTrue(TEXT("uranium and its waste arrive by belt"), Rates.External.Contains(Uranium) && Rates.External.Contains(Waste));
	}
	return true;
}

// A factory with two end products: smelters and constructors make plates, foundries steel from the same ore and coal.
// Both count, so the coal the steel needs has a use although the plates are the product; when the ore runs short,
// the plates take theirs first and the steel gets the rest.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTFactoryTwoProductsTest, "SmartTrains.Setup.FactoryTwoProducts", SetupTestFlags)
bool FSTFactoryTwoProductsTest::RunTest(const FString& Parameters)
{
	UClass* Ore = UObject::StaticClass();
	UClass* Coal = UClass::StaticClass();
	UClass* Ingot = UPackage::StaticClass();
	UClass* Plate = UStruct::StaticClass();
	UClass* Steel = UEnum::StaticClass();
	const TArray<STFactoryMath::FMachineGroup> Groups = {MakeGroup(10, 30.0, {{Ingot, 1.0}}, {{Ore, 1.0}}), MakeGroup(10, 10.0, {{Plate, 2.0}}, {{Ingot, 3.0}}),
		MakeGroup(3, 5.0, {{Steel, 3.0}}, {{Ore, 3.0}, {Coal, 3.0}})};
	TArray<UClass*> Ends;
	const TArray<UClass*> Order = STFactoryMath::RankProducts(Groups, {}, Ends);
	TestTrue(TEXT("the plates, made by the most machines, are the product"), Order.Num() > 0 && Order[0] == Plate);
	TestEqual(TEXT("plates and steel are the end products"), Ends, TArray<UClass*>{Plate, Steel});

	const STFactoryMath::FRates Plenty = STFactoryMath::Solve(Groups, {{Ore, 1000.0}, {Coal, 1000.0}}, {}, Ends);
	TestEqual(TEXT("200 plates/min"), Plenty.Made[0], 200.0, 0.01);
	TestEqual(TEXT("45 steel/min"), Plenty.Made[1], 45.0, 0.01);
	TestEqual(TEXT("ore for both"), Plenty.Imported.FindRef(Ore), 345.0, 0.01);
	TestEqual(TEXT("coal for the steel"), Plenty.Imported.FindRef(Coal), 45.0, 0.01);

	const STFactoryMath::FRates Short = STFactoryMath::Solve(Groups, {{Ore, 320.0}, {Coal, 1000.0}}, {{Ore, TEXT("1 belt")}}, Ends);
	TestEqual(TEXT("the plates still make 200/min"), Short.Made[0], 200.0, 0.01);
	TestEqual(TEXT("the steel gets the 20 ore left"), Short.Made[1], 20.0, 0.01);
	TestEqual(TEXT("all the ore is used"), Short.Imported.FindRef(Ore), 320.0, 0.01);
	TestTrue(TEXT("the ore's belt limits the steel"), Short.Limits[1].Contains(TEXT("1 belt")));
	return true;
}

#endif
