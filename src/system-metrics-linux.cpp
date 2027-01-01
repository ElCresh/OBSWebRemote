// system-metrics-linux.cpp
// CPU da /proc/stat (due campioni a ~100ms), RAM da /proc/meminfo, GPU da sysfs
// (amdgpu) o NVML (NVIDIA, caricata a runtime: nessuna dipendenza di build). Le
// GPU Intel non espongono l'utilizzo senza privilegi: gpu_available resta false.
// Tutto leggibile anche dentro il sandbox Flatpak.

#include "system-metrics.hpp"

#include <dirent.h>
#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <thread>

namespace {

struct CpuSample {
	unsigned long long idle  = 0;
	unsigned long long total = 0;
	bool               ok    = false;
};

CpuSample read_cpu()
{
	CpuSample     s;
	std::ifstream f("/proc/stat");
	std::string   label;
	// user nice system idle iowait irq softirq steal. guest e guest_nice sono
	// gia' inclusi in user e nice: non vanno risommati.
	unsigned long long v[8] = {};
	if (!(f >> label) || label != "cpu")
		return s;
	for (auto &x : v)
		if (!(f >> x))
			return s;
	s.idle = v[3] + v[4];
	for (auto x : v)
		s.total += x;
	s.ok = true;
	return s;
}

void read_memory(SystemMetrics &m)
{
	std::ifstream f("/proc/meminfo");
	std::string   key;
	long long     kb = 0, total = -1, avail = -1;
	while ((total < 0 || avail < 0) && (f >> key >> kb)) {
		if (key == "MemTotal:")
			total = kb;
		else if (key == "MemAvailable:")
			avail = kb;
		f.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
	}
	if (total <= 0 || avail < 0)
		return;
	const long long used = std::max(0LL, total - avail);
	m.ram_total_mb       = total / 1024;
	m.ram_used_mb        = used / 1024;
	m.ram_percent        = (int)(used * 100 / total);
}

// amdgpu: percentuale gia' pronta. Con piu' GPU vale la piu' carica.
bool read_gpu_sysfs(double &percent)
{
	DIR *dir = opendir("/sys/class/drm");
	if (!dir)
		return false;
	bool found = false;
	while (const dirent *e = readdir(dir)) {
		// Solo "cardN": i connettori ("card0-DP-1") puntano alla stessa GPU.
		if (strncmp(e->d_name, "card", 4) != 0 || strchr(e->d_name, '-'))
			continue;
		std::ifstream f(std::string("/sys/class/drm/") + e->d_name + "/device/gpu_busy_percent");
		int           v = 0;
		if (f >> v) {
			percent = std::max(percent, (double)v);
			found   = true;
		}
	}
	closedir(dir);
	return found;
}

// Sottoinsieme dell'ABI stabile di NVML (nvml.h); 0 = NVML_SUCCESS.
class Nvml {
public:
	Nvml()
	{
		void *lib = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
		if (!lib)
			return;
		auto init = reinterpret_cast<int (*)()>(dlsym(lib, "nvmlInit_v2"));
		count_  = reinterpret_cast<CountFn>(dlsym(lib, "nvmlDeviceGetCount_v2"));
		handle_ = reinterpret_cast<HandleFn>(dlsym(lib, "nvmlDeviceGetHandleByIndex_v2"));
		util_   = reinterpret_cast<UtilFn>(dlsym(lib, "nvmlDeviceGetUtilizationRates"));
		ready_  = init && count_ && handle_ && util_ && init() == 0;
	}

	bool read(double &percent) const
	{
		unsigned n = 0;
		if (!ready_ || count_(&n) != 0)
			return false;
		bool found = false;
		for (unsigned i = 0; i < n; ++i) {
			void       *dev = nullptr;
			Utilization u{};
			if (handle_(i, &dev) == 0 && util_(dev, &u) == 0) {
				percent = std::max(percent, (double)u.gpu);
				found   = true;
			}
		}
		return found;
	}

private:
	struct Utilization {
		unsigned gpu;
		unsigned memory;
	};
	using CountFn  = int (*)(unsigned *);
	using HandleFn = int (*)(unsigned, void **);
	using UtilFn   = int (*)(void *, Utilization *);

	CountFn  count_  = nullptr;
	HandleFn handle_ = nullptr;
	UtilFn   util_   = nullptr;
	bool     ready_  = false;
};

} // namespace

SystemMetrics get_system_metrics()
{
	SystemMetrics m;
	read_memory(m);

	const CpuSample a = read_cpu();
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	const CpuSample b = read_cpu();
	if (a.ok && b.ok && b.total > a.total) {
		const double total = (double)(b.total - a.total);
		// iowait puo' anche decrescere: il clamp copre quel caso.
		const double idle = (double)b.idle - (double)a.idle;
		m.cpu_percent     = std::clamp(100.0 * (1.0 - idle / total), 0.0, 100.0);
	}

	// Inizializzata una sola volta, alla prima richiesta (thread-safe).
	static const Nvml nvml;
	double            gpu    = 0.0;
	const bool        sysfs  = read_gpu_sysfs(gpu);
	const bool        nvidia = nvml.read(gpu);
	m.gpu_available          = sysfs || nvidia;
	m.gpu_percent            = std::clamp(gpu, 0.0, 100.0);
	return m;
}
