#pragma once

#include "CoreMinimal.h"

// Game-thread cost of SmartTrains' timers and hooks (Docs/Architecture.md, "Server cost"): each slot sums its calls'
// time; once a minute one PERF line gives, per slot, the calls, the milliseconds per second and the slowest call.
namespace STPerf
{
	enum class ESlot : uint8
	{
		MonitorTrains,
		DockLocks,
		NewTrains,
		Travel,
		Services,
		// Parts of Services.
		RateScan,
		ServiceModel,
		AssignTrains,
		UpdateUse,
		TrainJobs,
		FirstScan,
		KeepUnlocked,
		StationSetup,
		SignalHook,
		TransferHook,
		DockHook,
		Count
	};

	void Add(ESlot Slot, uint64 Cycles);

	// Logs and resets the sums when a minute has passed since the last PERF line.
	void LogIfDue();

	struct FScope
	{
		explicit FScope(ESlot InSlot) : Slot(InSlot), Start(FPlatformTime::Cycles64()) {}
		~FScope() { Add(Slot, FPlatformTime::Cycles64() - Start); }
		ESlot Slot;
		uint64 Start;
	};
}

// Times the rest of the enclosing block into slot Name of STPerf::ESlot.
#define ST_PERF_SCOPE(Name) const STPerf::FScope PREPROCESSOR_JOIN(STPerfScope, __LINE__)(STPerf::ESlot::Name)
