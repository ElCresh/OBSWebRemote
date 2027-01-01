// system-metrics-win.cpp
// CPU% e GPU% via PDH (contatori inglesi -> indipendenti dalla lingua di
// Windows); RAM via GlobalMemoryStatusEx. I contatori "%" PDH richiedono due
// campioni: una sola query con ~100ms tra i due CollectQueryData.

#include "system-metrics.hpp"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#pragma comment(lib, "pdh.lib")

#include <vector>

SystemMetrics get_system_metrics()
{
	SystemMetrics m;

	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	if (GlobalMemoryStatusEx(&ms)) {
		m.ram_percent  = (int)ms.dwMemoryLoad;
		m.ram_total_mb = (long long)(ms.ullTotalPhys / (1024ull * 1024ull));
		m.ram_used_mb  = (long long)((ms.ullTotalPhys - ms.ullAvailPhys) /
					     (1024ull * 1024ull));
	}

	PDH_HQUERY query = nullptr;
	if (PdhOpenQuery(nullptr, 0, &query) != ERROR_SUCCESS)
		return m;

	PDH_HCOUNTER cpu = nullptr, gpu = nullptr;
	bool have_cpu = PdhAddEnglishCounterW(
		query, L"\\Processor(_Total)\\% Processor Time", 0, &cpu) ==
		ERROR_SUCCESS;
	bool have_gpu = PdhAddEnglishCounterW(
		query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0,
		&gpu) == ERROR_SUCCESS;

	PdhCollectQueryData(query);
	Sleep(100);
	PdhCollectQueryData(query);

	if (have_cpu) {
		PDH_FMT_COUNTERVALUE v{};
		if (PdhGetFormattedCounterValue(cpu, PDH_FMT_DOUBLE, nullptr,
						&v) == ERROR_SUCCESS) {
			m.cpu_percent = v.doubleValue;
			if (m.cpu_percent < 0.0) m.cpu_percent = 0.0;
			if (m.cpu_percent > 100.0) m.cpu_percent = 100.0;
		}
	}

	if (have_gpu) {
		DWORD size = 0, count = 0;
		PDH_STATUS st = PdhGetFormattedCounterArrayW(
			gpu, PDH_FMT_DOUBLE, &size, &count, nullptr);
		if (st == PDH_MORE_DATA && size > 0) {
			std::vector<BYTE> buf(size);
			auto *items =
				reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(
					buf.data());
			if (PdhGetFormattedCounterArrayW(gpu, PDH_FMT_DOUBLE,
							 &size, &count,
							 items) == ERROR_SUCCESS) {
				m.gpu_available = true;
				double total = 0.0;
				for (DWORD i = 0; i < count; ++i)
					if (items[i].FmtValue.CStatus ==
					    PDH_CSTATUS_VALID_DATA)
						total += items[i].FmtValue.doubleValue;
				if (total < 0.0) total = 0.0;
				if (total > 100.0) total = 100.0;
				m.gpu_percent = total;
			}
		}
	}

	PdhCloseQuery(query);
	return m;
}
