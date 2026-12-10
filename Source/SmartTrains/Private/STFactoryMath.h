#pragma once

#include "CoreMinimal.h"

// The arithmetic of a factory's rate (Docs/Architecture.md, "Station set-up"), apart from the game so the tests can
// reach it: which item a factory is for, and how much of it and of its other end products its machines make at most
// with what trains bring.
namespace STFactoryMath
{
	// Machines of one recipe (or extractors of one resource) in a factory.
	struct FMachineGroup
	{
		FString Name;
		int32 Count = 0;
		// Runs per minute when all of them run.
		double Capacity = 0.0;
		TMap<UClass*, double> Products;
		TMap<UClass*, double> Ingredients;
		// The recipe's first product (what it is for; the rest are byproducts), or what extractors extract.
		UClass* Main = nullptr;
	};

	// What Groups make, best first: what none of them uses (end products) before the rest, a recipe's main product
	// before a byproduct (the water from blending), what goes on to a train platform (ToPlatforms), then what the most
	// machines make; ties by name. OutEnds: the end products that are a main product, in that order.
	TArray<UClass*> RankProducts(const TArray<FMachineGroup>& Groups, const TSet<UClass*>& ToPlatforms, TArray<UClass*>& OutEnds);

	struct FRates
	{
		// Per target: how much per minute at most, and what limits it ("24 machines making Plutonium Fuel Rod").
		TArray<double> Made;
		TArray<FString> Limits;
		// What trains bring at those rates, per item.
		TMap<UClass*, double> Imported;
		// Ingredients that neither a group makes nor trains bring (they arrive by belt from outside the factory).
		TSet<UClass*> External;
	};

	// The most of each of Targets per minute, in order, each on top of what the ones before it took: a search over its
	// rate. Each step shares the need for an item out over the groups making it, in proportion to the capacity they have
	// left; what they make besides goes to later needs (canisters, water); what trains bring is used first, up to Caps
	// (per minute; CapText says through what, for the limit). A step fails when the machines making an item, or what
	// trains bring of it, can't keep up.
	FRates Solve(const TArray<FMachineGroup>& Groups, const TMap<UClass*, double>& Caps, const TMap<UClass*, FString>& CapText, const TArray<UClass*>& Targets);
}
