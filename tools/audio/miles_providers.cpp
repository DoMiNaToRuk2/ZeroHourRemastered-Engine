// 0 Hour Remastered (Phase 5 chunk 3): lists the 3D providers Miles enumerates (MilesAudioManager::buildProviderList)
// in their order, and whether each opens, so the OpenAL back end can offer the same names and indices.
// 32-bit only; run in a folder holding mss32.dll and MSS\ (copies). Nothing is played.
// Build (VS x86 prompt): cl /nologo /O2 /MD miles_providers.cpp

#include <windows.h>
#include <stdio.h>

typedef int (__stdcall *PFN_startup)(void);
typedef void (__stdcall *PFN_shutdown)(void);
typedef char *(__stdcall *PFN_redist)(const char *);
typedef int (__stdcall *PFN_quick_startup)(int, int, unsigned int, int, int);
typedef int (__stdcall *PFN_enum3D)(unsigned int *next, void **dest, char **name);
typedef int (__stdcall *PFN_open3D)(void *provider);
typedef void (__stdcall *PFN_close3D)(void *provider);
typedef int (__stdcall *PFN_enumFilters)(unsigned int *next, void **dest, char **name);

int main()
{
	HMODULE m = LoadLibraryA("mss32.dll");
	if (!m)
		return 2;
	PFN_redist redist = (PFN_redist)GetProcAddress(m, "_AIL_set_redist_directory@4");
	PFN_startup startup = (PFN_startup)GetProcAddress(m, "_AIL_startup@0");
	PFN_shutdown shutdown = (PFN_shutdown)GetProcAddress(m, "_AIL_shutdown@0");
	PFN_quick_startup qs = (PFN_quick_startup)GetProcAddress(m, "_AIL_quick_startup@20");
	PFN_enum3D enum3D = (PFN_enum3D)GetProcAddress(m, "_AIL_enumerate_3D_providers@12");
	PFN_open3D open3D = (PFN_open3D)GetProcAddress(m, "_AIL_open_3D_provider@4");
	PFN_close3D close3D = (PFN_close3D)GetProcAddress(m, "_AIL_close_3D_provider@4");
	PFN_enumFilters enumFilters = (PFN_enumFilters)GetProcAddress(m, "_AIL_enumerate_filters@12");
	if (!redist || !startup || !qs || !enum3D || !open3D || !close3D)
		return 3;
	redist("MSS\\");
	startup();
	int ok = qs(1, 0, 44100, 16, 2);
	printf("quick_startup %d\n", ok);
	unsigned int next = 0;
	void *prov = nullptr;
	char *name = nullptr;
	int index = 0;
	while (index < 64 && enum3D(&next, &prov, &name)) {
		int r = open3D(prov);
		printf("provider %d: \"%s\" open=%d\n", index, name, r);
		if (r == 0)
			close3D(prov);
		++index;
	}
	if (enumFilters) {
		next = 0;
		while (enumFilters(&next, &prov, &name))
			printf("filter: \"%s\"\n", name);
	}
	shutdown();
	return 0;
}
