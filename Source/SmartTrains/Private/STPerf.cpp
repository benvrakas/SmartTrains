#include "STPerf.h"
#include <atomic>
#include "SmartTrains.h"

namespace
{
	struct FSlot
	{
		std::atomic<uint64> Calls{0};
		std::atomic<uint64> Cycles{0};
		std::atomic<uint64> Worst{0};
	};

	FSlot GSlots[static_cast<int32>(STPerf::ESlot::Count)];
	// When the sums started (FPlatformTime seconds; 0: not yet).
	double GSince = 0.0;
	constexpr double LogSeconds = 60.0;

	const TCHAR* SlotName(int32 Slot)
	{
		static const TCHAR* Names[] = {TEXT("MonitorTrains"), TEXT("DockLocks"), TEXT("NewTrains"), TEXT("Travel"), TEXT("Services"), TEXT("RateScan"), TEXT("ServiceModel"), TEXT("AssignTrains"), TEXT("UpdateUse"), TEXT("TrainJobs"), TEXT("FirstScan"),
			TEXT("KeepUnlocked"), TEXT("StationSetup"), TEXT("SignalHook"), TEXT("TransferHook"), TEXT("DockHook")};
		static_assert(UE_ARRAY_COUNT(Names) == static_cast<int32>(STPerf::ESlot::Count), "a name per slot");
		return Names[Slot];
	}
}

void STPerf::Add(ESlot Slot, uint64 Cycles)
{
	FSlot& Each = GSlots[static_cast<int32>(Slot)];
	Each.Calls.fetch_add(1, std::memory_order_relaxed);
	Each.Cycles.fetch_add(Cycles, std::memory_order_relaxed);
	uint64 Worst = Each.Worst.load(std::memory_order_relaxed);
	while (Cycles > Worst && !Each.Worst.compare_exchange_weak(Worst, Cycles, std::memory_order_relaxed))
	{
	}
}

void STPerf::LogIfDue()
{
	const double Time = FPlatformTime::Seconds();
	if (GSince <= 0.0)
	{
		GSince = Time;
		return;
	}
	const double Seconds = Time - GSince;
	if (Seconds < LogSeconds)
	{
		return;
	}
	GSince = Time;
	TArray<FString> Parts;
	double Total = 0.0;
	for (int32 Slot = 0; Slot < static_cast<int32>(ESlot::Count); ++Slot)
	{
		const uint64 Calls = GSlots[Slot].Calls.exchange(0, std::memory_order_relaxed);
		const double Ms = FPlatformTime::ToMilliseconds64(GSlots[Slot].Cycles.exchange(0, std::memory_order_relaxed));
		const double Worst = FPlatformTime::ToMilliseconds64(GSlots[Slot].Worst.exchange(0, std::memory_order_relaxed));
		if (Calls == 0)
		{
			continue;
		}
		Total += Ms;
		Parts.Add(FString::Printf(TEXT("%s %.2f ms/s (%llu calls, worst %.1f ms)"), SlotName(Slot), Ms / Seconds, Calls, Worst));
	}
	ST_LOG(Log, TEXT("PERF game thread over %.0f s: %.2f ms/s in all; %s"), Seconds, Total / Seconds, *FString::Join(Parts, TEXT("; ")));
}
