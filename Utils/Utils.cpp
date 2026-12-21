/**
* Copyright (C) 2026 Elisha Riedlinger
*
* This software is  provided 'as-is', without any express  or implied  warranty. In no event will the
* authors be held liable for any damages arising from the use of this software.
* Permission  is granted  to anyone  to use  this software  for  any  purpose,  including  commercial
* applications, and to alter it and redistribute it freely, subject to the following restrictions:
*
*   1. The origin of this software must not be misrepresented; you must not claim that you  wrote the
*      original  software. If you use this  software  in a product, an  acknowledgment in the product
*      documentation would be appreciated but is not required.
*   2. Altered source versions must  be plainly  marked as such, and  must not be  misrepresented  as
*      being the original software.
*   3. This notice may not be removed or altered from any source distribution.
*
* DDrawResolutionHack taken from source code found in LegacyD3DResolutionHack
* https://github.com/UCyborg/LegacyD3DResolutionHack
*/

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <psapi.h>
#include <cctype>
#include <iomanip>
#include <tlhelp32.h>
#include <shlwapi.h>
#include <comdef.h>
#include <comutil.h>
#include <Wbemidl.h>
#include "Utils.h"
#include "Settings\Settings.h"
#include "Dllmain\Dllmain.h"
#include "Wrappers\wrapper.h"
#include "ddraw\ddrawExternal.h"
#include "d3d8\d3d8External.h"
#include "d3d9\d3d9External.h"
#include "External\Hooking\Hook.h"
#include "External\Hooking\Disasm.h"
#include "Libraries\ScopeGuard.h"
#ifdef DDRAWCOMPAT
#include "DDrawCompat\DDrawCompatExternal.h"
#endif // DDRAWCOMPAT
#include "Logging\Logging.h"

#include <initguid.h>

// Define the GUIDs
DEFINE_GUID(IID_IWbemLocator,
	0xDC12A687, 0x737F, 0x11CF, 0x88, 0x4D, 0x00, 0xAA, 0x00, 0x4B, 0x2E, 0x24);

DEFINE_GUID(CLSID_WbemLocator,
	0x4590F811, 0x1D3A, 0x11D0, 0x89, 0x1F, 0x00, 0xAA, 0x00, 0x4B, 0x2E, 0x24);

#define PAGE_READABLE_FLAGS (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)

#ifdef _DPI_AWARENESS_CONTEXTS_
typedef enum PROCESS_DPI_AWARENESS {
	PROCESS_DPI_UNAWARE = 0,
	PROCESS_SYSTEM_DPI_AWARE = 1,
	PROCESS_PER_MONITOR_DPI_AWARE = 2
} PROCESS_DPI_AWARENESS;
typedef HRESULT(WINAPI *SetProcessDpiAwarenessProc)(PROCESS_DPI_AWARENESS value);
typedef BOOL(WINAPI *SetProcessDPIAwareProc)();
typedef BOOL(WINAPI *SetProcessDpiAwarenessContextProc)(DPI_AWARENESS_CONTEXT value);
#endif // _DPI_AWARENESS_CONTEXTS_
typedef void(WINAPI* PFN_InitializeASI)(void);
typedef DWORD(WINAPI* GetThreadIdProc)(HANDLE Thread);
typedef FARPROC(WINAPI *GetProcAddressProc)(HMODULE, LPSTR);
typedef DWORD(WINAPI *GetModuleFileNameAProc)(HMODULE, LPSTR, DWORD);
typedef DWORD(WINAPI *GetModuleFileNameWProc)(HMODULE, LPWSTR, DWORD);
typedef BOOL(WINAPI* GetDiskFreeSpaceAProc)(LPCSTR lpRootPathName, LPDWORD lpSectorsPerCluster, LPDWORD lpBytesPerSector, LPDWORD lpNumberOfFreeClusters, LPDWORD lpTotalNumberOfClusters);
typedef BOOL(WINAPI* GetDiskFreeSpaceExAProc)(LPCSTR lpDirectoryName, PULARGE_INTEGER lpFreeBytesAvailableToCaller, PULARGE_INTEGER lpTotalNumberOfBytes, PULARGE_INTEGER lpTotalNumberOfFreeBytes);
typedef BOOL(WINAPI *CreateProcessAFunc)(LPCSTR lpApplicationName, LPSTR lpCommandLine, LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags,
	LPVOID lpEnvironment, LPCSTR lpCurrentDirectory, LPSTARTUPINFOA lpStartupInfo, LPPROCESS_INFORMATION lpProcessInformation);
