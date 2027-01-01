// system-metrics-stub.cpp
// Piattaforme senza metriche (macOS): /system risponde con valori a zero.

#include "system-metrics.hpp"

SystemMetrics get_system_metrics()
{
	return SystemMetrics{};
}
