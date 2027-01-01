// system-metrics.hpp
// Metriche dell'INTERO PC (non quelle interne di OBS) per l'endpoint /system.
// Implementazioni: Windows (PDH/Win32) e Linux (/proc, sysfs, NVML).

#pragma once

struct SystemMetrics {
	double    cpu_percent   = 0.0;
	double    gpu_percent   = 0.0;
	int       ram_percent   = 0;
	long long ram_used_mb   = 0;
	long long ram_total_mb  = 0;
	bool      gpu_available = false;
};

// Blocca circa 100 ms (due campioni per le percentuali). Non usa l'API di OBS:
// chiamabile da qualunque thread.
SystemMetrics get_system_metrics();