typedef HANDLE(WINAPI* CreateThreadProc)(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress, LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId);
typedef HANDLE(WINAPI* CreateFileAProc)(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
typedef LPVOID(WINAPI* VirtualAllocProc)(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect);
typedef LPVOID(WINAPI* HeapAllocProc)(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes);
typedef BOOL(WINAPI* HeapFreeProc)(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem);
typedef BOOLEAN(NTAPI* RtlFreeHeapProc)(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress);
typedef BOOL(WINAPI* HeapWalkProc)(HANDLE hHeap, LPPROCESS_HEAP_ENTRY lpEntry);
typedef NTSTATUS(NTAPI* RtlWalkHeapProc)(PVOID HeapHandle, PDX_RTL_HEAP_WALK_ENTRY Entry);
typedef LPVOID(WINAPI* HeapReAllocProc)(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes);
typedef SIZE_T(WINAPI* HeapSizeProc)(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem);
typedef BOOL(WINAPI* HeapValidateProc)(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem);
typedef BOOLEAN(NTAPI* RtlValidateHeapProc)(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress);
typedef BOOLEAN(NTAPI* RtlGetUserInfoHeapProc)(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress, PVOID* UserValue, PULONG UserFlags);
typedef BOOLEAN(NTAPI* RtlSetUserValueHeapProc)(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress, PVOID UserValue);
typedef BOOLEAN(NTAPI* RtlSetUserFlagsHeapProc)(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress, ULONG UserFlagsReset, ULONG UserFlagsSet);
typedef BOOL(WINAPI *CreateProcessWProc)(LPCWSTR lpApplicationName, LPWSTR lpCommandLine, LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags,
	LPVOID lpEnvironment, LPCWSTR lpCurrentDirectory, LPSTARTUPINFOW lpStartupInfo, LPPROCESS_INFORMATION lpProcessInformation);
typedef BOOL(WINAPI* QueryPerformanceFrequencyProc)(LARGE_INTEGER* lpFrequency);
typedef BOOL(WINAPI* QueryPerformanceCounterProc)(LARGE_INTEGER* lpPerformanceCount);
typedef DWORD(WINAPI* GetTickCountProc)();
typedef LONGLONG(WINAPI* GetTickCount64Proc)();
typedef DWORD(WINAPI* timeGetTimeProc)();
typedef MMRESULT(WINAPI* timeGetSystemTimeProc)(LPMMTIME pmmt, UINT cbmmt);
#ifndef CFG_CALL_TARGET_VALID
#define CFG_CALL_TARGET_VALID                               (0x00000001)
typedef struct _CFG_CALL_TARGET_INFO {
	ULONG_PTR Offset;
	ULONG_PTR Flags;
} CFG_CALL_TARGET_INFO, * PCFG_CALL_TARGET_INFO;
#endif
typedef BOOL(WINAPI* PFN_SetProcessValidCallTargets)(HANDLE Process, PVOID VirtualAddress, SIZE_T RegionSize, ULONG NumberOfOffsets, PCFG_CALL_TARGET_INFO OffsetInformation);

#define DX_RTL_HEAP_BUSY 0x0001
#define DX_RTL_HEAP_SEGMENT 0x0002

namespace Utils
{
	const HeapSizeProc OriginalHeapSize = (HeapSizeProc)HeapSize;
	HeapSizeProc RealHeapSize = nullptr;

	RtlValidateHeapProc RealRtlValidateHeap = nullptr;
	HeapValidateProc RealHeapValidate = nullptr;

	DWORD g_SafeMemcpyTlsIndex = TLS_OUT_OF_INDEXES;

	constexpr SIZE_T HeapAlignment = 16;	// To handle HEAP_CREATE_ALIGN_16

	struct HeapMemMetadata {
		LPVOID FakePointer = nullptr;
		LPVOID RealPointer = nullptr;
		SIZE_T FakeBytes = 0;
		SIZE_T RealBytes = 0;
		uint32_t Hash = 0;
	};

	constexpr SIZE_T MetadataOffset = (sizeof(HeapMemMetadata) + HeapAlignment - 1) & ~(HeapAlignment - 1);

	static inline uint32_t ComputeHash(const HeapMemMetadata& Metadata)
	{
		uint32_t h = 0x9E3779B9;

		auto AddValue = [&h](uint64_t v)
		{
			h = (h ^ (uint32_t)v) * 0x85EBCA6B;
			h = (h << 13) | (h >> 19);

			h = (h ^ (uint32_t)(v >> 32)) * 0x85EBCA6B;
			h = (h << 13) | (h >> 19);
		};

		AddValue((uintptr_t)Metadata.FakePointer);
		AddValue((uintptr_t)Metadata.RealPointer);
		AddValue(Metadata.FakeBytes);
		AddValue(Metadata.RealBytes);

		h ^= h >> 16;
		h *= 0x7FEB352D;
		h ^= h >> 15;
		h *= 0x846CA68B;
		h ^= h >> 16;

		return h;
	}

	static inline bool SafeReadMemory(const void* src, void* dst, size_t size)
	{
#ifdef DEBUG
		SIZE_T bytesRead = 0;

		return ReadProcessMemory(GetCurrentProcess(), src, dst, size, &bytesRead) && bytesRead == size;
#else
		bool previous = (TlsGetValue(g_SafeMemcpyTlsIndex) != nullptr);

		TlsSetValue(g_SafeMemcpyTlsIndex, (LPVOID)1);

		__try
		{
			memcpy(dst, src, size);
			TlsSetValue(g_SafeMemcpyTlsIndex, previous ? (LPVOID)1 : nullptr);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			TlsSetValue(g_SafeMemcpyTlsIndex, previous ? (LPVOID)1 : nullptr);
			return false;
		}
#endif // DEBUG
	}

	static inline bool GetHeapPointer(LPVOID lpMem, LPVOID lpMetadata, HeapMemMetadata& Metadata)
	{
		// Attempt to get metadata
		if (!SafeReadMemory(lpMetadata, &Metadata, sizeof(HeapMemMetadata)))
		{
			return false;
		}

		// Check fake pointer in metadata
		if (lpMem != Metadata.FakePointer && lpMem != Metadata.RealPointer)
		{
			return false;
		}

		// Check real pointer
		if ((uintptr_t)Metadata.FakePointer < (uintptr_t)Metadata.RealPointer)
		{
			return false;
		}

		// Check hash
		if (Metadata.Hash != ComputeHash(Metadata))
		{
			return false;
		}

		return true;
	}

	static inline LPVOID GetRealHeapPointer(LPVOID lpMem, HeapMemMetadata& Metadata)
	{
		if ((uintptr_t)lpMem < MetadataOffset)
		{
			return lpMem;
		}

		LPVOID lpMetadata = reinterpret_cast<BYTE*>(lpMem) - MetadataOffset;

		if (GetHeapPointer(lpMem, lpMetadata, Metadata))
		{
			return Metadata.RealPointer;
		}

		return lpMem;
	}

	static inline LPVOID GetRealHeapPointer(LPVOID lpMem)
	{
		HeapMemMetadata Metadata;

		return GetRealHeapPointer(lpMem, Metadata);
	}

	static inline bool CheckHeapPointer(HANDLE hHeap, LPVOID lpMem)
	{
		__try
		{
			BOOL ret =
				RealRtlValidateHeap ? RealRtlValidateHeap(hHeap, 0, lpMem) :
				RealHeapValidate ? RealHeapValidate(hHeap, 0, lpMem) :
				HeapValidate(hHeap, 0, lpMem);

			return ret != FALSE;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	// Strictures
	struct type_dll
	{
		HMODULE dll = nullptr;
		std::wstring name;
		std::wstring fullname;
	};

	// FontSmoothing
	struct FontSystemSettings
	{
		bool isSet = false;
		BOOL enabled = FALSE;
		UINT type = 0;
		UINT contrast = 0;
		UINT orientation = 0;
	} fontSystemSettings;

	// MouseVanish
	struct MouseSystemSettings
	{
		bool isSet = false;
		BOOL enabled = FALSE;
	} mouseSystemSettings;

	// Gamma settings
	HDC hDC = nullptr;
	WORD lpRamp[3 * 256] = {};

	// Declare variables
	INITIALIZE_OUT_WRAPPED_PROC(GetProcAddress, unused);
	INITIALIZE_OUT_WRAPPED_PROC(GetModuleFileNameA, unused);
	INITIALIZE_OUT_WRAPPED_PROC(GetModuleFileNameW, unused);
	INITIALIZE_OUT_WRAPPED_PROC(GetDiskFreeSpaceA, unused);
	INITIALIZE_OUT_WRAPPED_PROC(GetDiskFreeSpaceExA, unused);
	INITIALIZE_OUT_WRAPPED_PROC(CreateThread, unused);
	INITIALIZE_OUT_WRAPPED_PROC(CreateFileA, unused);
	INITIALIZE_OUT_WRAPPED_PROC(VirtualAlloc, unused);
	INITIALIZE_OUT_WRAPPED_PROC(HeapAlloc, unused);
	INITIALIZE_OUT_WRAPPED_PROC(HeapFree, unused);
	INITIALIZE_OUT_WRAPPED_PROC(HeapWalk, unused);
	INITIALIZE_OUT_WRAPPED_PROC(HeapReAlloc, unused);
	INITIALIZE_OUT_WRAPPED_PROC(HeapSize, unused);
	INITIALIZE_OUT_WRAPPED_PROC(HeapValidate, unused);
	INITIALIZE_OUT_WRAPPED_PROC(RtlGetUserInfoHeap, unused);
	INITIALIZE_OUT_WRAPPED_PROC(RtlSetUserValueHeap, unused);
	INITIALIZE_OUT_WRAPPED_PROC(RtlSetUserFlagsHeap, unused);
	INITIALIZE_OUT_WRAPPED_PROC(QueryPerformanceFrequency, unused);
	INITIALIZE_OUT_WRAPPED_PROC(QueryPerformanceCounter, unused);
	INITIALIZE_OUT_WRAPPED_PROC(GetTickCount, unused);
	INITIALIZE_OUT_WRAPPED_PROC(GetTickCount64, unused);
	INITIALIZE_OUT_WRAPPED_PROC(timeGetTime, unused);
	INITIALIZE_OUT_WRAPPED_PROC(timeGetSystemTime, unused);

	FARPROC p_CreateProcessA = nullptr;
	FARPROC p_CreateProcessW = nullptr;
	WNDPROC OriginalWndProc = nullptr;

	DWORD SubtractTimeInMS_gtc = 0;
	int64_t SubtractTimeInMS_gtc64 = 0;
	int64_t SubtractTimeInTicks_qpc = 0;
	bool IsPerformanceFrequencyCapped = false;
	uint64_t PerformanceFrequency_real = 0;
	constexpr uint64_t PerformanceFrequency_cap = 0xFFFFFFFF;

	// Function declarations
	ULONGLONG GetTickCount64_Emulated();
	void InitializeASI(HMODULE hModule);
	void FindFiles(WIN32_FIND_DATAW*);
	void* memmem(const void* l, size_t l_len, const void* s, size_t s_len);
	LRESULT CALLBACK WndProcFilter(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
	bool IsRectTopBelowMonitor(HWND hWnd, RECT& rect);
}

// Execute a specified string
void Utils::Shell(const char* fileName)
{
	Logging::Log() << "Running process: " << fileName;

	// Get StartupInfo and ProcessInfo memory size and set process window to hidden
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	ZeroMemory(&si, sizeof(si));
	si.cb = sizeof(si);
	si.wShowWindow = SW_HIDE;
	ZeroMemory(&pi, sizeof(pi));

	// Start the child process
	if (!CreateProcessA(nullptr, const_cast<LPSTR>(fileName), nullptr, nullptr, true, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
	{
		// Failed to launch process!
		Logging::Log() << "Failed to launch process!";
	}
	else
	{
		// Wait for process to exit
		if (Config.WaitForProcess) WaitForSingleObjectEx(pi.hThread, INFINITE, true);

		// Close thread handle
		CloseHandle(pi.hThread);

		// Close process handle
		CloseHandle(pi.hProcess);
	}
	// Quit function
	return;
}

// Sets application DPI aware which can enable or disable DPI virtulization or High DPI scaling for this process
void Utils::ConfigureDpiAwareness()
{
#ifdef _DPI_AWARENESS_CONTEXTS_

	Logging::Log() << "Configuring DPI awareness...";

	enum DPI_MODE
	{
		DPI_SYSTEM_AWARE = 1,
		DPI_UNAWARE = 2,
		DPI_UNAWARE_GDI_SCALED = 3,
		DPI_PER_MONITOR_AWARE = 4,
		DPI_PER_MONITOR_AWARE_V2 = 5,
	};

	bool dpiConfigured = false;
	const char* dpiAwareness = nullptr;
	const char* procUsed = nullptr;

	HMODULE hUser32 = LoadLibraryA("user32.dll");
	if (hUser32)
	{
		SetProcessDpiAwarenessContextProc SetProcessDpiAwarenessContext = (SetProcessDpiAwarenessContextProc)GetProcAddress(hUser32, "SetProcessDpiAwarenessContext");

		if (SetProcessDpiAwarenessContext)
		{
			BOOL result = FALSE;
			switch (Config.ConfigureDpiAwareness)
			{
			default:
			case DPI_SYSTEM_AWARE:
				result = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
				dpiAwareness = "SystemAware";
				break;

			case DPI_UNAWARE:
				result = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
				dpiAwareness = "Unaware";
				break;

			case DPI_UNAWARE_GDI_SCALED:
				result = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED);
				dpiAwareness = "UnawareGdiScaled";
				break;

			case DPI_PER_MONITOR_AWARE:
				result = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
				dpiAwareness = "PerMonitorAware";
				break;

			case DPI_PER_MONITOR_AWARE_V2:
				result = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
				dpiAwareness = "PerMonitorAwareV2";
				break;
			}

			if (result)
			{
				dpiConfigured = true;
				procUsed = "SetProcessDpiAwarenessContext()";
			}
			else
			{
				DWORD err = GetLastError();
				if (err == ERROR_ACCESS_DENIED)
				{
					Logging::Log() << "DPI awareness was already configured by the process.";
					FreeLibrary(hUser32);
					return;
				}
			}
		}
	}
	if (!dpiConfigured)
	{
		HMODULE hShcore = LoadLibraryA("shcore.dll");
		if (hShcore)
		{
			SetProcessDpiAwarenessProc SetProcessDpiAwareness = (SetProcessDpiAwarenessProc)GetProcAddress(hShcore, "SetProcessDpiAwareness");

			if (SetProcessDpiAwareness)
			{
				HRESULT result = E_FAIL;
				switch (Config.ConfigureDpiAwareness)
				{
				default:
				case DPI_SYSTEM_AWARE:
					result = SetProcessDpiAwareness(PROCESS_SYSTEM_DPI_AWARE);
					dpiAwareness = "SystemAware";
					break;

				case DPI_UNAWARE:
				case DPI_UNAWARE_GDI_SCALED:
					result = SetProcessDpiAwareness(PROCESS_DPI_UNAWARE);
					dpiAwareness = "Unaware";
					break;

				case DPI_PER_MONITOR_AWARE:
				case DPI_PER_MONITOR_AWARE_V2:
					result = SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
					dpiAwareness = "PerMonitorAware";
					break;
				}

				if (SUCCEEDED(result))
				{
					dpiConfigured = true;
					procUsed = "SetProcessDpiAwareness()";
				}
				else if (result == E_ACCESSDENIED)
				{
					Logging::Log() << "DPI awareness was already configured by the process.";
					FreeLibrary(hUser32);
					FreeLibrary(hShcore);
					return;
				}
			}

			FreeLibrary(hShcore);
		}
	}
	if (!dpiConfigured && hUser32)
	{
		SetProcessDPIAwareProc SetProcessDPIAware = (SetProcessDPIAwareProc)GetProcAddress(hUser32, "SetProcessDPIAware");

		if (SetProcessDPIAware)
		{
			if (SetProcessDPIAware() != FALSE)
			{
				dpiConfigured = true;
				dpiAwareness = "SystemAware";
				procUsed = "SetProcessDPIAware()";
			}
		}
	}

	if (hUser32)
	{
		FreeLibrary(hUser32);
	}

	if (!dpiConfigured)
	{
		Logging::Log() << "Failed to configure DPI awareness!";
		return;
	}

	Logging::Log() << "Set DPI awareness to '" << dpiAwareness << "' using " << procUsed;

#endif // _DPI_AWARENESS_CONTEXTS_
}

FARPROC Utils::GetProcAddress(HMODULE hModule, LPCSTR lpProcName, FARPROC SetReturnValue)
{
	if (!lpProcName || !hModule)
	{
		return SetReturnValue;
	}

	FARPROC ProcAddress = GetProcAddress(hModule, lpProcName);

	if (!ProcAddress)
	{
		ProcAddress = SetReturnValue;
	}

	return ProcAddress;
}

// Update GetProcAddress to check for bad addresses
FARPROC WINAPI Utils::GetProcAddressHandler(HMODULE hModule, LPSTR lpProcName)
{
	DEFINE_STATIC_PROC_ADDRESS(GetProcAddressProc, GetProcAddress, GetProcAddress_out);

	FARPROC ProAddr = nullptr;

	if (GetProcAddress)
	{
		ProAddr = GetProcAddress(hModule, lpProcName);
	}
	if (!(Wrapper::ValidProcAddress(ProAddr)))
	{
		ProAddr = nullptr;
		SetLastError(127);
	}

	return ProAddr;
}

// Update GetModuleFileNameA to fix module name
DWORD WINAPI Utils::GetModuleFileNameAHandler(HMODULE hModule, LPSTR lpFilename, DWORD nSize)
{
	DEFINE_STATIC_PROC_ADDRESS(GetModuleFileNameAProc, GetModuleFileNameA, GetModuleFileNameA_out);

	if (GetModuleFileNameA)
	{
		DWORD ret = GetModuleFileNameA(hModule, lpFilename, nSize);

		if (lpFilename[0] != '\\' && lpFilename[1] != '\\' && lpFilename[2] != '\\' && lpFilename[3] != '\\')
		{
			DWORD lSize = GetModuleFileNameA(nullptr, lpFilename, nSize);
			char *pdest = strrchr(lpFilename, '\\');
			if (pdest && lSize > 0 && nSize - lSize + strlen(dtypename[dtype.dxwrapper]) > 0)
			{
				strcpy_s(pdest + 1, nSize - lSize, dtypename[dtype.dxwrapper]);
				return strlen(lpFilename);
			}
			return lSize;
		}

		return ret;
	}

	SetLastError(5);
	return 0;
}

// Update GetModuleFileNameW to fix module name
DWORD WINAPI Utils::GetModuleFileNameWHandler(HMODULE hModule, LPWSTR lpFilename, DWORD nSize)
{
	DEFINE_STATIC_PROC_ADDRESS(GetModuleFileNameWProc, GetModuleFileNameW, GetModuleFileNameW_out);

	if (GetModuleFileNameW)
	{
		DWORD ret = GetModuleFileNameW(hModule, lpFilename, nSize);

		if (lpFilename[0] != '\\' && lpFilename[1] != '\\' && lpFilename[2] != '\\' && lpFilename[3] != '\\')
		{
			DWORD lSize = GetModuleFileNameW(nullptr, lpFilename, nSize);
			wchar_t *pdest = wcsrchr(lpFilename, '\\');
			std::string str(dtypename[dtype.dxwrapper]);
			std::wstring wrappername(str.begin(), str.end());
			if (pdest && lSize > 0 && nSize - lSize + strlen(dtypename[dtype.dxwrapper]) > 0)
			{
				wcscpy_s(pdest + 1, nSize - lSize, wrappername.c_str());
				return wcslen(lpFilename);
			}
			return lSize;
		}

		return ret;
	}

	SetLastError(5);
	return 0;
}

BOOL WINAPI Utils::kernel_GetDiskFreeSpaceA(LPCSTR lpRootPathName, LPDWORD lpSectorsPerCluster, LPDWORD lpBytesPerSector, LPDWORD lpNumberOfFreeClusters, LPDWORD lpTotalNumberOfClusters)
{
	Logging::LogDebug() << __FUNCTION__;

	DEFINE_STATIC_PROC_ADDRESS(GetDiskFreeSpaceAProc, GetDiskFreeSpaceA, GetDiskFreeSpaceA_out);

	if (!GetDiskFreeSpaceA)
	{
		return FALSE;
	}

	// Older games often calculate:
	// TotalBytes = SectorsPerCluster * BytesPerSector * TotalClusters

	BOOL result = GetDiskFreeSpaceA(lpRootPathName, lpSectorsPerCluster, lpBytesPerSector, lpNumberOfFreeClusters, lpTotalNumberOfClusters);

	if (!result)
	{
		return result;
	}

	// Keep reported disk size below 2GB
	const ULONGLONG maxSize = 0x7FFFFFFF;

	const DWORD sectorsPerCluster = (lpSectorsPerCluster && *lpSectorsPerCluster) ? *lpSectorsPerCluster : 1;

	const DWORD bytesPerSector = (lpBytesPerSector && *lpBytesPerSector) ? *lpBytesPerSector : 512;

	ULONGLONG clusterSize = (ULONGLONG)sectorsPerCluster * (ULONGLONG)bytesPerSector;

	if (clusterSize == 0)
	{
		clusterSize = 1;
	}

	const DWORD maxClusters = (DWORD)(maxSize / clusterSize);

	if (lpTotalNumberOfClusters)
	{
		*lpTotalNumberOfClusters = min(*lpTotalNumberOfClusters, maxClusters);
	}

	if (lpNumberOfFreeClusters)
	{
		const DWORD totalNumberOfClusters = (lpTotalNumberOfClusters && *lpTotalNumberOfClusters) ? *lpTotalNumberOfClusters : maxClusters;

		*lpNumberOfFreeClusters = min(*lpNumberOfFreeClusters, totalNumberOfClusters);
	}

	return result;
}

BOOL WINAPI Utils::kernel_GetDiskFreeSpaceExA(LPCSTR lpDirectoryName, PULARGE_INTEGER lpFreeBytesAvailableToCaller, PULARGE_INTEGER lpTotalNumberOfBytes, PULARGE_INTEGER lpTotalNumberOfFreeBytes)
{
	Logging::LogDebug() << __FUNCTION__;

	DEFINE_STATIC_PROC_ADDRESS(GetDiskFreeSpaceExAProc, GetDiskFreeSpaceExA, GetDiskFreeSpaceExA_out);

	if (!GetDiskFreeSpaceExA)
	{
		return FALSE;
	}

	BOOL result = GetDiskFreeSpaceExA(lpDirectoryName, lpFreeBytesAvailableToCaller, lpTotalNumberOfBytes, lpTotalNumberOfFreeBytes);

	if (!result)
	{
		return result;
	}

	// Keep reported disk size below 2GB
	const ULONGLONG maxSize = 0x7FFFFFFF;

	if (lpTotalNumberOfBytes)
	{
		lpTotalNumberOfBytes->QuadPart = min(lpTotalNumberOfBytes->QuadPart, maxSize);
	}

	if (lpTotalNumberOfFreeBytes)
	{
		const ULONGLONG totalBytes = (lpTotalNumberOfBytes) ? lpTotalNumberOfBytes->QuadPart : maxSize;

		lpTotalNumberOfFreeBytes->QuadPart = min(lpTotalNumberOfFreeBytes->QuadPart, totalBytes);
	}

	if (lpFreeBytesAvailableToCaller)
	{
		const ULONGLONG totalBytes = (lpTotalNumberOfBytes) ? lpTotalNumberOfBytes->QuadPart : maxSize;

		lpFreeBytesAvailableToCaller->QuadPart = min(lpFreeBytesAvailableToCaller->QuadPart, totalBytes);
	}

	return result;
}

HANDLE WINAPI Utils::kernel_CreateThread(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress, LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId)
{
	Logging::LogDebug() << __FUNCTION__;

	DEFINE_STATIC_PROC_ADDRESS(CreateThreadProc, CreateThread, CreateThread_out);

	if (!CreateThread)
	{
		return nullptr;
	}

	// Check the current stack size, and if it's too small, increase it
	if (dwStackSize && dwStackSize < 1024 * 64)  // Minimum 64 KB stack size
	{
		dwStackSize = 1024 * 64;
	}

	// Call the original CreateThread with modified parameters
	if (Config.SingleProcAffinity)
	{
		DWORD ThreadID = 0;
		if (!lpThreadId) lpThreadId = &ThreadID;

		HANDLE thread = CreateThread(lpThreadAttributes, dwStackSize, lpStartAddress, lpParameter, dwCreationFlags | CREATE_SUSPENDED, lpThreadId);

		if (thread)
		{
			SetThreadAffinity(*lpThreadId);
			if (!(dwCreationFlags & CREATE_SUSPENDED))
			{
				ResumeThread(thread);
			}
		}

		return thread;
	}

	return CreateThread(lpThreadAttributes, dwStackSize, lpStartAddress, lpParameter, dwCreationFlags, lpThreadId);
}

HANDLE WINAPI Utils::kernel_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile)
{
	Logging::LogDebug() << __FUNCTION__ << " " << lpFileName;

	DEFINE_STATIC_PROC_ADDRESS(CreateFileAProc, CreateFileA, CreateFileA_out);

	if (!CreateFileA)
	{
		return nullptr;
	}

	auto IsPointerReadable = [](LPCVOID ptr) -> bool
		{
			MEMORY_BASIC_INFORMATION mbi = {};
			if (!ptr) return false;
			if (VirtualQuery(ptr, &mbi, sizeof(mbi)))
			{
				return (mbi.State == MEM_COMMIT) && (mbi.Protect & PAGE_READABLE_FLAGS);
			}
			return false;
		};

	auto IsPointerAligned = [](void* ptr, size_t alignment) -> bool
		{
			return (reinterpret_cast<uintptr_t>(ptr) % alignment) == 0;
		};

	auto SafeIsValidSecurityDescriptor = [](PSECURITY_DESCRIPTOR lpSD) -> bool
		{
			__try
			{
				return IsValidSecurityDescriptor(lpSD) != FALSE;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		};

	// Check for uninitialized Security Attributes
	SECURITY_ATTRIBUTES SecurityAttributes = {};
	if (lpSecurityAttributes &&
		lpSecurityAttributes->lpSecurityDescriptor &&
		(reinterpret_cast<uintptr_t>(lpSecurityAttributes->lpSecurityDescriptor) > 0x200000 ||	// Check for high-range garbage pointers
		!IsPointerAligned(lpSecurityAttributes->lpSecurityDescriptor, sizeof(void*)) ||			// Check if pointer is not byte aligned
		static_cast<uint32_t>(lpSecurityAttributes->bInheritHandle) > TRUE) &&					// Check if BOOL is not TRUE or FALSE
		(!IsPointerReadable(lpSecurityAttributes->lpSecurityDescriptor) || !SafeIsValidSecurityDescriptor(lpSecurityAttributes->lpSecurityDescriptor)))
	{
		LOG_LIMIT(3, __FUNCTION__ << " Fixing invalid SECURITY_ATTRIBUTES for CreateFileA");
		SecurityAttributes.nLength = lpSecurityAttributes->nLength;
		lpSecurityAttributes = &SecurityAttributes;
	}

	return CreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

LPVOID WINAPI Utils::kernel_VirtualAlloc(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect)
{
	Logging::LogDebug() << __FUNCTION__ " " << lpAddress << " " << dwSize << " " << flAllocationType << " " << flProtect;

	DEFINE_STATIC_PROC_ADDRESS(VirtualAllocProc, VirtualAlloc, VirtualAlloc_out);

	if (!VirtualAlloc)
	{
		return FALSE;
	}

	// If this is a stack allocation (MEM_RESERVE | MEM_COMMIT)
	if ((flAllocationType & MEM_RESERVE) && (flAllocationType & MEM_COMMIT))
	{
		// Ensure the reserve size is at least 1MB
		if (dwSize && dwSize < 1024 * 1024)  // 1MB minimum reserve
		{
			dwSize = 1024 * 1024;
		}
	}

	// Call the original VirtualAlloc function
	return VirtualAlloc(lpAddress, dwSize, flAllocationType, flProtect);
}

LPVOID WINAPI Utils::kernel_HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes)
{
	DEFINE_STATIC_PROC_ADDRESS(HeapAllocProc, HeapAlloc, HeapAlloc_out);

	if (!HeapAlloc)
	{
		return nullptr;
	}

	// Don't modify small allocations or non-serialized allocations
	if (dwBytes < 256 || (dwFlags & HEAP_NO_SERIALIZE))
	{
		return HeapAlloc(hHeap, dwFlags, dwBytes);
	}

	// Calculate the amount of extra memory to add
	SIZE_T ExtraBytes = dwBytes / 16;
	ExtraBytes = (ExtraBytes + HeapAlignment - 1) & ~(HeapAlignment - 1);

	// Check qualification before applying pre-buffer bytes
	SIZE_T PreBytes = 0;
	if (ExtraBytes > MetadataOffset * 2 && dwBytes >= 472 * 464 * 2)
	{
		PreBytes = ExtraBytes;
	}

	SIZE_T PostBytes = ExtraBytes;

	// Always add ExtraBytes to the end
	if (dwBytes > SIZE_MAX - (PreBytes + PostBytes))
	{
		return HeapAlloc(hHeap, dwFlags, dwBytes);
	}

	SIZE_T NewBytes = dwBytes + PreBytes + PostBytes;

	LPVOID RealPointer = HeapAlloc(hHeap, dwFlags, NewBytes);

	if (!RealPointer)
	{
		return HeapAlloc(hHeap, dwFlags, dwBytes);
	}

	LPVOID FakePointer = reinterpret_cast<BYTE*>(RealPointer) + PreBytes;

	// Add metadata to memory prebytes for use with later functions
	if (PreBytes)
	{
		HeapMemMetadata NewMetadata;

		NewMetadata.FakePointer = FakePointer;
		NewMetadata.RealPointer = RealPointer;
		NewMetadata.FakeBytes = dwBytes;
		NewMetadata.RealBytes = NewBytes;
		NewMetadata.Hash = ComputeHash(NewMetadata);

		LPVOID MetadataAddress = reinterpret_cast<BYTE*>(FakePointer) - MetadataOffset;

		bool MetadataValid =
			memcpy_s(MetadataAddress, sizeof(HeapMemMetadata), &NewMetadata, sizeof(HeapMemMetadata)) == 0 &&
			memcpy_s(RealPointer, sizeof(HeapMemMetadata), &NewMetadata, sizeof(HeapMemMetadata)) == 0;

		if (!MetadataValid)
		{
			SecureZeroMemory(MetadataAddress, sizeof(HeapMemMetadata));
			FakePointer = RealPointer;
		}
	}

	return FakePointer;
}

BOOL WINAPI Utils::kernel_HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem)
{
	DEFINE_STATIC_PROC_ADDRESS(HeapFreeProc, HeapFree, HeapFree_out);

	if (!HeapFree)
	{
		return FALSE;
	}

	if (!lpMem)
	{
		return HeapFree(hHeap, dwFlags, lpMem);
	}

	LPVOID RealPointer = GetRealHeapPointer(lpMem);

	if (!CheckHeapPointer(hHeap, RealPointer))
	{
		return FALSE;
	}

	return HeapFree(hHeap, dwFlags, RealPointer);
}

BOOLEAN NTAPI Utils::ntdll_RtlFreeHeap(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress)
{
	DEFINE_STATIC_PROC_ADDRESS(RtlFreeHeapProc, RtlFreeHeap, HeapFree_out);

	if (!RtlFreeHeap)
	{
		return FALSE;
	}

	if (!BaseAddress)
	{
		return RtlFreeHeap(HeapHandle, Flags, BaseAddress);
	}

	LPVOID RealPointer = GetRealHeapPointer(BaseAddress);

	if (!CheckHeapPointer(HeapHandle, RealPointer))
	{
		return FALSE;
	}

	return RtlFreeHeap(HeapHandle, Flags, RealPointer);
}

BOOL WINAPI Utils::kernel_HeapWalk(HANDLE hHeap, LPPROCESS_HEAP_ENTRY lpEntry)
{
	DEFINE_STATIC_PROC_ADDRESS(HeapWalkProc, HeapWalk, HeapWalk_out);
	HeapSizeProc HeapSize = RealHeapSize ? RealHeapSize : OriginalHeapSize;

	if (!HeapWalk)
	{
		return FALSE;
	}

	if (!lpEntry)
	{
		return HeapWalk(hHeap, lpEntry);
	}

	// Restore the previous entry before continuing enumeration
	// This is necessary because HeapWalk uses the structure to maintain its enumeration state
	if ((lpEntry->wFlags & PROCESS_HEAP_ENTRY_BUSY) && lpEntry->lpData)
	{
		HeapMemMetadata Metadata;

		if (GetRealHeapPointer(lpEntry->lpData, Metadata) != lpEntry->lpData)
		{
			SIZE_T RealSize = HeapSize(hHeap, 0, Metadata.RealPointer);

			lpEntry->lpData = Metadata.RealPointer;
			lpEntry->cbData = (DWORD)(RealSize != (SIZE_T)-1 ? RealSize : Metadata.RealBytes);
		}
	}

	// Call the real HeapWalk
	if (!HeapWalk(hHeap, lpEntry))
	{
		return FALSE;
	}

	// Only modify allocated blocks
	if (lpEntry->wFlags & PROCESS_HEAP_ENTRY_BUSY)
	{
		HeapMemMetadata Metadata;

		// Metadata is stored directly at the real allocation address
		if (GetHeapPointer(lpEntry->lpData, lpEntry->lpData, Metadata))
		{
			lpEntry->lpData = Metadata.FakePointer;
			lpEntry->cbData = (DWORD)Metadata.FakeBytes;
		}
	}

	return TRUE;
}

NTSTATUS NTAPI Utils::ntdll_RtlWalkHeap(PVOID HeapHandle, PDX_RTL_HEAP_WALK_ENTRY Entry)
{
	DEFINE_STATIC_PROC_ADDRESS(RtlWalkHeapProc, RtlWalkHeap, HeapWalk_out);
	HeapSizeProc HeapSize = RealHeapSize ? RealHeapSize : OriginalHeapSize;

	if (!RtlWalkHeap)
	{
		return (DX_NTSTATUS)0xC0000002L; // STATUS_NOT_IMPLEMENTED
	}

	if (!Entry)
	{
		return RtlWalkHeap(HeapHandle, Entry);
	}

	// Restore the previous entry before continuing enumeration.
	// RtlWalkHeap uses the structure to maintain its enumeration state.
	if ((Entry->Flags & DX_RTL_HEAP_BUSY) && Entry->DataAddress)
	{
		HeapMemMetadata Metadata;

		if (GetRealHeapPointer(Entry->DataAddress, Metadata) != Entry->DataAddress)
		{
			SIZE_T RealSize = HeapSize(HeapHandle, 0, Metadata.RealPointer);

			Entry->DataAddress = Metadata.RealPointer;
			Entry->DataSize = RealSize != (SIZE_T)-1 ? RealSize : Metadata.RealBytes;
		}
	}

	// Call the real RtlWalkHeap.
	NTSTATUS Status = RtlWalkHeap(HeapHandle, Entry);

	if (Status < 0)
	{
		return Status;
	}

	// Only modify allocated blocks.
	if ((Entry->Flags & DX_RTL_HEAP_BUSY) && Entry->DataAddress)
	{
		HeapMemMetadata Metadata;

		// Metadata is stored directly at the real allocation address.
		if (GetHeapPointer(Entry->DataAddress, Entry->DataAddress, Metadata))
		{
			Entry->DataAddress = Metadata.FakePointer;
			Entry->DataSize = Metadata.FakeBytes;
		}
	}

	return Status;
}

LPVOID WINAPI Utils::kernel_HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes)
{
	DEFINE_STATIC_PROC_ADDRESS(HeapReAllocProc, HeapReAlloc, HeapReAlloc_out);

	if (!HeapReAlloc)
	{
		return nullptr;
	}

	if (!lpMem)
	{
		return HeapReAlloc(hHeap, dwFlags, lpMem, dwBytes);
	}

	HeapMemMetadata Metadata;

	LPVOID HeapPointer = GetRealHeapPointer(lpMem, Metadata);

	if (!CheckHeapPointer(hHeap, HeapPointer))
	{
		return nullptr;
	}

	// No prefix metadata: use the original HeapReAlloc
	if (HeapPointer == lpMem)
	{
		return HeapReAlloc(hHeap, dwFlags, lpMem, dwBytes);
	}

	// Calculate the existing padding sizes
	SIZE_T PreBytes = (SIZE_T)Metadata.FakePointer - (SIZE_T)Metadata.RealPointer;

	if (Metadata.RealBytes < PreBytes || Metadata.RealBytes - PreBytes < Metadata.FakeBytes)
	{
		return nullptr;
	}

	SIZE_T PostBytes = PreBytes;

	// Calculate the new physical allocation size
	if (dwBytes > SIZE_MAX - PreBytes)
	{
		return nullptr;
	}

	SIZE_T NewBytes = PreBytes + dwBytes;

	if (PostBytes < SIZE_MAX - NewBytes)
	{
		NewBytes += PostBytes;
	}

	// Save metadata locations
	LPVOID OldMetadataAddress = reinterpret_cast<BYTE*>(Metadata.FakePointer) - MetadataOffset;

	// Clear metadata before reallocating
	SecureZeroMemory(Metadata.RealPointer, sizeof(HeapMemMetadata));
	SecureZeroMemory(OldMetadataAddress, sizeof(HeapMemMetadata));

	// Reallocate
	LPVOID RealPointer = HeapReAlloc(hHeap, dwFlags, HeapPointer, NewBytes);

	if (!RealPointer)
	{
		NewBytes = PreBytes + dwBytes;

		RealPointer = HeapReAlloc(hHeap, dwFlags, HeapPointer, NewBytes);

		if (!RealPointer)
		{
			// Original allocation is still valid, Restore metadata
			memcpy_s(Metadata.RealPointer, sizeof(HeapMemMetadata), &Metadata, sizeof(HeapMemMetadata));
			memcpy_s(OldMetadataAddress, sizeof(HeapMemMetadata), &Metadata, sizeof(HeapMemMetadata));

			return nullptr;
		}
	}

	LPVOID FakePointer = reinterpret_cast<BYTE*>(RealPointer) + PreBytes;

	// Explicitly zero newly exposed application memory when requested
	if ((dwFlags & HEAP_ZERO_MEMORY) && dwBytes > Metadata.FakeBytes)
	{
		SecureZeroMemory(reinterpret_cast<BYTE*>(FakePointer) + Metadata.FakeBytes, dwBytes - Metadata.FakeBytes);
	}

	// Update metadata
	HeapMemMetadata NewMetadata;

	NewMetadata.FakePointer = FakePointer;
	NewMetadata.RealPointer = RealPointer;
	NewMetadata.FakeBytes = dwBytes;
	NewMetadata.RealBytes = NewBytes;
	NewMetadata.Hash = ComputeHash(NewMetadata);

	LPVOID MetadataAddress = reinterpret_cast<BYTE*>(FakePointer) - MetadataOffset;

	bool MetadataValid =
		memcpy_s(MetadataAddress, sizeof(HeapMemMetadata), &NewMetadata, sizeof(HeapMemMetadata)) == 0 &&
		memcpy_s(RealPointer, sizeof(HeapMemMetadata), &NewMetadata, sizeof(HeapMemMetadata)) == 0;

	if (!MetadataValid)
	{
		SecureZeroMemory(MetadataAddress, sizeof(HeapMemMetadata));
		FakePointer = RealPointer;
	}

	return FakePointer;
}

SIZE_T WINAPI Utils::kernel_HeapSize(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem)
{
	DEFINE_STATIC_PROC_ADDRESS(HeapSizeProc, HeapSize, HeapSize_out);

	if (!HeapSize)
	{
		return SIZE_T(-1);
	}
	RealHeapSize = HeapSize;

	if (!lpMem)
	{
		return HeapSize(hHeap, dwFlags, lpMem);
	}

	HeapMemMetadata Metadata;

	LPVOID RealPointer = GetRealHeapPointer(lpMem, Metadata);

	if (!CheckHeapPointer(hHeap, RealPointer))
	{
		return SIZE_T(-1);
	}

	if (lpMem != RealPointer)
	{
		return Metadata.FakeBytes;
	}

	return HeapSize(hHeap, dwFlags, RealPointer);
}

BOOL WINAPI Utils::kernel_HeapValidate(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem)
{
	DEFINE_STATIC_PROC_ADDRESS(HeapValidateProc, HeapValidate, HeapValidate_out);

	if (!HeapValidate)
	{
		return FALSE;
	}
	RealHeapValidate = HeapValidate;

	return HeapValidate(hHeap, dwFlags, GetRealHeapPointer(lpMem));
}

BOOLEAN NTAPI Utils::ntdll_RtlValidateHeap(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress)
{
	DEFINE_STATIC_PROC_ADDRESS(RtlValidateHeapProc, RtlValidateHeap, HeapValidate_out);

	if (!RtlValidateHeap)
	{
		return FALSE;
	}
	RealRtlValidateHeap = RtlValidateHeap;

	return RtlValidateHeap(HeapHandle, Flags, GetRealHeapPointer(BaseAddress));
}

BOOLEAN NTAPI Utils::ntdll_RtlGetUserInfoHeap(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress, PVOID* UserValue, PULONG UserFlags)
{
	DEFINE_STATIC_PROC_ADDRESS(RtlGetUserInfoHeapProc, RtlGetUserInfoHeap, RtlGetUserInfoHeap_out);

	if (!RtlGetUserInfoHeap)
	{
		return FALSE;
	}

	return RtlGetUserInfoHeap(HeapHandle, Flags, GetRealHeapPointer(BaseAddress), UserValue, UserFlags);
}

BOOLEAN NTAPI Utils::ntdll_RtlSetUserValueHeap(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress, PVOID UserValue)
{
	DEFINE_STATIC_PROC_ADDRESS(RtlSetUserValueHeapProc, RtlSetUserValueHeap, RtlSetUserValueHeap_out);

	if (!RtlSetUserValueHeap)
	{
		return FALSE;
	}

	return RtlSetUserValueHeap(HeapHandle, Flags, GetRealHeapPointer(BaseAddress), UserValue);
}

BOOLEAN NTAPI Utils::ntdll_RtlSetUserFlagsHeap(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress, ULONG UserFlagsReset, ULONG UserFlagsSet)
{
	DEFINE_STATIC_PROC_ADDRESS(RtlSetUserFlagsHeapProc, RtlSetUserFlagsHeap, RtlSetUserFlagsHeap_out);

	if (!RtlSetUserFlagsHeap)
	{
		return FALSE;
	}

	return RtlSetUserFlagsHeap(HeapHandle, Flags, GetRealHeapPointer(BaseAddress), UserFlagsReset, UserFlagsSet);
}

bool Utils::InitUpTimeOffsets()
{
	constexpr uint64_t MS_PER_HOUR = 1000ULL * 60 * 60;

	// Gather system uptime values
	LARGE_INTEGER qpc, freq;
	if (!QueryPerformanceFrequency(&freq) || !QueryPerformanceCounter(&qpc))
	{
		Logging::Log() << __FUNCTION__ << " Error: Query Performance failed!";

		return false;
	}
	uint64_t ms_qpc = (qpc.QuadPart * 1000ULL) / freq.QuadPart;

	// Calculate full days from uptime in ms
	uint64_t timeInHours = ms_qpc / MS_PER_HOUR;  // total hours since boot
	uint64_t timeInMS = timeInHours * MS_PER_HOUR;  // milliseconds in those hours

	SubtractTimeInMS_gtc = static_cast<DWORD>(timeInMS);
	SubtractTimeInMS_gtc64 = timeInMS;
	SubtractTimeInTicks_qpc = (timeInMS * freq.QuadPart) / 1000ULL;

	PerformanceFrequency_real = freq.QuadPart;

	if (Config.FixPerfCounterUptime == 1 && PerformanceFrequency_real > PerformanceFrequency_cap)
	{
		IsPerformanceFrequencyCapped = true;

		Logging::Log() << __FUNCTION__ << " Warning: Frequency is too high capping it. " <<
			std::fixed << std::setprecision(3) <<
			" Real: " << ((double)PerformanceFrequency_real / 1'000'000'000.0) << " GHz" <<
			" Capped: " << ((double)PerformanceFrequency_cap / 1'000'000'000.0) << " GHz";
	}

	Logging::Log() << __FUNCTION__ << " Found " << timeInHours << " hours" << (timeInHours == 1 ? "" : "s") << " system up time!";

	return true;
}

BOOL WINAPI Utils::kernel_QueryPerformanceFrequency(LARGE_INTEGER* lpFrequency)
{
	DEFINE_STATIC_PROC_ADDRESS(QueryPerformanceFrequencyProc, QueryPerformanceFrequency, QueryPerformanceFrequency_out);

	if (!QueryPerformanceFrequency)
	{
		return 0;
	}

	if (lpFrequency)
	{
		if (IsPerformanceFrequencyCapped)
		{
			lpFrequency->QuadPart = PerformanceFrequency_cap;
		}
		else
		{
			lpFrequency->QuadPart = PerformanceFrequency_real;
		}

		return TRUE;
	}

	return QueryPerformanceFrequency(lpFrequency);
}

BOOL WINAPI Utils::kernel_QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount)
{
	DEFINE_STATIC_PROC_ADDRESS(QueryPerformanceCounterProc, QueryPerformanceCounter, QueryPerformanceCounter_out);

	if (!QueryPerformanceCounter)
	{
		return FALSE;
	}

	BOOL ret = QueryPerformanceCounter(lpPerformanceCount);
	if (ret != FALSE)
	{
		if (IsPerformanceFrequencyCapped)
		{
			// Use integer math with carefully ordered operations to increase precision
			int64_t delta = lpPerformanceCount->QuadPart - SubtractTimeInTicks_qpc;
			lpPerformanceCount->QuadPart = (delta / PerformanceFrequency_real) * PerformanceFrequency_cap +
				(delta % PerformanceFrequency_real) * PerformanceFrequency_cap / PerformanceFrequency_real;
		}
		else
		{
			lpPerformanceCount->QuadPart -= SubtractTimeInTicks_qpc;
		}
	}
	return ret;
}

ULONGLONG Utils::GetTickCount64_Emulated()
{
	struct QPF {
		BOOL ret;
		LARGE_INTEGER freq;
		QPF()
		{
			ret = kernel_QueryPerformanceFrequency(&freq);
		}
	};

	static QPF qpf;

	LARGE_INTEGER qpc;
	if (!qpf.ret || !kernel_QueryPerformanceCounter(&qpc))
	{
		return 0;
	}

	return (qpc.QuadPart * 1000ULL) / qpf.freq.QuadPart;
}

DWORD WINAPI Utils::kernel_GetTickCount()
{
	DEFINE_STATIC_PROC_ADDRESS(GetTickCountProc, GetTickCount, GetTickCount_out);

	if (!GetTickCount)
	{
		return 0;
	}

	if (IsPerformanceFrequencyCapped)
	{
		return static_cast<DWORD>(GetTickCount64_Emulated());
	}
	else
	{
		return GetTickCount() - SubtractTimeInMS_gtc;
	}
}

ULONGLONG WINAPI Utils::kernel_GetTickCount64()
{
	DEFINE_STATIC_PROC_ADDRESS(GetTickCount64Proc, GetTickCount64, GetTickCount64_out);

	if (!GetTickCount64)
	{
		return 0;
	}

	if (IsPerformanceFrequencyCapped)
	{
		return GetTickCount64_Emulated();
	}
	else
	{
		return GetTickCount64() - SubtractTimeInMS_gtc64;
	}
}

DWORD WINAPI Utils::winmm_timeGetTime()
{
	DEFINE_STATIC_PROC_ADDRESS(timeGetTimeProc, timeGetTime, timeGetTime_out);

	if (!timeGetTime)
	{
		return 0;
	}

	return timeGetTime() - SubtractTimeInMS_gtc;
}

MMRESULT WINAPI Utils::winmm_timeGetSystemTime(LPMMTIME pmmt, UINT cbmmt)
{
	DEFINE_STATIC_PROC_ADDRESS(timeGetSystemTimeProc, timeGetSystemTime, timeGetSystemTime_out);

	if (!timeGetSystemTime)
	{
		return TIMERR_NOCANDO;
	}

	MMRESULT result = timeGetSystemTime(pmmt, cbmmt);
	if (result == TIMERR_NOERROR)
	{
		if (cbmmt == sizeof(MMTIME) && pmmt->wType == TIME_MS)
		{
			pmmt->u.ms -= SubtractTimeInMS_gtc;
		}
	}
	return result;
}

void Utils::MarkAsValidCallTarget(void* allocationBase, size_t regionSize, size_t entryOffset)
{
	// CFG does not exist pre Win8.1
	static HMODULE hKernel32 = GetModuleHandleA("kernel32.dll");
	if (!hKernel32)
	{
		return;
	}

	static auto pSetProcessValidCallTargets = reinterpret_cast<PFN_SetProcessValidCallTargets>(GetProcAddress(hKernel32, "SetProcessValidCallTargets"));

	if (!pSetProcessValidCallTargets)
	{
		// Older OS (XP, Vista, 7, 8.0) ? CFG not supported
		return;
	}

	CFG_CALL_TARGET_INFO info = {};
	info.Offset = static_cast<ULONG_PTR>(entryOffset);
	info.Flags = CFG_CALL_TARGET_VALID;

	pSetProcessValidCallTargets(GetCurrentProcess(), allocationBase, regionSize, 1, &info);
}

static inline void ToLower(char* str)
{
	if (!str) return;
	while (*str)
	{
		*str = static_cast<char>(::tolower(static_cast<unsigned char>(*str)));
		++str;
	}
}

static inline void ToLower(wchar_t* str)
{
	if (!str) return;
	while (*str)
	{
		*str = static_cast<wchar_t>(::towlower(*str));
		++str;
	}
}

bool Utils::CheckIfSystemModuleLoaded(const char* moduleName)
{
	if (!moduleName || !*moduleName)
	{
		return false;
	}

	std::wstring moduleNameStr = AnsiToWide(moduleName);
	const wchar_t* moduleNameW = moduleNameStr.c_str();

	HMODULE hMod = GetModuleHandleW(moduleNameW);
	if (!hMod)
	{
		return false; // module not loaded
	}

	// Build: <System32>\<moduleName>
	CreateScopedHeapBuffer(wchar_t, sysDir, MAX_PATH);
	if (GetSystemDirectoryW(sysDir, MAX_PATH) == 0)
	{
		return false; // couldn't get system directory
	}

	std::wstring sysPath = sysDir;
	sysPath += L"\\";
	sysPath += moduleNameW;
	ToLower(&sysPath[0]);

	// Build: <Windows>\SysWOW64\<moduleName>
	CreateScopedHeapBuffer(wchar_t, windowsDir, MAX_PATH);
	if (GetWindowsDirectoryW(windowsDir, MAX_PATH) == 0)
	{
		return false; // couldn't get windows directory
	}

	std::wstring wowPath = windowsDir;
	wowPath += L"\\SysWOW64\\";
	wowPath += moduleNameW;
	ToLower(&wowPath[0]);

	if (GetModuleHandleW(sysPath.c_str()) || GetModuleHandleW(wowPath.c_str()))
	{
		return true;
	}

	return false;
}

std::wstring Utils::AnsiToWide(const char* str)
{
	if (!str)
		return std::wstring();

	int len = MultiByteToWideChar(CP_ACP, 0, str, -1, nullptr, 0);
	if (!len)
		return std::wstring();

	std::wstring result(len, L'\0');
	if (!MultiByteToWideChar(CP_ACP, 0, str, -1, &result[0], len))
		return std::wstring();

	result.resize(len - 1);
	return result;
}

std::string Utils::WideToAnsi(const wchar_t* str)
{
	if (!str)
		return std::string();

	int len = WideCharToMultiByte(CP_ACP, 0, str, -1, nullptr, 0, nullptr, nullptr);
	if (!len)
		return std::string();

	std::string result(len, '\0');
	if (!WideCharToMultiByte(CP_ACP, 0, str, -1, &result[0], len, nullptr, nullptr))
		return std::string();

	result.resize(len - 1);
	return result;
}

// Load custom dll files
void Utils::LoadCustomDll()
{
	for (size_t x = 0; x < Config.LoadCustomDllPath.size(); ++x)
	{
		// Check if path is empty
		if (!Config.LoadCustomDllPath[x].empty())
		{
			// Load dll from ini
			auto h = LoadLibraryA(Config.LoadCustomDllPath[x].c_str());

			// Cannot load dll
			if (!h)
			{
				Logging::Log() << "Cannot load custom library: " << Config.LoadCustomDllPath[x];
			}
		}
	}
}

// Initialize ASI module
void Utils::InitializeASI(HMODULE hModule)
{
	if (!hModule)
	{
		return;
	}

	PFN_InitializeASI p_InitializeASI = (PFN_InitializeASI)GetProcAddress(hModule, "InitializeASI");

	if (!p_InitializeASI)
	{
		return;
	}

	p_InitializeASI();
}

// Find asi plugins to load
void Utils::FindFiles(WIN32_FIND_DATAW* fd)
{
	CreateScopedHeapBuffer(wchar_t, dir, MAX_PATH);
	if (!GetCurrentDirectoryW(MAX_PATH, dir))
	{
		Logging::Log() << "Failed to get current directory.";
		return;
	}

	HANDLE asiFile = FindFirstFileW(L"*.asi", fd);
	if (asiFile == INVALID_HANDLE_VALUE)
	{
		return;
	}

	do {
		// Skip directories
		if (fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;

		const wchar_t* filename = fd->cFileName;
		size_t len = wcslen(filename);

		// Check for ".asi" extension (case-insensitive)
		if (len >= 4 && _wcsicmp(&filename[len - 4], L".asi") == 0)
		{
			CreateScopedHeapBuffer(wchar_t, fullPath, MAX_PATH);
			if (swprintf_s(fullPath, MAX_PATH, L"%s\\%s", dir, filename) < 0)
				continue;

			HMODULE h = LoadLibraryW(fullPath);

			// Ensure we're still in the original directory
			SetCurrentDirectoryW(dir);

			if (h)
			{
				InitializeASI(h);
			}
			else
			{
				Logging::Log() << "Unable to load ASI plugin. Error: " << GetLastError();
			}
		}
	} while (FindNextFileW(asiFile, fd));

	FindClose(asiFile);
}

// Load asi plugins
void Utils::LoadPlugins()
{
	Logging::Log() << "Loading ASI Plugins";

	CreateScopedHeapBuffer(wchar_t, originalDir, MAX_PATH);
	if (!GetCurrentDirectoryW(MAX_PATH, originalDir))
	{
		Logging::Log() << "Failed to get current directory.";
		return;
	}

	// Get directory of the DLL
	CreateScopedHeapBuffer(wchar_t, selfPath, MAX_PATH);
	if (!GetModuleFileNameW(hModule_dll, selfPath, MAX_PATH))
	{
		Logging::Log() << "Failed to get module file name.";
		return;
	}

	CreateScopedHeapBuffer(wchar_t, baseDir, MAX_PATH);
	wcscpy_s(baseDir, MAX_PATH, selfPath);

	wchar_t* lastSlash = wcsrchr(baseDir, L'\\');
	if (lastSlash) *lastSlash = L'\0'; // remove the filename

	WIN32_FIND_DATAW fd;

	// Load from base directory
	if (!Config.LoadFromScriptsOnly)
	{
		SetCurrentDirectoryW(baseDir);
		FindFiles(&fd);
	}

	// Load from subdirectories: scripts and plugins
	const wchar_t* subDirs[] = { L"scripts", L"plugins" };
	for (const auto& dir : subDirs)
	{
		CreateScopedHeapBuffer(wchar_t, fullPath, MAX_PATH);
		if (PathCombineW(fullPath, baseDir, dir) && SetCurrentDirectoryW(fullPath))
		{
			FindFiles(&fd);
		}
	}

	// Restore original working directory
	SetCurrentDirectoryW(originalDir);
}

HMEMORYMODULE Utils::LoadMemoryToDLL(LPVOID pMemory, DWORD Size)
{
	if (pMemory && Size)
	{
		return MemoryLoadLibrary(pMemory, Size);
	}
	return nullptr;
}

HMEMORYMODULE Utils::LoadResourceToMemory(DWORD ResID)
{
	HRSRC hResource = FindResource(hModule_dll, MAKEINTRESOURCE(ResID), RT_RCDATA);
	if (hResource)
	{
		HGLOBAL hLoadedResource = LoadResource(hModule_dll, hResource);
		if (hLoadedResource)
		{
			LPVOID pLockedResource = LockResource(hLoadedResource);
			if (pLockedResource)
			{
				DWORD dwResourceSize = SizeofResource(hModule_dll, hResource);
				if (dwResourceSize != 0)
				{
					return MemoryLoadLibrary(pLockedResource, dwResourceSize);
				}
			}
		}
	}
	return nullptr;
}

// Searches the memory
void *Utils::memmem(const void *l, size_t l_len, const void *s, size_t s_len)
{
	char *cur, *last;
	const char *cl = (const char *)l;
	const char *cs = (const char *)s;

	/* we need something to compare */
	if (!l_len || !s_len)
	{
		return nullptr;
	}

	/* "s" must be smaller or equal to "l" */
	if (l_len < s_len)
	{
		return nullptr;
	}

	/* special case where s_len == 1 */
	if (s_len == 1)
	{
		return (void*)memchr(l, (int)*cs, l_len);
	}

	/* the last position where it's possible to find "s" in "l" */
	last = (char *)cl + l_len - s_len;

	for (cur = (char *)cl; cur <= last; cur++)
	{
		if (cur[0] == cs[0] && !memcmp(cur, cs, s_len))
		{
			return cur;
		}
	}

	return nullptr;
}

// Reverse bit order
DWORD Utils::ReverseBits(DWORD v)
{
	// Details about the ReverseBits algorthm can be seen from stanford.edu:
	// http://graphics.stanford.edu/~seander/bithacks.html#ReverseParallel

	v = ((v >> 1) & 0x55555555) | ((v & 0x55555555) << 1);	// swap odd and even bits
	v = ((v >> 2) & 0x33333333) | ((v & 0x33333333) << 2);	// swap consecutive pairs
	v = ((v >> 4) & 0x0F0F0F0F) | ((v & 0x0F0F0F0F) << 4);	// swap nibbles
	v = ((v >> 8) & 0x00FF00FF) | ((v & 0x00FF00FF) << 8);	// swap bytes
	return (v >> 16) | (v << 16);							// swap 2-byte long pairs
}

DWORD Utils::ComputeRND(DWORD Seed, DWORD Num)
{
	LARGE_INTEGER pc = {};
	QueryPerformanceCounter(&pc);

	DWORD newSeed = pc.LowPart ^ pc.HighPart;
	DWORD rotated = (newSeed << 16) | (newSeed >> 16);
	return (Seed ^ newSeed) ^ (Num ^ rotated) ^ ReverseBits(newSeed);
}

// Removes the artificial resolution limit from Direct3D7 and below
void Utils::DDrawResolutionHack(HMODULE hD3DIm)
{
	const BYTE wantedBytes[] = { 0xB8, 0x00, 0x08, 0x00, 0x00, 0x39 };

	PIMAGE_DOS_HEADER pDosHeader = (PIMAGE_DOS_HEADER)hD3DIm;
	PIMAGE_NT_HEADERS pNtHeader = (PIMAGE_NT_HEADERS)((char *)pDosHeader + pDosHeader->e_lfanew);
	DWORD dwCodeBase = (DWORD)hD3DIm + pNtHeader->OptionalHeader.BaseOfCode;
	DWORD dwCodeSize = pNtHeader->OptionalHeader.SizeOfCode;
	DWORD dwOldProtect;

	DWORD dwPatchBase = (DWORD)memmem((void *)dwCodeBase, dwCodeSize, wantedBytes, sizeof(wantedBytes));
	if (dwPatchBase)
	{
		Logging::LogDebug() << __FUNCTION__ << " Found resolution check at: " << (void*)dwPatchBase;
		dwPatchBase++;
		VirtualProtect((LPVOID)dwPatchBase, 4, PAGE_EXECUTE_READWRITE, &dwOldProtect);
		*(DWORD *)dwPatchBase = (DWORD)-1;
		VirtualProtect((LPVOID)dwPatchBase, 4, dwOldProtect, &dwOldProtect);
	}
}

// Reset FPU if the _SW_INVALID flag is set
void Utils::ResetInvalidFPUState()
{
	if (_statusfp() & _SW_INVALID)
	{
		_clearfp();		// Clear invalid operation flag
		_statusfp();	// Re-read status after clearing
	}
}

void Utils::CheckMessageQueue(HWND hWnd)
{
	// Peek messages to help prevent a "Not Responding" window
	MSG msg = {};
	if (PeekMessage(&msg, hWnd, 0, 0, PM_NOREMOVE)) { BusyWaitYield((DWORD)-1); };
}

bool Utils::IsWindowsVistaOrNewer()
{
	static bool IsWindowsVistaOrNewer = []()
	{
		HMODULE hKernel32 = GetModuleHandleA("kernel32.dll");

		// Check if the Windows Vista+ APIs exist
		return hKernel32 &&
			GetProcAddress(hKernel32, "GetTickCount64") &&
			GetProcAddress(hKernel32, "InitializeCriticalSectionEx") &&
			GetProcAddress(hKernel32, "CancelSynchronousIo") &&
			GetProcAddress(hKernel32, "FlushProcessWriteBuffers");
	}();

	return IsWindowsVistaOrNewer;
}

bool Utils::IsWindows7OrNewer()
{
	static bool IsWindows7OrNewer = []()
	{
		HMODULE hKernel32 = GetModuleHandleA("kernel32.dll");

		// Check if the Windows 7+ APIs exist
		return hKernel32 &&
			GetProcAddress(hKernel32, "TryAcquireSRWLockExclusive") &&
			GetProcAddress(hKernel32, "SetThreadGroupAffinity") &&
			GetProcAddress(hKernel32, "SetSearchPathMode") &&
			GetProcAddress(hKernel32, "GetLogicalProcessorInformationEx");
	}();

	return IsWindows7OrNewer;
}

bool Utils::IsWindows8OrNewer()
{
	static bool IsWindows8OrNewer = []()
	{
		HMODULE hKernel32 = GetModuleHandleA("kernel32.dll");

		// Check if the Windows 8+ APIs exist
		return hKernel32 &&
			GetProcAddress(hKernel32, "GetSystemTimePreciseAsFileTime") &&
			GetProcAddress(hKernel32, "GetNumaNodeProcessorMaskEx") &&
			GetProcAddress(hKernel32, "GetNumaProximityNodeEx");
	}();

	return IsWindows8OrNewer;
}

bool Utils::IsWine()
{
	static bool IsWine = []()
	{
		HMODULE hNtdll = GetModuleHandleA("ntdll.dll");

		// Check if the Wine API exists
		return hNtdll &&
			GetProcAddress(hNtdll, "wine_get_version");
	}();

	return IsWine;
}

// Make sure this is evaluated only after the relevant graphics DLL has been loaded
bool Utils::IsWineD3D()
{
	static bool IsWineD3D = []()
	{
		HMODULE hWineD3D = GetModuleHandleA("wined3d.dll");

		// Check if the WineD3D APIs exist
		return hWineD3D &&
			GetProcAddress(hWineD3D, "wined3d_create");
	}();

	return IsWineD3D;
}

void Utils::GetGammaSettings()
{
	static std::atomic<bool> RunOnce = Config.ResetScreenRes;

	// Store gamma settings
	if (RunOnce)
	{
		// Handle concurrency issues
		static std::atomic<bool> flag = false;
		ScopedAtomicFlagSet ScopeGuard(flag);

		if (RunOnce)
		{
			RunOnce = false;

			HDC tmpDC = GetDC(nullptr);
			if (tmpDC)
			{
				struct GammaRampData
				{
					HDC hDC;
					WORD ramp[3][256];
					BOOL success;
				};

				static GammaRampData data = {};
				data.hDC = tmpDC;

				HANDLE hThread = CreateThread(nullptr, 0, [](LPVOID param) -> DWORD
				{
					GammaRampData* pData = static_cast<GammaRampData*>(param);
					pData->success = GetDeviceGammaRamp(pData->hDC, pData->ramp);
					return 0;
				}, &data, 0, nullptr);

				if (hThread)
				{
					DWORD waitResult = WaitForSingleObject(hThread, 2000);

					if (waitResult == WAIT_OBJECT_0)
					{
						if (data.success)
						{
							CopyMemory(lpRamp, data.ramp, sizeof(data.ramp));
							hDC = tmpDC;
						}
						else
						{
							Logging::Log() << "Failed to get device gamma ramp";
							ReleaseDC(nullptr, tmpDC);
						}
					}
					else
					{
						// Do not release the DC while a timed-out thread may still use it.
						// A timed-out thread can remain blocked indefinitely, so retain the DC.
						Logging::Log() << "GetDeviceGammaRamp timed out";
					}

					CloseHandle(hThread);
				}
				else
				{
					Logging::Log() << "Failed to create gamma ramp thread";
					ReleaseDC(nullptr, tmpDC);
				}
			}
		}
	}
}

void Utils::GetScreenSettings()
{
#if (_WIN32_WINNT >= 0x0502)
	// Read values from the registry if they exist
	DWORD Size = sizeof(int);
	if (RegGetValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Enabled", RRF_RT_REG_DWORD, nullptr, (PVOID)&fontSystemSettings.enabled, &Size) == ERROR_SUCCESS &&
		RegGetValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Type", RRF_RT_REG_DWORD, nullptr, (PVOID)&fontSystemSettings.type, &Size) == ERROR_SUCCESS &&
		RegGetValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Contrast", RRF_RT_REG_DWORD, nullptr, (PVOID)&fontSystemSettings.contrast, &Size) == ERROR_SUCCESS &&
		RegGetValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Orientation", RRF_RT_REG_DWORD, nullptr, (PVOID)&fontSystemSettings.orientation, &Size) == ERROR_SUCCESS)
	{
		fontSystemSettings.isSet = true;
	}

	// Store font settings
	if (!fontSystemSettings.isSet &&
		SystemParametersInfo(SPI_GETFONTSMOOTHING, 0, &fontSystemSettings.enabled, 0) &&
		SystemParametersInfo(SPI_GETFONTSMOOTHINGTYPE, 0, &fontSystemSettings.type, 0) &&
		SystemParametersInfo(SPI_GETFONTSMOOTHINGCONTRAST, 0, &fontSystemSettings.contrast, 0) &&
		SystemParametersInfo(SPI_GETFONTSMOOTHINGORIENTATION, 0, &fontSystemSettings.orientation, 0))
	{
		fontSystemSettings.isSet = true;
		RegSetKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Enabled", REG_DWORD, (PVOID)&fontSystemSettings.enabled, Size);
		RegSetKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Type", REG_DWORD, (PVOID)&fontSystemSettings.type, Size);
		RegSetKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Contrast", REG_DWORD, (PVOID)&fontSystemSettings.contrast, Size);
		RegSetKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Orientation", REG_DWORD, (PVOID)&fontSystemSettings.orientation, Size);
	}

	// Read values from the registry if they exist
	if (RegGetValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Mouse_Vanish", RRF_RT_REG_DWORD, nullptr, (PVOID)&mouseSystemSettings.enabled, &Size) == ERROR_SUCCESS)
	{
		mouseSystemSettings.isSet = true;
	}

	// Store mouse vanish settings
	if (!mouseSystemSettings.isSet &&
		SystemParametersInfo(SPI_GETMOUSEVANISH, 0, &mouseSystemSettings.enabled, 0))
	{
		mouseSystemSettings.isSet = true;
		RegSetKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Mouse_Vanish", REG_DWORD, (PVOID)&mouseSystemSettings.enabled, Size);
	}
#endif // _WIN32_WINNT >= 0x0502
}

void Utils::ResetScreenSettings()
{
	bool ReDrawDesktop = false;

	// Reset display settings
	if (Config.ResetScreenRes)
	{
		Logging::Log() << "Resetting screen settings";

		ReDrawDesktop = true;
		ChangeDisplaySettingsEx(nullptr, nullptr, nullptr, CDS_RESET, nullptr);
	}

#if (_WIN32_WINNT >= 0x0502)
	// Reset font settings
	if (fontSystemSettings.isSet)
	{
		FontSystemSettings Font;
		SystemParametersInfo(SPI_GETFONTSMOOTHING, 0, &Font.enabled, 0);
		SystemParametersInfo(SPI_GETFONTSMOOTHINGTYPE, 0, &Font.type, 0);
		SystemParametersInfo(SPI_GETFONTSMOOTHINGCONTRAST, 0, &Font.contrast, 0);
		SystemParametersInfo(SPI_GETFONTSMOOTHINGORIENTATION, 0, &Font.orientation, 0);

		// Update if font settings has changed
		BOOL success = TRUE;
		if (Font.enabled != fontSystemSettings.enabled ||
			Font.type != fontSystemSettings.type ||
			Font.contrast != fontSystemSettings.contrast ||
			Font.orientation != fontSystemSettings.orientation)
		{
			Logging::Log() << "Resetting font smoothing";

			ReDrawDesktop = true;
			success &= SystemParametersInfo(SPI_SETFONTSMOOTHING, fontSystemSettings.enabled, nullptr, SPIF_SENDCHANGE);
			success &= SystemParametersInfo(SPI_SETFONTSMOOTHINGTYPE, 0, reinterpret_cast<LPVOID>(fontSystemSettings.type), SPIF_SENDCHANGE);
			success &= SystemParametersInfo(SPI_SETFONTSMOOTHINGCONTRAST, 0, reinterpret_cast<LPVOID>(fontSystemSettings.contrast), SPIF_SENDCHANGE);
			success &= SystemParametersInfo(SPI_SETFONTSMOOTHINGORIENTATION, 0, reinterpret_cast<LPVOID>(fontSystemSettings.orientation), SPIF_SENDCHANGE);
		}

		// Delete registry keys
		if (success)
		{
			RegDeleteKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Enabled");
			RegDeleteKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Type");
			RegDeleteKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Contrast");
			RegDeleteKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Font_Orientation");
		}
	}

	// Restore Mouse Vanish
	if (mouseSystemSettings.isSet)
	{
		MouseSystemSettings Mouse;
		SystemParametersInfo(SPI_GETMOUSEVANISH, 0, &Mouse.enabled, 0);

		// Update if mouse settings has changed
		BOOL success = TRUE;
		if (Mouse.enabled != mouseSystemSettings.enabled)
		{
			Logging::Log() << "Resetting mouse vanish settings";

			ReDrawDesktop = true;
			success &= SystemParametersInfo(SPI_SETMOUSEVANISH, 0, &mouseSystemSettings.enabled, 0);
		}

		// Delete registry keys
		if (success)
		{
			RegDeleteKeyValueA(HKEY_CURRENT_USER, "Volatile Environment", "DxWrapper_Mouse_Vanish");
		}
	}
#endif // _WIN32_WINNT >= 0x0502

	// Reset Gamma Ramp
	if (hDC)
	{
		Logging::Log() << "Resetting gamma ramp";

		ReDrawDesktop = true;
		SetDeviceGammaRamp(hDC, lpRamp);
		ReleaseDC(nullptr, hDC);
		hDC = nullptr;
	}

	// Redraw desktop window
	if (ReDrawDesktop)
	{
		RedrawWindow(nullptr, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
	}
}

void Utils::ResetGamma()
{
	// Get the device context for the screen
	HDC hdc = ::GetDC(NULL);

	if (hdc)
	{
		// Create a default gamma ramp (linear ramp)
		WORD defaultRamp[3][256] = {};
		for (int i = 0; i < 256; i++)
		{
			WORD value = WORD(i * 257);  // Linear mapping (0 maps to 0, 255 maps to 65535)
			defaultRamp[0][i] = value;  // Red
			defaultRamp[1][i] = value;  // Green
			defaultRamp[2][i] = value;  // Blue
		}

		// Set the default gamma ramp
		if (!::SetDeviceGammaRamp(hdc, defaultRamp))
		{
			Logging::Log() << __FUNCTION__ << " Error: Failed to reset gamma ramp!";
		}

		// Release the device context
		::ReleaseDC(NULL, hdc);
	}
	else
	{
		Logging::Log() << __FUNCTION__ << " Error: Failed to get device context!";
	}
}

HWND Utils::GetTopLevelWindowOfCurrentProcess()
{
	HWND foregroundWindow = GetForegroundWindow();

	if (foregroundWindow)
	{
		DWORD foregroundProcessId;
		GetWindowThreadProcessId(foregroundWindow, &foregroundProcessId);

		DWORD currentProcessId = GetCurrentProcessId();

		if (foregroundProcessId == currentProcessId)
		{
			return foregroundWindow;
		}
	}

	return nullptr; // No top-level window found for the current process.
}

bool Utils::IsMainWindow(HWND hWnd)
{
	// A main window is a top-level window without a parent
	return GetWindow(hWnd, GW_OWNER) == nullptr && IsWindowVisible(hWnd);
}

HWND Utils::GetMainWindowForProcess(DWORD processId)
{
	struct {
		DWORD processID = 0;
		HWND mainWindow = nullptr;
	} lparam;
	lparam.processID = processId;

	EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL {
		DWORD windowProcessId = 0;
		GetWindowThreadProcessId(hWnd, &windowProcessId);

		if (windowProcessId == reinterpret_cast<DWORD*>(lParam)[0] && IsMainWindow(hWnd))
		{
			*reinterpret_cast<HWND*>(reinterpret_cast<DWORD*>(lParam) + 1) = hWnd;
			return FALSE; // Found the main window, stop enumeration
		}
		return TRUE; // Continue searching
		}, reinterpret_cast<LPARAM>(&lparam));

	return lparam.mainWindow;
}

bool Utils::IsWindowRectEqualOrLarger(HWND srchWnd, HWND desthWnd)
{
	RECT rect1, rect2;

	if (GetWindowRect(srchWnd, &rect1) && GetWindowRect(desthWnd, &rect2))
	{
		int width1 = rect1.right - rect1.left;
		int height1 = rect1.bottom - rect1.top;

		int width2 = rect2.right - rect2.left;
		int height2 = rect2.bottom - rect2.top;

		return (width1 >= width2) && (height1 >= height2);
	}

	// If GetWindowRect fails for either window, return false.
	return false;
}

static BOOL WINAPI kernel_CreateProcessA(LPCSTR lpApplicationName, LPSTR lpCommandLine, LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags,
	LPVOID lpEnvironment, LPCSTR lpCurrentDirectory, LPSTARTUPINFOA lpStartupInfo, LPPROCESS_INFORMATION lpProcessInformation)
{
	DEFINE_STATIC_PROC_ADDRESS(CreateProcessAFunc, CreateProcessA, Utils::p_CreateProcessA);

	if (!CreateProcessA)
	{
		Logging::Log() << __FUNCTION__ << " Error: invalid proc address!";

		if (lpProcessInformation)
		{
			lpProcessInformation->dwProcessId = 0;
			lpProcessInformation->dwThreadId = 0;
			lpProcessInformation->hProcess = nullptr;
			lpProcessInformation->hThread = nullptr;
		}
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}

	if (stristr(lpCommandLine, "gameux.dll,GameUXShim", MAX_PATH))
	{
		Logging::Log() << __FUNCTION__ << " " << lpCommandLine;

		CreateScopedHeapBuffer(char, CommandLine, MAX_PATH);

		for (int x = 0; x < MAX_PATH && lpCommandLine && lpCommandLine[x] != ',' && lpCommandLine[x] != '\0'; x++)
		{
			CommandLine[x] = lpCommandLine[x];
		}

		return CreateProcessA(lpApplicationName, CommandLine, lpProcessAttributes, lpThreadAttributes, bInheritHandles, dwCreationFlags,
			lpEnvironment, lpCurrentDirectory, lpStartupInfo, lpProcessInformation);
	}

	return CreateProcessA(lpApplicationName, lpCommandLine, lpProcessAttributes, lpThreadAttributes, bInheritHandles, dwCreationFlags,
		lpEnvironment, lpCurrentDirectory, lpStartupInfo, lpProcessInformation);
}

static BOOL WINAPI kernel_CreateProcessW(LPCWSTR lpApplicationName, LPWSTR lpCommandLine, LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags,
	LPVOID lpEnvironment, LPCWSTR lpCurrentDirectory, LPSTARTUPINFOW lpStartupInfo, LPPROCESS_INFORMATION lpProcessInformation)
{
	DEFINE_STATIC_PROC_ADDRESS(CreateProcessWProc, CreateProcessW, Utils::p_CreateProcessW);

	if (!CreateProcessW)
	{
		Logging::Log() << __FUNCTION__ << " Error: invalid proc address!";

		if (lpProcessInformation)
		{
			lpProcessInformation->dwProcessId = 0;
			lpProcessInformation->dwThreadId = 0;
			lpProcessInformation->hProcess = nullptr;
			lpProcessInformation->hThread = nullptr;
		}
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}

	if (wcsistr(lpCommandLine, L"gameux.dll,GameUXShim", MAX_PATH))
	{
		Logging::Log() << __FUNCTION__ << " " << lpCommandLine;

		CreateScopedHeapBuffer(wchar_t, CommandLine, MAX_PATH);

		for (int x = 0; x < MAX_PATH && lpCommandLine && lpCommandLine[x] != ',' && lpCommandLine[x] != '\0'; x++)
		{
			CommandLine[x] = lpCommandLine[x];
		}

		return CreateProcessW(lpApplicationName, CommandLine, lpProcessAttributes, lpThreadAttributes, bInheritHandles, dwCreationFlags,
			lpEnvironment, lpCurrentDirectory, lpStartupInfo, lpProcessInformation);
	}

	return CreateProcessW(lpApplicationName, lpCommandLine, lpProcessAttributes, lpThreadAttributes, bInheritHandles, dwCreationFlags,
		lpEnvironment, lpCurrentDirectory, lpStartupInfo, lpProcessInformation);
}

DWORD Utils::GetThreadIDByHandle(HANDLE hThread)
{
	HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
	GetThreadIdProc pGetThreadId = nullptr;
	if (kernel32)
	{
		pGetThreadId = (GetThreadIdProc)GetProcAddress(kernel32, "GetThreadId");
	}

	if (pGetThreadId)
	{
		return pGetThreadId(hThread);
	}
	else
	{
		// Create a snapshot of the system's current processes and threads.
		HANDLE hThreadSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);

		if (hThreadSnapshot != INVALID_HANDLE_VALUE)
		{
			THREADENTRY32 te32 = {};
			te32.dwSize = sizeof(THREADENTRY32);

			// Iterate through the thread list to find the thread with the specified handle.
			if (Thread32First(hThreadSnapshot, &te32))
			{
				do
				{
					HANDLE hThreadSnapshotHandle = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te32.th32ThreadID);
					if (hThreadSnapshotHandle != NULL)
					{
						if (hThreadSnapshotHandle == hThread)
						{
							CloseHandle(hThreadSnapshot);
							CloseHandle(hThreadSnapshotHandle);
							return te32.th32ThreadID;
						}
						CloseHandle(hThreadSnapshotHandle);
					}
				} while (Thread32Next(hThreadSnapshot, &te32));
			}
			CloseHandle(hThreadSnapshot);
		}

		// Thread not found.
		return 0;
	}
}

void Utils::DisableGameUX()
{
	// Logging
	Logging::Log() << "Disabling Microsoft Game Explorer...";

	// Hook CreateProcess APIs
	Logging::Log() << "Hooking 'CreateProcess' API...";
	HMODULE h_kernel32 = GetModuleHandleA("kernel32");
	if (h_kernel32)
	{
		Hook::HotPatch(GetProcAddress(h_kernel32, "CreateProcessA"), "CreateProcessA", *kernel_CreateProcessA, p_CreateProcessA);
		Hook::HotPatch(GetProcAddress(h_kernel32, "CreateProcessW"), "CreateProcessW", *kernel_CreateProcessW, p_CreateProcessW);
	}
}

inline static UINT GetValueFromString(wchar_t* str)
{
	int num = 0;
	for (UINT i = 0; i < wcslen(str); i++)
	{
		if (iswdigit(str[i]))
		{
			num = (num * 10) + (str[i] - '0');
		}
		else if (num)
		{
			break;
		}
	}
	return num;
}

// Wait for window actions
void Utils::WaitForWindowActions(HWND hWnd, DWORD Loops)
{
	UINT x = 0;
	while (true)
	{
		// Peek at the messages without removing them
		MSG msg;
		if (PeekMessage(&msg, hWnd, 0, 0, PM_NOREMOVE))
		{
			// A message is available, but we won't process it here
			Sleep(0); // Allow other threads to run
		}
		else
		{
			// No messages in the queue, exit the loop
			break;
		}

		// Only loop limited times
		if (++x > Loops)
		{
			break;
		}
	}
}

// Single precision and exceptions disabled
void Utils::ApplyFPUSetup()
{
	unsigned int currentControl = 0;
	unsigned int newControl = _EM_INEXACT | _EM_UNDERFLOW | _EM_OVERFLOW | _EM_ZERODIVIDE | _EM_INVALID | _EM_DENORMAL;

	_controlfp_s(&currentControl, newControl, _MCW_EM);
}

void Utils::GetModuleFromAddress(void* address, char* module, const size_t size)
{
	if (!module || size == 0)
	{
		return;
	}

	module[0] = '\0'; // Ensure null-termination in case of failure

	HMODULE hModule = NULL;
	HANDLE hProcess = GetCurrentProcess();
	MEMORY_BASIC_INFORMATION mbi;

	// Query the memory region of the given address
	if (VirtualQueryEx(hProcess, address, &mbi, sizeof(mbi)))
	{
		hModule = (HMODULE)mbi.AllocationBase;

		if (hModule)
		{
			if (GetModuleFileNameA(hModule, module, static_cast<DWORD>(size)) == 0)
			{
				module[0] = '\0'; // Ensure null-termination if GetModuleFileNameA() fails
			}
		}
	}
}

bool Utils::SetWndProcFilter(HWND hWnd)
{
	// Check window handle
	if (!IsWindow(hWnd))
	{
		Logging::Log() << __FUNCTION__ << " Error: hWnd invalid!";
		return false;
	}

	// Check if WndProc is already overloaded
	if (OriginalWndProc)
	{
		Logging::Log() << __FUNCTION__ << " Error: WndProc already overloaded!";
		return false;
	}

	LOG_LIMIT(3, __FUNCTION__ << " Setting new WndProc " << hWnd);

	// Store existing WndProc
	OriginalWndProc = (WNDPROC)GetWindowLong(hWnd, GWL_WNDPROC);

	// Set new WndProc
	if (!OriginalWndProc || !SetWindowLong(hWnd, GWL_WNDPROC, (LONG)WndProcFilter))
	{
		Logging::Log() << __FUNCTION__ << " Failed to overload WndProc!";
		OriginalWndProc = nullptr;
		return false;
	}

	return true;
}

bool Utils::RestoreWndProcFilter(HWND hWnd)
{
	// Check window handle
	if (!IsWindow(hWnd))
	{
		Logging::Log() << __FUNCTION__ << " Error: hWnd invalid!";
		return false;
	}

	// Check if WndProc is overloaded
	if (!OriginalWndProc)
	{
		Logging::Log() << __FUNCTION__ << " Error: WndProc is not yet overloaded!";
		return false;
	}

	// Get current WndProc
	WNDPROC CurrentWndProc = (WNDPROC)GetWindowLong(hWnd, GWL_WNDPROC);

	// Check if WndProc is overloaded
	if (CurrentWndProc != WndProcFilter)
	{
		Logging::Log() << __FUNCTION__ << " Error: WndProc does not match!";
		return false;
	}

	// Resetting WndProc
	if (!SetWindowLong(hWnd, GWL_WNDPROC, (LONG)OriginalWndProc))
	{
		Logging::Log() << __FUNCTION__ << " Failed to reset WndProc";
		return false;
	}

	OriginalWndProc = nullptr;
	return true;
}

LRESULT CALLBACK Utils::WndProcFilter(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	Logging::LogDebug() << __FUNCTION__ << " " << Logging::hex(uMsg);

	return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

inline bool Utils::IsRectTopBelowMonitor(HWND hWnd, RECT& rect)
{
	HMONITOR hMonitor = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);

	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);

	if (!GetMonitorInfo(hMonitor, &mi))
	{
		return false;
	}

	return rect.top > mi.rcMonitor.top;
}

void Utils::ClipMouseCursor(HWND hWnd, const LONG clipWidth, const LONG clipHeight)
{
	Logging::LogDebug() << __FUNCTION__ << " " << hWnd;

	RECT windowRect, clientRect;

	if (!IsWindow(hWnd) || !GetWindowRect(hWnd, &windowRect) || !GetClientRect(hWnd, &clientRect) || clipWidth < 1 || clipHeight < 1)
	{
		return;
	}

	POINT clientTopLeft = { 0, 0 };

	ClientToScreen(hWnd, &clientTopLeft);

	LONG clientWidth = clientRect.right - clientRect.left;
	LONG clientHeight = clientRect.bottom - clientRect.top;

	// If window client is larger use clipWidth/clipHeight
	bool useClipSize = (clientWidth > clipWidth || clientHeight > clipHeight);

	RECT clipRect = {
		clientTopLeft.x,
		clientTopLeft.y,
		clientTopLeft.x + (useClipSize ? clipWidth : clientWidth),
		clientTopLeft.y + (useClipSize ? clipHeight : clientHeight)
	};

	if (Config.EnableCursorClip == 1 && IsRectTopBelowMonitor(hWnd, clipRect))
	{
		// Assuming windowed game use window rect for clipping
		ClipCursor(&windowRect);
		return;
	}

	ClipCursor(&clipRect);
}

void Utils::UnClipMouseCursor()
{
	Logging::LogDebug() << __FUNCTION__;

	ClipCursor(nullptr);
}
