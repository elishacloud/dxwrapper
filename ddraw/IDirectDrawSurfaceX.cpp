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
*/

#include "winmm.h"
#include "ddraw.h"
#include <deque>
#include <unordered_set>
#include <fstream>
#include "Utils\Utils.h"
#include "GDI\WndProc.h"

#define CheckCreateInterface(interfacex, name, device, surface, lost) \
{ \
	HRESULT c_hr = interfacex->CheckInterface(name, device, surface, lost); \
	if (FAILED(c_hr)) \
	{ \
		return c_hr; \
	} \
}

#define CheckOnlyInterfaceSafty(interfacex, name, lost) \
{ \
	HRESULT c_hr = interfacex->CheckOnlyInterface(name, lost); \
	if (FAILED(c_hr)) \
	{ \
		return c_hr; \
	} \
}

namespace {
	constexpr DWORD ExtraHeightPadding = 4;
	constexpr DWORD SurfaceWaitTimeoutMS = 4;

	// Used for dummy mipmaps
	std::vector<BYTE, aligned_allocator<BYTE, 4>> dummySurface;

	// Used to allow presenting non-primary surfaces in case the primary surface present fails
	bool dirtyFlag = false;
	bool SceneReady = false;
	bool IsPresentRunning = false;

	// Used for sharing emulated memory
	bool ShareEmulatedMemory = false;
	std::vector<EMUSURFACE*> memorySurfaces;
}

using namespace DdrawWrapper;

// ******************************
// IUnknown functions
// ******************************

HRESULT m_IDirectDrawSurfaceX::QueryInterface(REFIID riid, LPVOID FAR* ppvObj, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") " << riid;

	if (!ppvObj)
	{
		return E_POINTER;
	}
	*ppvObj = nullptr;

	if (riid == IID_GetRealInterface)
	{
		*ppvObj = ProxyInterface;
		return DD_OK;
	}
	if (riid == IID_GetInterfaceX)
	{
		*ppvObj = this;
		return DD_OK;
	}
	if (riid == IID_GetMipMapLevel)
	{
		*ppvObj = 0;
		return DD_OK;
	}

	const bool IsD3DDevice = IsValid3DDeviceGUID(riid);

	DWORD DxVersion = (Config.Dd7to9 && CheckWrapperType(riid)) ? GetGUIDVersion(riid) : DirectXVersion;

	if (riid == GetWrapperType(DxVersion) || riid == IID_IUnknown)
	{
		if (Config.Dd7to9 && riid == IID_IDirectDrawSurface7 && IsCreatedByDDFactory())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Query Not Implemented for " << riid << " from " << GetWrapperType(DirectXVersion));

			return E_NOINTERFACE;
		}

		*ppvObj = GetWrapperInterfaceX(DxVersion);

		AddRef(DxVersion);

		return DD_OK;
	}

	if (GetWrapperType(DirectXVersion) == IID_IUnknown)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: DirectXVersion is unsupported version: " << DirectXVersion);
	}

	if (Config.Dd7to9)
	{
		// Check for device interface
		if (FAILED(CheckInterface(__FUNCTION__, false, false, false)))
		{
			return E_NOINTERFACE;
		}

		if (IsD3DDevice)
		{
			// Check for Direct3D surface
			if (!IsSurface3D())
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not a Direct3D surface for " << riid << " from " << GetWrapperType(DirectXVersion));

				return E_NOINTERFACE;
			}

			m_IDirect3DX* D3DX = *ddrawParent->GetCurrentD3D();

			if (!D3DX)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: Direct3D not setup when creating Direct3DDevice.");
			}

			DxVersion =
				(DirectXVersion == 1) ? 1 :
				(DirectXVersion == 2) ? 1 :
				(DirectXVersion == 3) ? 2 :
				(DirectXVersion == 4) ? 3 :
				DirectXVersion;

			if (!attached3DDevice)
			{
				SURFACE_PARENT ParentSurface = { this, DirectXVersion };

				// No need to add a ref when creating a device because it is already added when creating the device
				attached3DDevice = new m_IDirect3DDeviceX(ddrawParent, D3DX, (LPDIRECTDRAWSURFACE7)GetWrapperInterfaceX(DirectXVersion), riid, &ParentSurface, DxVersion);
			}
			else
			{
				attached3DDevice->AddRef(DxVersion);
			}

			*ppvObj = attached3DDevice->GetWrapperInterfaceX(DxVersion);

			return D3D_OK;
		}
		// ColorControl doesn't work on native ddraw
		/*if (riid == IID_IDirectDrawColorControl)
		{
			m_IDirectDrawColorControl* lpColorControl = ddrawParent->GetColorControlInterface();

			if (lpColorControl)
			{
				*ppvObj = lpColorControl;

				lpColorControl->AddRef();
			}
			else
			{
				if (FAILED(ddrawParent->CreateColorControl(reinterpret_cast<m_IDirectDrawColorControl**>(ppvObj))))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: Failed to create ColorControl for " << riid << " from " << GetWrapperType(DirectXVersion));

					return E_NOINTERFACE;
				}
			}

			return DD_OK;
		}*/
		if (riid == IID_IDirectDrawGammaControl)
		{
			if (IsCreatedByDDFactory())
			{
				LOG_LIMIT(100, __FUNCTION__ << " Query Not Implemented for " << riid << " from " << GetWrapperType(DirectXVersion));

				return E_NOINTERFACE;
			}

			m_IDirectDrawGammaControl* lpGammaControl = ddrawParent->GetGammaControlInterface();

			if (lpGammaControl)
			{
				*ppvObj = lpGammaControl;

				lpGammaControl->AddRef();
			}
			else
			{
				if (FAILED(ddrawParent->CreateGammaControl(reinterpret_cast<m_IDirectDrawGammaControl**>(ppvObj))))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: Failed to create Gamma for " << riid << " from " << GetWrapperType(DirectXVersion));

					return E_NOINTERFACE;
				}
			}

			return DD_OK;
		}
		if (riid == IID_IDirect3DTexture || riid == IID_IDirect3DTexture2)
		{
			if (ddrawParent->IsCreatedEx() || (IsCreatedByDDFactory() && riid == IID_IDirect3DTexture2))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Query Not Implemented for " << riid << " from " << GetWrapperType(DirectXVersion));

				return E_NOINTERFACE;
			}

			if (!(surfaceDesc2.ddsCaps.dwCaps & (DDSCAPS_TEXTURE | DDSCAPS_OFFSCREENPLAIN)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Querying for " << riid << " from a non-supported surface: " << surfaceDesc2);

				return E_NOINTERFACE;
			}

			DxVersion = GetGUIDVersion(riid);

			m_IDirect3DTextureX* InterfaceX = nullptr;

			if (!attached3DTexture)
			{
				attached3DTexture = new m_IDirect3DTextureX(DxVersion, this, DirectXVersion);
			}
			else
			{
				attached3DTexture->AddRef(DxVersion);	// No need to add a ref when creating a texture because it is already added when creating the texture
			}

			if (surface.Surface)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: marking a surface as a texture when it has already created the Direct3D9 surface!");

				ReleaseD9Surface(true, false, false);

				CreateD9Surface();
			}

			InterfaceX = attached3DTexture;

			*ppvObj = InterfaceX->GetWrapperInterfaceX(DxVersion);

			return DD_OK;
		}
	}

	HRESULT hr = ProxyQueryInterface(ProxyInterface, riid, ppvObj, GetWrapperType(DirectXVersion));

	if (IsD3DDevice && SUCCEEDED(hr))
	{
		if (DirectXVersion == 1)
		{
			*ppvObj = ProxyAddressLookupTableDdraw.FindAddress<m_IDirect3DDevice>(*ppvObj);
		}
		else if (DirectXVersion == 2)
		{
			*ppvObj = ProxyAddressLookupTableDdraw.FindAddress<m_IDirect3DDevice2>(*ppvObj);
		}
		else if (DirectXVersion == 3 || DirectXVersion == 4)
		{
			*ppvObj = ProxyAddressLookupTableDdraw.FindAddress<m_IDirect3DDevice3>(*ppvObj);
		}
		else
		{
			*ppvObj = ProxyAddressLookupTableDdraw.FindAddress<m_IDirect3DDevice7>(*ppvObj);
		}
	}

	return hr;
}

ULONG m_IDirectDrawSurfaceX::AddRef(DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") v" << DirectXVersion;

	if (Config.Dd7to9)
	{
		ScopedAtomicFlagSet ScopeGuard(RefCountLock);

		DirectXVersion = IsCreatedByDDFactory() ? 1 : DirectXVersion;

		switch (DirectXVersion)
		{
		case 1:
			return ++RefCount1;
		case 2:
			return ++RefCount2;
		case 3:
			return ++RefCount3;
		case 4:
			return ++RefCount4;
		case 7:
			return ++RefCount7;
		default:
			LOG_LIMIT(100, __FUNCTION__ << " Error: wrapper interface version not found: " << DirectXVersion);
			return 0;
		}
	}

	return ProxyInterface->AddRef();
}

ULONG m_IDirectDrawSurfaceX::Release(DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ") v" << DirectXVersion;

	if (Config.Dd7to9)
	{
		if (RefCount1 + RefCount2 + RefCount3 + RefCount4 + RefCount7 == 0)
		{
			return 0;
		}

		ULONG ref, TotalRefCount;
		{
			ScopedAtomicFlagSet ScopeGuard(RefCountLock);

			DirectXVersion = IsCreatedByDDFactory() ? 1 : DirectXVersion;

			switch (DirectXVersion)
			{
			case 1:
				ref = RefCount1 ? --RefCount1 : 0;
				break;
			case 2:
				ref = RefCount2 ? --RefCount2 : 0;
				break;
			case 3:
				ref = RefCount3 ? --RefCount3 : 0;
				break;
			case 4:
				ref = RefCount4 ? --RefCount4 : 0;
				break;
			case 7:
				ref = RefCount7 ? --RefCount7 : 0;
				break;
			default:
				LOG_LIMIT(100, __FUNCTION__ << " Error: wrapper interface version not found: " << DirectXVersion);
				ref = 0;
			}

			TotalRefCount =
				AtomicRead(RefCount1) +
				AtomicRead(RefCount2) +
				AtomicRead(RefCount3) +
				AtomicRead(RefCount4) +
				AtomicRead(RefCount7);
		}

		if (TotalRefCount == 0)
		{
			if (CanSurfaceBeDeleted())
			{
				// Handle cases where games use surface addresses after the surface is released (Final Liberation: Warhammer Epic 40,000)
				if (IsSurfaceBusy())
				{
					Logging::Log() << __FUNCTION__ << " Warning: surface still in use! Locked: " << IsSurfaceLocked() << " DC: " << IsSurfaceInDC() << " Blt: " << IsSurfaceBlitting();
					ReleaseD9AuxiliarySurfaces(false);
					ReleaseDirectDrawResources();
					if (ddrawParent)
					{
						ddrawParent->AddReleasedSurface(this);
					}
				}
				else
				{
					delete this;
				}
			}
		}

		return ref;
	}

	ULONG ref = ProxyInterface->Release();

	if (ref == 0)
	{
		delete this;
	}

	return ref;
}

// ******************************
// AddressLookupTable functions
// ******************************
void m_IDirectDrawSurfaceX::DeleteMe()
{
	RefCount1 = 1;
	RefCount2 = 0;
	RefCount3 = 0;
	RefCount4 = 0;
	RefCount7 = 0;
	Release(1);
}

// ******************************
// IDirectDrawSurface v1 functions
// ******************************

HRESULT m_IDirectDrawSurfaceX::AddAttachedSurface(LPDIRECTDRAWSURFACE7 lpDDSurface, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDSurface)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		m_IDirectDrawSurfaceX *lpAttachedSurfaceX = nullptr;

		lpDDSurface->QueryInterface(IID_GetInterfaceX, (LPVOID*)&lpAttachedSurfaceX);

		if (lpAttachedSurfaceX == this)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: cannot attach self");
			return DDERR_CANNOTATTACHSURFACE;
		}

		if (!ddrawParent->DoesSurfaceExist(lpAttachedSurfaceX))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid surface!");
			return DDERR_INVALIDPARAMS;
		}

		if (DoesAttachedSurfaceExist(lpAttachedSurfaceX))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: attached surface already exists");
			return DDERR_SURFACEALREADYATTACHED;
		}

		if (lpAttachedSurfaceX->IsDepthStencil() && GetAttachedDepthStencil())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: zbuffer surface already exists");
			return DDERR_CANNOTATTACHSURFACE;
		}

		DWORD AttachedSurfaceCaps = lpAttachedSurfaceX->GetSurfaceCaps().dwCaps;
		if (!(((AttachedSurfaceCaps & DDSCAPS_BACKBUFFER) && (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_FRONTBUFFER)) ||
			((AttachedSurfaceCaps & DDSCAPS_FRONTBUFFER) && (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_BACKBUFFER)) ||
			((AttachedSurfaceCaps & DDSCAPS_MIPMAP) && (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_MIPMAP)) ||
			(AttachedSurfaceCaps & DDSCAPS_ZBUFFER)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: cannot attach surface with this method. dwCaps: " << lpAttachedSurfaceX->GetSurfaceCaps());
			return DDERR_CANNOTATTACHSURFACE;
		}

		// Check for MipMaps
		if (AttachedSurfaceCaps & DDSCAPS_MIPMAP)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Attaching a MipMap not Implemented.");
			return DDERR_CANNOTATTACHSURFACE;
		}

		// Update attached stencil surface
		if (lpAttachedSurfaceX->IsDepthStencil())
		{
			UpdateAttachedDepthStencil(lpAttachedSurfaceX);
		}

		AddAttachedSurfaceToMap(lpAttachedSurfaceX, true, DirectXVersion, 1);

		return DD_OK;
	}

	if (lpDDSurface)
	{
		lpDDSurface->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDSurface);
	}

	return ProxyInterface->AddAttachedSurface(lpDDSurface);
}

HRESULT m_IDirectDrawSurfaceX::AddOverlayDirtyRect(LPRECT lpRect)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// This method is not currently implemented in any interface.

		LOG_LIMIT(100, __FUNCTION__ << " Error: Not Implemented");
		return DDERR_UNSUPPORTED;
	}

	return ProxyInterface->AddOverlayDirtyRect(lpRect);
}

HRESULT m_IDirectDrawSurfaceX::Blt(LPRECT lpDestRect, LPDIRECTDRAWSURFACE7 lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwFlags, LPDDBLTFX lpDDBltFx, DWORD MipMapLevel, bool SyncSurfaces, bool PresentBlt)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")" <<
		" DestRect = " << lpDestRect <<
		" SrcSurface = " << lpDDSrcSurface <<
		" SrcRect = " << lpSrcRect <<
		" Flags = " << Logging::hex(dwFlags) <<
		" BltFX = " << lpDDBltFx <<
		" MipMapLevel = " << MipMapLevel <<
		" SyncSurfaces = " << SyncSurfaces <<
		" PresentBlt = " << PresentBlt;

	// Validate the source surface wrapper before using it.
	if (lpDDSrcSurface &&
		!ProxyAddressLookupTableDdraw.IsValidWrapperAddress((m_IDirectDrawSurface*)lpDDSrcSurface))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not find source surface! " << lpDDSrcSurface);
		return DDERR_INVALIDPARAMS;
	}

	// Use the D3D9 implementation when DirectDraw 7 is being translated.
	if (Config.Dd7to9)
	{
		// -------------------------------------------------------------------------
		// Validate D3D9 Blt parameters.
		// -------------------------------------------------------------------------

		// Alpha Blt operations are not currently implemented.
		const DWORD AlphaFlags =
			dwFlags & (
				DDBLT_ALPHADEST |
				DDBLT_ALPHADESTCONSTOVERRIDE |
				DDBLT_ALPHADESTNEG |
				DDBLT_ALPHADESTSURFACEOVERRIDE |
				DDBLT_ALPHASRC |
				DDBLT_ALPHASRCCONSTOVERRIDE |
				DDBLT_ALPHASRCNEG |
				DDBLT_ALPHASRCSURFACEOVERRIDE);

		if (AlphaFlags)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: alpha flags not implemented: " << AlphaFlags);
			return DDERR_NOALPHAHW;
		}

		// Z-buffer Blt operations are not currently supported.
		if (dwFlags & (
			DDBLT_ZBUFFER |
			DDBLT_ZBUFFERDESTCONSTOVERRIDE |
			DDBLT_ZBUFFERDESTOVERRIDE |
			DDBLT_ZBUFFERSRCCONSTOVERRIDE |
			DDBLT_ZBUFFERSRCOVERRIDE))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: zbuffer values not implemented!");
			return DDERR_UNSUPPORTED;
		}

		// DDBLT_DDROPS is reserved for ROPs that DirectDraw does not currently define.
		if (dwFlags & DDBLT_DDROPS)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: DDROP values not implemented!");
			return DDERR_NODDROPSHW;
		}

		// These operations require a valid DDBLTFX structure.
		const bool RequiresFxStruct =
			(dwFlags & (
				DDBLT_DDFX |
				DDBLT_COLORFILL |
				DDBLT_DEPTHFILL |
				DDBLT_KEYDESTOVERRIDE |
				DDBLT_KEYSRCOVERRIDE |
				DDBLT_ROP |
				DDBLT_ROTATIONANGLE)) != 0;

		if (RequiresFxStruct && !lpDDBltFx)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: DDBLTFX structure not found!");
			return DDERR_INVALIDPARAMS;
		}

		if (RequiresFxStruct && lpDDBltFx->dwSize != sizeof(DDBLTFX))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: DDBLTFX structure is not initialized to the correct size: " << lpDDBltFx->dwSize);
			return DDERR_INVALIDPARAMS;
		}

		// Rotation is not currently implemented.
		// TODO: Add support for 90, 180 and 270 degree rotation if needed.
		if ((dwFlags & DDBLT_ROTATIONANGLE) ||
			((dwFlags & DDBLT_DDFX) &&
				(lpDDBltFx->dwDDFX & (
					DDBLTFX_ROTATE90 |
					DDBLTFX_ROTATE180 |
					DDBLTFX_ROTATE270))))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Rotation operations Not Implemented: " <<
				Logging::hex(lpDDBltFx->dwDDFX & (
					DDBLTFX_ROTATE90 |
					DDBLTFX_ROTATE180 |
					DDBLTFX_ROTATE270)));

			return DDERR_NOROTATIONHW;
		}

		// Only the ROPs that can be implemented by the D3D9 path are supported.
		if ((dwFlags & DDBLT_ROP) &&
			lpDDBltFx->dwROP != SRCCOPY &&
			lpDDBltFx->dwROP != BLACKNESS &&
			lpDDBltFx->dwROP != WHITENESS)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Raster operation Not Implemented " << Logging::hex(lpDDBltFx->dwROP));

			return DDERR_UNSUPPORTED;
		}

		// DDBLT_WAIT requests a synchronous Blt. DDBLT_DONOTWAIT takes precedence.
		const bool BltWait =
			(dwFlags & DDBLT_WAIT) &&
			!(dwFlags & DDBLT_DONOTWAIT);

		// Request vsync when the Blt specifies DDBLTFX_NOTEARING.
		const bool SetVsync =
			(dwFlags & DDBLT_DDFX) &&
			(lpDDBltFx->dwDDFX & DDBLTFX_NOTEARING);

		// Remember whether this destination rectangle represents a scene that
		// should be skipped when presenting.
		const bool IsSkipScene =
			lpDestRect ? CheckRectforSkipScene(*lpDestRect) : false;

		// DDBLT_ASYNC is intentionally ignored. The current implementation
		// does not perform asynchronous Blts when called from multiple threads.

		// -------------------------------------------------------------------------
		// Resolve source surface and mipmap level.
		// -------------------------------------------------------------------------

		DWORD SrcMipMapLevel = 0;

		if (lpDDSrcSurface)
		{
			lpDDSrcSurface->QueryInterface(IID_GetMipMapLevel, (LPVOID*)&SrcMipMapLevel);
		}

		m_IDirectDrawSurfaceX* lpDDSrcSurfaceX = nullptr;

		if (lpDDSrcSurface)
		{
			lpDDSrcSurface->QueryInterface(IID_GetInterfaceX, (LPVOID*)&lpDDSrcSurfaceX);

			if (!lpDDSrcSurfaceX)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not get surfaceX!");
				return DDERR_INVALIDPARAMS;
			}
		}
		else
		{
			lpDDSrcSurfaceX = this;
		}

		// -------------------------------------------------------------------------
		// Normalize empty source/destination rectangles.
		// -------------------------------------------------------------------------

		RECT SrcRect = {};
		RECT DestRect = {};

		if (lpSrcRect &&
			lpSrcRect->left == 0 &&
			lpSrcRect->right == 0 &&
			lpSrcRect->top == 0 &&
			lpSrcRect->bottom == 0 &&
			lpDestRect)
		{
			SrcRect = {
				0,
				0,
				lpDestRect->right - lpDestRect->left,
				lpDestRect->bottom - lpDestRect->top
			};

			lpSrcRect = &SrcRect;
		}

		if (lpDestRect &&
			lpDestRect->left == 0 &&
			lpDestRect->right == 0 &&
			lpDestRect->top == 0 &&
			lpDestRect->bottom == 0 &&
			lpSrcRect)
		{
			DestRect = {
				0,
				0,
				lpSrcRect->right - lpSrcRect->left,
				lpSrcRect->bottom - lpSrcRect->top
			};

			lpDestRect = &DestRect;
		}

		// -------------------------------------------------------------------------
		// Prepare the destination and source surfaces.
		// -------------------------------------------------------------------------

		CheckCreateInterface(this, __FUNCTION__, true, true, true);

		if (lpDDSrcSurfaceX != this)
		{
			CheckCreateInterface(lpDDSrcSurfaceX, __FUNCTION__, true, true, true);
		}

		// Ignore certain screen clears when not in exclusive mode.
		// DirectDraw primary clears are logical only in this situation.
		if ((dwFlags & DDBLT_COLORFILL) &&
			IsPrimarySurface() &&
			surface.IsUsingWindowedMode &&
			surface.HasData)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Warning: Skipping primary surface clear: " << lpDestRect);

			return DD_OK;
		}

		// -------------------------------------------------------------------------
		// Handle depth/stencil surfaces.
		// -------------------------------------------------------------------------

		if (IsDepthStencil())
		{
			if (dwFlags & DDBLT_COLORFILL)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: ColorFill set on a depth buffer!");
			}

			return CopyZBuffer(lpDDSrcSurfaceX, lpSrcRect, lpDestRect, (dwFlags & DDBLT_DEPTHFILL), lpDDBltFx ? lpDDBltFx->dwFillDepth : 0);
		}

		if (dwFlags & DDBLT_DEPTHFILL)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: DepthFill set on a non-depth buffer!");
		}

		// -------------------------------------------------------------------------
		// Prepare presentation.
		// -------------------------------------------------------------------------

		if (PresentBlt)
		{
			BeginWritePresent(IsSkipScene);
		}

		// -------------------------------------------------------------------------
		// Wait for surfaces to become available.
		// -------------------------------------------------------------------------

		if (BltWait)
		{
			const DWORD BeginTime = timeGetTime();

			while (IsLockedFromOtherThread(MipMapLevel) ||
				lpDDSrcSurfaceX->IsLockedFromOtherThread(SrcMipMapLevel))
			{
				Utils::BusyWaitYield((DWORD)-1);

				if ((timeGetTime() - BeginTime) >= SurfaceWaitTimeoutMS)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: wait time exceeded!");
					break;
				}
			}
		}

#ifdef ENABLE_PROFILING
		auto startTime = std::chrono::high_resolution_clock::now();
		bool CopySurfaceFlag = false;
#endif

		HRESULT hr = DD_OK;

		// -------------------------------------------------------------------------
		// Perform the Blt while holding both surface locks.
		// -------------------------------------------------------------------------

		do
		{
			CRITICAL_SECTION* cs[2] = {
				GetCriticalSection(),
				lpDDSrcSurfaceX->GetCriticalSection()
			};

			ScopedCriticalSection ThreadLock(cs[0]);
			ScopedCriticalSection ThreadLockSrc(cs[1], cs[0] != cs[1]);

			ScopedFlagSet AutoSet(IsInBlt);
			ScopedFlagSet AutoSetSrc(lpDDSrcSurfaceX->IsInBlt);

			// The interfaces may have changed while waiting for the critical
			// sections, so verify them again before accessing the surfaces.
			CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

			if (lpDDSrcSurfaceX != this)
			{
				CheckOnlyInterfaceSafty(lpDDSrcSurfaceX, __FUNCTION__, false);
			}

			// Update the surface write state before modifying the destination.
			if (surface.SurfaceWrites)
			{
				ComputeSurfaceWrites();
			}

			do
			{
				// -------------------------------------------------------------
				// Color fill.
				// -------------------------------------------------------------

				if (dwFlags & DDBLT_COLORFILL)
				{
					hr = ColorFill(lpDestRect, lpDDBltFx->dwFillColor, MipMapLevel, true);
					break;
				}

				// -------------------------------------------------------------
				// Raster operations.
				// -------------------------------------------------------------

				if (dwFlags & DDBLT_ROP)
				{
					if (lpDDBltFx->dwROP == SRCCOPY)
					{
						// SRCCOPY is the normal surface copy operation.
					}
					else if (lpDDBltFx->dwROP == BLACKNESS)
					{
						hr = ColorFill(lpDestRect, 0x00000000, MipMapLevel, true);
						break;
					}
					else if (lpDDBltFx->dwROP == WHITENESS)
					{
						hr = ColorFill(lpDestRect, 0xFFFFFFFF, MipMapLevel, true);
						break;
					}
					else
					{
						// This should already have been rejected above, but
						// retain the warning as a safeguard.
						LOG_LIMIT(100, __FUNCTION__ << " Warning: Unknown ROP: " << Logging::hex(lpDDBltFx->dwROP));
					}
				}

				// -------------------------------------------------------------
				// Determine CopySurface options.
				// -------------------------------------------------------------

				DWORD CopyFlags =
					(dwFlags & (DDBLT_KEYDESTOVERRIDE | DDBLT_KEYSRCOVERRIDE | DDBLT_KEYDEST | DDBLT_KEYSRC)
						? BLT_COLORKEY
						: 0) |
					((dwFlags & DDBLT_DDFX) && (lpDDBltFx->dwDDFX & DDBLTFX_MIRRORLEFTRIGHT)
						? BLT_MIRRORLEFTRIGHT
						: 0) |
					((dwFlags & DDBLT_DDFX) && (lpDDBltFx->dwDDFX & DDBLTFX_MIRRORUPDOWN)
						? BLT_MIRRORUPDOWN
						: 0);

				// -------------------------------------------------------------
				// Determine the color key.
				// -------------------------------------------------------------

				DWORD ColorKey = 0;

				if (dwFlags & DDBLT_KEYDESTOVERRIDE)
				{
					// ToDo: Does this color key need to be converted to source format?
					ColorKey = lpDDBltFx->ddckDestColorkey.dwColorSpaceLowValue;
				}
				else if (dwFlags & DDBLT_KEYSRCOVERRIDE)
				{
					ColorKey = lpDDBltFx->ddckSrcColorkey.dwColorSpaceLowValue;
				}
				else if ((dwFlags & DDBLT_KEYDEST) &&
					(surfaceDesc2.dwFlags & DDSD_CKDESTBLT))
				{
					// ToDo: Does this color key need to be converted to source format?
					ColorKey = surfaceDesc2.ddckCKDestBlt.dwColorSpaceLowValue;
				}
				else if ((dwFlags & DDBLT_KEYSRC) &&
					(lpDDSrcSurfaceX->surfaceDesc2.dwFlags & DDSD_CKSRCBLT))
				{
					ColorKey = lpDDSrcSurfaceX->surfaceDesc2.ddckCKSrcBlt.dwColorSpaceLowValue;
				}
				else if (dwFlags & (DDBLT_KEYDEST | DDBLT_KEYSRC))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: color key not found!");

					hr = DDERR_INVALIDPARAMS;
					break;
				}

				// ARITHSTRETCHY requests filtering during the stretch.
				const D3DTEXTUREFILTERTYPE Filter =
					((dwFlags & DDBLT_DDFX) && (lpDDBltFx->dwDDFX & DDBLTFX_ARITHSTRETCHY))
					? D3DTEXF_LINEAR
					: D3DTEXF_NONE;

				hr = CopySurface(lpDDSrcSurfaceX, lpSrcRect, lpDestRect, Filter, ColorKey, CopyFlags, SrcMipMapLevel, MipMapLevel);

#ifdef ENABLE_PROFILING
				CopySurfaceFlag = true;
#endif

			} while (false);

			// Keep the surface contents synchronized when requested.
			if (SUCCEEDED(hr))
			{
				EndWriteSyncSurfaces(lpDestRect, MipMapLevel, SyncSurfaces);
			}

		} while (false);

		// -------------------------------------------------------------------------
		// Handle invalid rectangles.
		// -------------------------------------------------------------------------

		if (hr == DDERR_INVALIDRECT)
		{
			const bool ValidSrcRect =
				!lpSrcRect ||
				(lpSrcRect->left < lpSrcRect->right &&
					lpSrcRect->top < lpSrcRect->bottom);

			const bool ValidDestRect =
				!lpDestRect ||
				(lpDestRect->left < lpDestRect->right &&
					lpDestRect->top < lpDestRect->bottom);

			// Some games submit invalid rectangles when presenting to a window.
			// Ignore the error in that case rather than failing the Blt.
			if (ShouldPresentToWindow(true) && ValidSrcRect && ValidDestRect)
			{
				PresentBlt = false;
				hr = DD_OK;
			}
			else
			{
				if (lpDDSrcSurface)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpSrcRect << " -> " << lpDestRect);
				}
				else
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpSrcRect);
				}
			}
		}

		// Apply the standard Blt return-value handling.
		hr = LockReturnValue(hr, MipMapLevel, lpDDSrcSurfaceX, SrcMipMapLevel, BltWait);

#ifdef ENABLE_PROFILING
		Logging::Log() << __FUNCTION__ << " (" << lpDDSrcSurfaceX << ") -> (" << this << ")" <<
			(CopySurfaceFlag ? " CopySurface()" : " ColorFill()") <<
			" Type = " << lpDDSrcSurfaceX->surface.Type << " " << lpDDSrcSurfaceX->surface.Pool << " -> " << surface.Type << " " << surface.Pool <<
			" hr = " << (D3DERR)hr <<
			" Timing = " << Logging::GetTimeLapseInUS(startTime);
#endif

		// Present the surface after the write has completed.
		if (SUCCEEDED(hr) && PresentBlt)
		{
			EndWritePresent(lpDestRect, MipMapLevel, SetVsync, IsSkipScene);
		}

		return hr;
	}

	// Use DirectDraw 7 implementation
	if (lpDDSrcSurface)
	{
		lpDDSrcSurface->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDSrcSurface);
	}

	HRESULT hr = ProxyInterface->Blt(lpDestRect, lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);

	// Fix for some games that calculate the rect incorrectly.
	if (hr == DDERR_INVALIDRECT)
	{
		RECT SrcRect, DestRect;

		if (lpSrcRect)
		{
			SrcRect = *lpSrcRect;
			SrcRect.left -= 1;
			SrcRect.bottom -= 1;
			lpSrcRect = &SrcRect;
		}

		if (lpDestRect)
		{
			DestRect = *lpDestRect;
			DestRect.left -= 1;
			DestRect.bottom -= 1;
			lpDestRect = &DestRect;
		}

		hr = ProxyInterface->Blt(lpDestRect, lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::BltBatch(LPDDBLTBATCH lpDDBltBatch, DWORD dwCount, DWORD dwFlags, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lpDDBltBatch || dwCount == 0)
	{
		return lpDDBltBatch ? DD_OK : DDERR_INVALIDPARAMS;
	}

	if (Config.Dd7to9)
	{
		// Check for device interface before doing batch.
		CheckCreateInterface(this, __FUNCTION__, true, true, true);

		HRESULT hr = DD_OK;
		bool IsSkipScene = false;
		bool SetVsync = false;

		// Track the complete destination area of the batch so that the
		// surface can be synchronized and presented only once.
		RECT DestRect = {};
		LPRECT lpDestRect = &DestRect;

		// Present before write if needed.
		BeginWritePresent(IsSkipScene);

		{
			// Prevent Blt() from treating each operation as an independent
			// BltBatch operation.
			ScopedFlagSet AutoSet(IsInBltBatch);

			for (DWORD x = 0; x < dwCount; x++)
			{
				const DDBLTBATCH& BltBatch = lpDDBltBatch[x];

				// Determine whether any Blt in the batch should cause the
				// scene to be skipped during presentation.
				if (BltBatch.lprDest)
				{
					IsSkipScene |= CheckRectforSkipScene(*BltBatch.lprDest);
				}

				// BltBatch operations are performed without waiting.
				// BltBatch itself is responsible for handling the batch.
				hr = Blt(BltBatch.lprDest, (LPDIRECTDRAWSURFACE7)BltBatch.lpDDSSrc, BltBatch.lprSrc, BltBatch.dwFlags | DDBLT_DONOTWAIT, BltBatch.lpDDBltFx, MipMapLevel, false, false);

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: BltBatch failed before the end! " << x << " of " << dwCount << " " << (DDERR)hr);
					break;
				}

				// Build a bounding rectangle for all destination rectangles.
				// If any operation has no destination rectangle, the entire
				// batch must be treated as having no single destination area.
				if (BltBatch.lprDest)
				{
					UnionRectFast(DestRect, *BltBatch.lprDest);
				}
				else
				{
					lpDestRect = nullptr;
				}

				// Present with vsync if any Blt in the batch requested
				// DDBLTFX_NOTEARING.
				if (BltBatch.dwFlags & DDBLT_DDFX)
				{
					SetVsync |=
						BltBatch.lpDDBltFx &&
						(BltBatch.lpDDBltFx->dwDDFX & DDBLTFX_NOTEARING);
				}
			}

			// Keep surface in sync after the entire batch has completed.
			// A zero-sized destination rectangle means there is nothing
			// useful to synchronize.
			if (!lpDestRect || (DestRect.right && DestRect.bottom))
			{
				EndWriteSyncSurfaces(lpDestRect, MipMapLevel, true);
			}
		}

		// Present the completed batch only once.
		if (SUCCEEDED(hr))
		{
			EndWritePresent(lpDestRect, MipMapLevel, SetVsync, IsSkipScene);
		}

		return hr;
	}

	// The native DirectDraw implementation expects real surface interfaces,
	// not dxwrapper surface wrappers.
	std::vector<DDBLTBATCH> DDBltBatch(lpDDBltBatch, lpDDBltBatch + dwCount);

	for (size_t x = 0; x < DDBltBatch.size(); x++)
	{
		if (!DDBltBatch[x].lpDDSSrc)
		{
			continue;
		}

		if (!ProxyAddressLookupTableDdraw.IsValidWrapperAddress((m_IDirectDrawSurface*)DDBltBatch[x].lpDDSSrc))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not find source surface! " << DDBltBatch[x].lpDDSSrc);

			return DDERR_INVALIDPARAMS;
		}

		DDBltBatch[x].lpDDSSrc->QueryInterface(IID_GetRealInterface, (LPVOID*)&DDBltBatch[x].lpDDSSrc);
	}

	return ProxyInterface->BltBatch(DDBltBatch.data(), dwCount, dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::BltFast(DWORD dwX, DWORD dwY, LPDIRECTDRAWSURFACE7 lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwFlags, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	// Check if source surface exists.
	if (lpDDSrcSurface &&
		!ProxyAddressLookupTableDdraw.IsValidWrapperAddress(
			(m_IDirectDrawSurface*)lpDDSrcSurface))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not find source surface! " << lpDDSrcSurface);
		return DDERR_INVALIDPARAMS;
	}

	if (Config.Dd7to9)
	{
		// NOTE: If you call IDirectDrawSurface7::BltFast on a surface
		// with an attached clipper, it returns DDERR_UNSUPPORTED.
		if (attachedClipper)
		{
			return DDERR_UNSUPPORTED;
		}

		// Convert BltFast flags into the equivalent Blt flags.
		DWORD BltFlags = DDBLT_ASYNC;

		if (dwFlags & DDBLTFAST_SRCCOLORKEY)
		{
			BltFlags |= DDBLT_KEYSRC;
		}

		if (dwFlags & DDBLTFAST_DESTCOLORKEY)
		{
			BltFlags |= DDBLT_KEYDEST;
		}

		if (dwFlags & DDBLTFAST_WAIT)
		{
			BltFlags |= DDBLT_WAIT;
		}

		// Get the source surface wrapper.
		m_IDirectDrawSurfaceX* lpDDSrcSurfaceX = nullptr;

		if (lpDDSrcSurface)
		{
			lpDDSrcSurface->QueryInterface(IID_GetInterfaceX, (LPVOID*)&lpDDSrcSurfaceX);

			if (!lpDDSrcSurfaceX)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not get surfaceX!");
				return DDERR_GENERIC;
			}
		}
		else
		{
			// A null source surface means the operation is on this surface.
			lpDDSrcSurfaceX = this;
		}

		// Resolve the source rectangle. CheckCoordinates() also handles
		// the case where lpSrcRect is null.
		RECT SrcRect = {};

		if (!lpDDSrcSurfaceX->CheckCoordinates(SrcRect, lpSrcRect, nullptr))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: Invalid rect: " << lpSrcRect);
		}

		// BltFast specifies the destination using X/Y coordinates rather
		// than a destination rectangle.
		RECT DestRect = {
			(LONG)dwX,
			(LONG)dwY,
			SrcRect.right - SrcRect.left + (LONG)dwX,
			SrcRect.bottom - SrcRect.top + (LONG)dwY
		};

		LPRECT lpDestRect = &DestRect;

		// A null source rectangle and zero destination coordinates represent
		// the entire surface without an explicit destination rectangle.
		if (!lpSrcRect && !dwX && !dwY)
		{
			lpDestRect = nullptr;
		}

		// BltFast is implemented using the normal Blt path.
		return Blt(lpDestRect, lpDDSrcSurface, lpSrcRect, BltFlags, nullptr, MipMapLevel);
	}

	// The native DirectDraw implementation expects the real source surface.
	if (lpDDSrcSurface)
	{
		lpDDSrcSurface->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDSrcSurface);
	}

	HRESULT hr = ProxyInterface->BltFast(dwX, dwY, lpDDSrcSurface, lpSrcRect, dwFlags);

	// Fix for some games that calculate the rect incorrectly.
	if (lpSrcRect && hr == DDERR_INVALIDRECT)
	{
		RECT SrcRect = *lpSrcRect;
		SrcRect.left -= 1;
		SrcRect.bottom -= 1;

		hr = ProxyInterface->BltFast(dwX, dwY, lpDDSrcSurface, &SrcRect, dwFlags);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::DeleteAttachedSurface(DWORD dwFlags, LPDIRECTDRAWSURFACE7 lpDDSAttachedSurface)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// dwFlags: Reserved. Must be zero.
		if (!lpDDSAttachedSurface || dwFlags)
		{
			return DDERR_INVALIDPARAMS;
		}

		m_IDirectDrawSurfaceX *lpAttachedSurfaceX = nullptr;

		lpDDSAttachedSurface->QueryInterface(IID_GetInterfaceX, (LPVOID*)&lpAttachedSurfaceX);

		if (!lpAttachedSurfaceX || !DoesAttachedSurfaceExist(lpAttachedSurfaceX))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not find attached surface");
			return DDERR_SURFACENOTATTACHED;
		}

		if (!WasAttachedSurfaceAdded(lpAttachedSurfaceX))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: only surfaces added with AddAttachedSurface can be deleted with this method");
			return DDERR_CANNOTDETACHSURFACE;
		}

		// clear zbuffer
		if (lpAttachedSurfaceX->IsDepthStencil() &&
			(ddrawParent->GetDepthStencilSurface() == lpAttachedSurfaceX || ddrawParent->GetRenderTargetSurface() == this))
		{
			ddrawParent->SetDepthStencilSurface(nullptr);
		}

		RemoveAttachedSurfaceFromMap(lpAttachedSurfaceX);

		lpDDSAttachedSurface->Release();

		return DD_OK;
	}

	if (lpDDSAttachedSurface)
	{
		lpDDSAttachedSurface->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDSAttachedSurface);
	}

	return ProxyInterface->DeleteAttachedSurface(dwFlags, lpDDSAttachedSurface);
}

HRESULT m_IDirectDrawSurfaceX::EnumAttachedSurfaces(LPVOID lpContext, LPDDENUMSURFACESCALLBACK lpEnumSurfacesCallback, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		return EnumAttachedSurfaces2(lpContext, nullptr, lpEnumSurfacesCallback, MipMapLevel, DirectXVersion);
	}

	if (!lpEnumSurfacesCallback)
	{
		return DDERR_INVALIDPARAMS;
	}

	struct EnumSurface
	{
		LPVOID lpContext;
		LPDDENUMSURFACESCALLBACK lpCallback;
		DWORD DirectXVersion;

		static HRESULT CALLBACK ConvertCallback(LPDIRECTDRAWSURFACE lpDDSurface, LPDDSURFACEDESC lpDDSurfaceDesc, LPVOID lpContext)
		{
			EnumSurface *self = (EnumSurface*)lpContext;

			if (lpDDSurface)
			{
				lpDDSurface = (LPDIRECTDRAWSURFACE)ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawSurface7>(lpDDSurface, self->DirectXVersion);
			}

			return self->lpCallback(lpDDSurface, lpDDSurfaceDesc, self->lpContext);
		}
	} CallbackContext = {};
	CallbackContext.lpContext = lpContext;
	CallbackContext.lpCallback = lpEnumSurfacesCallback;
	CallbackContext.DirectXVersion = DirectXVersion;

	return GetProxyInterfaceV3()->EnumAttachedSurfaces(&CallbackContext, EnumSurface::ConvertCallback);
}

HRESULT m_IDirectDrawSurfaceX::EnumAttachedSurfaces2(LPVOID lpContext, LPDDENUMSURFACESCALLBACK7 lpEnumSurfacesCallback7, LPDDENUMSURFACESCALLBACK lpEnumSurfacesCallback, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lpEnumSurfacesCallback7 && !lpEnumSurfacesCallback)
	{
		return DDERR_INVALIDPARAMS;
	}

	struct EnumSurface
	{
		LPVOID lpContext;
		LPDDENUMSURFACESCALLBACK7 lpCallback7;
		LPDDENUMSURFACESCALLBACK lpCallback;
		DWORD DirectXVersion;

		static HRESULT CALLBACK ConvertCallback(LPDIRECTDRAWSURFACE7 lpDDSurface, LPDDSURFACEDESC2 lpDDSurfaceDesc2, LPVOID lpContext)
		{
			EnumSurface* self = (EnumSurface*)lpContext;

			if (!Config.Dd7to9)
			{
				lpDDSurface = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawSurface7>(lpDDSurface, self->DirectXVersion);
			}

			if (self->lpCallback7)
			{
				return self->lpCallback7(lpDDSurface, lpDDSurfaceDesc2, self->lpContext);
			}
			else if (self->lpCallback)
			{
				DDSURFACEDESC Desc = {};
				Desc.dwSize = sizeof(DDSURFACEDESC);
				ConvertSurfaceDesc(Desc, *lpDDSurfaceDesc2);

				return self->lpCallback((LPDIRECTDRAWSURFACE)lpDDSurface, &Desc, self->lpContext);
			}

			return DDENUMRET_OK;
		}
	} CallbackContext = {};
	CallbackContext.lpContext = lpContext;
	CallbackContext.lpCallback7 = lpEnumSurfacesCallback7;
	CallbackContext.lpCallback = lpEnumSurfacesCallback;
	CallbackContext.DirectXVersion = DirectXVersion;

	if (Config.Dd7to9)
	{
		// Handle mipmaps
		if (!MipMaps.empty())
		{
			LPDIRECTDRAWSURFACE7 lpDDAttachedSurface = nullptr;
			if (SUCCEEDED(GetMipMapSubLevel(&lpDDAttachedSurface, MipMapLevel, DirectXVersion)))
			{
				DDSURFACEDESC2 Desc2 = {};
				Desc2.dwSize = sizeof(DDSURFACEDESC2);
				GetSurfaceDesc2(&Desc2, MipMapLevel + 1, DirectXVersion);
				if (EnumSurface::ConvertCallback(lpDDAttachedSurface, &Desc2, &CallbackContext) == DDENUMRET_CANCEL)
				{
					return DD_OK;
				}
			}
		}
		for (const auto& it : AttachedSurfaceMap)
		{
			// This method enumerates all the surfaces attached to a given surface.
			// In a flipping chain of three or more surfaces, only one surface is enumerated because each surface is attached only to the next surface in the flipping chain.
			// In such a configuration, you can call EnumAttachedSurfaces on each successive surface to walk the entire flipping chain.
			// The front buffer should not be returned as attached.
			if (!(it.pSurface->surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_FRONTBUFFER))
			{
				DDSURFACEDESC2 Desc2 = {};
				Desc2.dwSize = sizeof(DDSURFACEDESC2);
				it.pSurface->GetSurfaceDesc2(&Desc2, 0, DirectXVersion);
				LPDIRECTDRAWSURFACE7 lpSurface = (LPDIRECTDRAWSURFACE7)it.pSurface->GetWrapperInterfaceX(DirectXVersion);
				if (EnumSurface::ConvertCallback(lpSurface, &Desc2, &CallbackContext) == DDENUMRET_CANCEL)
				{
					return DD_OK;
				}
			}
		}

		return DD_OK;
	}

	return ProxyInterface->EnumAttachedSurfaces(&CallbackContext, EnumSurface::ConvertCallback);
}

HRESULT m_IDirectDrawSurfaceX::EnumOverlayZOrders(DWORD dwFlags, LPVOID lpContext, LPDDENUMSURFACESCALLBACK lpfnCallback, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		return EnumOverlayZOrders2(dwFlags, lpContext, nullptr, lpfnCallback, DirectXVersion);
	}

	if (!lpfnCallback)
	{
		return DDERR_INVALIDPARAMS;
	}

	struct EnumSurface
	{
		LPVOID lpContext;
		LPDDENUMSURFACESCALLBACK lpCallback;
		DWORD DirectXVersion;

		static HRESULT CALLBACK ConvertCallback(LPDIRECTDRAWSURFACE lpDDSurface, LPDDSURFACEDESC lpDDSurfaceDesc, LPVOID lpContext)
		{
			EnumSurface *self = (EnumSurface*)lpContext;

			if (lpDDSurface)
			{
				lpDDSurface = (LPDIRECTDRAWSURFACE)ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawSurface7>(lpDDSurface, self->DirectXVersion);
			}

			return self->lpCallback(lpDDSurface, lpDDSurfaceDesc, self->lpContext);
		}
	} CallbackContext = {};
	CallbackContext.lpContext = lpContext;
	CallbackContext.lpCallback = lpfnCallback;
	CallbackContext.DirectXVersion = DirectXVersion;

	return GetProxyInterfaceV3()->EnumOverlayZOrders(dwFlags, &CallbackContext, EnumSurface::ConvertCallback);
}

HRESULT m_IDirectDrawSurfaceX::EnumOverlayZOrders2(DWORD dwFlags, LPVOID lpContext, LPDDENUMSURFACESCALLBACK7 lpfnCallback7, LPDDENUMSURFACESCALLBACK lpfnCallback, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lpfnCallback7 && !lpfnCallback)
	{
		return DDERR_INVALIDPARAMS;
	}

	struct EnumSurface
	{
		LPVOID lpContext;
		LPDDENUMSURFACESCALLBACK7 lpCallback7;
		LPDDENUMSURFACESCALLBACK lpCallback;
		DWORD DirectXVersion;

		static HRESULT CALLBACK ConvertCallback(LPDIRECTDRAWSURFACE7 lpDDSurface, LPDDSURFACEDESC2 lpDDSurfaceDesc2, LPVOID lpContext)
		{
			EnumSurface *self = (EnumSurface*)lpContext;

			if (!Config.Dd7to9)
			{
				lpDDSurface = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawSurface7>(lpDDSurface, self->DirectXVersion);
			}

			if (self->lpCallback7)
			{
				return self->lpCallback7(lpDDSurface, lpDDSurfaceDesc2, self->lpContext);
			}
			else if (self->lpCallback)
			{
				DDSURFACEDESC Desc = {};
				Desc.dwSize = sizeof(DDSURFACEDESC);
				ConvertSurfaceDesc(Desc, *lpDDSurfaceDesc2);

				return self->lpCallback((LPDIRECTDRAWSURFACE)lpDDSurface, &Desc, self->lpContext);
			}

			return DDENUMRET_OK;
		}
	} CallbackContext = {};
	CallbackContext.lpContext = lpContext;
	CallbackContext.lpCallback7 = lpfnCallback7;
	CallbackContext.lpCallback = lpfnCallback;
	CallbackContext.DirectXVersion = DirectXVersion;

	if (Config.Dd7to9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Not Implemented");
		return DDERR_UNSUPPORTED;
	}

	return ProxyInterface->EnumOverlayZOrders(dwFlags, &CallbackContext, EnumSurface::ConvertCallback);
}

HRESULT m_IDirectDrawSurfaceX::Flip(LPDIRECTDRAWSURFACE7 lpDDSurfaceTargetOverride, DWORD dwFlags, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")" <<
		" SrcSurface = " << lpDDSurfaceTargetOverride <<
		" Flags = " << Logging::hex(dwFlags) <<
		" Version = " << DirectXVersion;

	if (Config.Dd7to9)
	{
		if ((dwFlags & (DDFLIP_EVEN | DDFLIP_ODD)) == (DDFLIP_EVEN | DDFLIP_ODD))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid flags!");
			return DDERR_INVALIDPARAMS;
		}

		// Flip can be called only for a surface that has the DDSCAPS_FLIP and DDSCAPS_FRONTBUFFER capabilities
		if (!IsFlipSurface())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: This surface cannot be flipped");
			return DDERR_NOTFLIPPABLE;
		}

		if (dwFlags & DDFLIP_STEREO)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Stereo flipping not implemented");
			return DDERR_NOSTEREOHARDWARE;
		}

		if ((dwFlags & (DDFLIP_INTERVAL2 | DDFLIP_INTERVAL3 | DDFLIP_INTERVAL4)) && (surfaceDesc2.ddsCaps.dwCaps2 & DDCAPS2_FLIPINTERVAL))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Interval flipping not implemented");
			return DDERR_UNSUPPORTED;
		}

		if (dwFlags & (DDFLIP_ODD | DDFLIP_EVEN))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Even and odd flipping not implemented");
			return DDERR_UNSUPPORTED;
		}

		const bool FlipWait = (((dwFlags & DDFLIP_WAIT) || DirectXVersion == 7) && (dwFlags & DDFLIP_DONOTWAIT) == 0);

		const bool SetVsync = ((dwFlags & DDFLIP_NOVSYNC) == 0);

		// Check for device interface
		{
			HRESULT c_hr = CheckInterface(__FUNCTION__, true, true, true);
			if (FAILED(c_hr))
			{
				return c_hr;
			}
		}

		// Check if is in scene
		if (Using3D)
		{
			if (ddrawParent->IsInScene())
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: Device is in scene when attempting to flip!");
				return DDERR_GENERIC;
			}
		}

		// Create flip list
		std::vector<m_IDirectDrawSurfaceX*> FlipList;
		{
			HRESULT c_hr = GetFlipList(FlipList, lpDDSurfaceTargetOverride);
			if (FAILED(c_hr))
			{
				return c_hr;
			}
			if (FlipList.size() < 2)
			{
				return DDERR_NOTFLIPPABLE;
			}
		}

		// Present before write if needed
		BeginWritePresent(false);

		// Check if locked from other thread
		if (FlipWait)
		{
			// Lambda function to check if any surface is busy
			auto FlipSurfacesAreLockedFromOtherThread = [&FlipList]() {
				for (m_IDirectDrawSurfaceX*& pSurfaceX : FlipList)
				{
					if (pSurfaceX->IsLockedFromOtherThread(0))
					{
						return true;
					}
				}
				return false; };

			// Wait for locks from other threads
			DWORD beginTime = timeGetTime();
			while (FlipSurfacesAreLockedFromOtherThread())
			{
				Utils::BusyWaitYield((DWORD)-1);

				// Break once timeout has passed
				if ((timeGetTime() - beginTime) >= SurfaceWaitTimeoutMS)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: wait time exceeded!");
					break;
				}
			}
		}

		// Set critical section
		std::deque<ScopedCriticalSection> ThreadLocks;
		{
			// Collect each unique critical section
			std::unordered_set<CRITICAL_SECTION*> CriticalSectionList;
			for (const auto& pSurfaceX : FlipList)
			{
				CriticalSectionList.insert(pSurfaceX->GetCriticalSection());
			}

			// Construct each unique critical section
			for (const auto& cs : CriticalSectionList)
			{
				ThreadLocks.emplace_back(cs);
			}
		}

		// Execute flip
		{
			// Set flip flag
			ScopedFlagSet AutoSet(IsInFlip);

			// Check interface after critical section
			for (m_IDirectDrawSurfaceX*& pSurfaceX : FlipList)
			{
				CheckOnlyInterfaceSafty(pSurfaceX, __FUNCTION__, false);
			}

			// Clear surface before flip if system memory
			if (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY)
			{
				if (FAILED(ColorFill(nullptr, Config.DdrawFlipFillColor, 0)))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not color fill surface.");
				}

				// Keep surface insync
				EndWriteSyncSurfaces(nullptr, 0, true);

				ClearDirtyFlags();
			}

			// Flip surfaces
			for (size_t x = 0; x < FlipList.size() - 1; x++)
			{
				SwapAddresses(&FlipList[x]->surface, &FlipList[x + 1]->surface);
			}

			// If texture is not dirty then mark it as dirty in case the game wrote to the memory directly (eg. Nox)
			if (!surface.IsDirtyFlag)
			{
				// Keep surface insync
				EndWriteSyncSurfaces(nullptr, 0, true);

				// Add dirty rect
				LPDIRECT3DTEXTURE9 displayTexture = Get3DTexture();
				if (displayTexture)
				{
					displayTexture->AddDirtyRect(nullptr);
				}
			}

			// Mark content of surface changed
			for (m_IDirectDrawSurfaceX*& pSurfaceX : FlipList)
			{
				// Expire volitile private data
				pSurfaceX->ExpireVolatilePrivateData(0);

				// Update Uniqueness Value
				pSurfaceX->ChangeUniquenessValue(0);
			}
		}

#ifdef ENABLE_PROFILING
		HRESULT hr = DD_OK;
		Logging::Log() << __FUNCTION__ << " (" << this << ") hr = " << (D3DERR)hr;
#endif

		// Present surface
		EndWritePresent(nullptr, 0, SetVsync, false, true);

		if (IsRenderTarget())
		{
			ddrawParent->SetCurrentRenderTarget();
		}

		return DD_OK;
	}

	if (lpDDSurfaceTargetOverride)
	{
		lpDDSurfaceTargetOverride->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDSurfaceTargetOverride);
	}

	return ProxyInterface->Flip(lpDDSurfaceTargetOverride, dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::GetAttachedSurface(LPDDSCAPS lpDDSCaps, LPDIRECTDRAWSURFACE7 FAR * lplpDDAttachedSurface, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpDDAttachedSurface || !lpDDSCaps)
		{
			return DDERR_INVALIDPARAMS;
		}

		DDSCAPS2 Caps2;
		ConvertCaps(Caps2, *lpDDSCaps);

		return GetAttachedSurface2(&Caps2, lplpDDAttachedSurface, MipMapLevel, DirectXVersion);
	}

	HRESULT hr = GetProxyInterfaceV3()->GetAttachedSurface(lpDDSCaps, (LPDIRECTDRAWSURFACE3*)lplpDDAttachedSurface);

	if (SUCCEEDED(hr) && lplpDDAttachedSurface)
	{
		*lplpDDAttachedSurface = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawSurface7>(*lplpDDAttachedSurface, DirectXVersion);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::GetAttachedSurface2(LPDDSCAPS2 lpDDSCaps2, LPDIRECTDRAWSURFACE7 FAR * lplpDDAttachedSurface, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpDDAttachedSurface || !lpDDSCaps2)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpDDAttachedSurface = nullptr;

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		m_IDirectDrawSurfaceX *lpFoundSurface = nullptr;

		// Check if attached surface exists
		for (const auto& it : AttachedSurfaceMap)
		{
			m_IDirectDrawSurfaceX *lpSurface = it.pSurface;

			if ((lpSurface->GetSurfaceCaps().dwCaps & lpDDSCaps2->dwCaps) == lpDDSCaps2->dwCaps)
			{
				if (lpFoundSurface)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: more than one surface is attached that matches the capabilities requested.");
					return DDERR_GENERIC;
				}

				lpFoundSurface = lpSurface;
			}
		}

		// No attached surface found
		if (!lpFoundSurface)
		{
			const DWORD RequestedCaps = (lpDDSCaps2->dwCaps & ~(DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM)) |
				((lpDDSCaps2->dwCaps2 & DDSCAPS2_MIPMAPSUBLEVEL) ? DDSCAPS_MIPMAP : 0);

			// Handle mipmaps
			if ((RequestedCaps & DDSCAPS_MIPMAP) && (GetSurfaceCaps().dwCaps & RequestedCaps) == RequestedCaps)
			{
				// Normal MipMaps
				if (SUCCEEDED(GetMipMapSubLevel(lplpDDAttachedSurface, MipMapLevel, DirectXVersion)))
				{
					(*lplpDDAttachedSurface)->AddRef();

					return DD_OK;
				}
				// Use dummy mipmap surface to prevent some games from crashing
				DWORD Level = (MipMapLevel & ~DXW_IS_MIPMAP_DUMMY);
				if (Level < GetMaxMipMapLevel(surfaceDesc2.dwWidth, surfaceDesc2.dwHeight) - 1)
				{
					while (MipMaps.size() < Level + 1)
					{
						MIPMAP MipMap;
						MipMaps.push_back(MipMap);
					}

					if (SUCCEEDED(GetMipMapLevelAddr(lplpDDAttachedSurface, MipMaps[Level], DXW_IS_MIPMAP_DUMMY + Level + 1, DirectXVersion)))
					{
						MipMaps[Level].IsDummy = true;

						(*lplpDDAttachedSurface)->AddRef();

						return DD_OK;
					}
				}
				return DDERR_NOTFOUND;
			}

			// Don't log error from non-mipmap created surface (originalDesc2) when querying for a mipmap surface
			if (!(RequestedCaps & DDSCAPS_MIPMAP) || ((originalDesc2.dwFlags & DDSD_MIPMAPCOUNT) || (originalDesc2.ddsCaps.dwCaps & DDSCAPS_MIPMAP)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " (" << this << ")" << " Error: failed to find attached surface that matches the capabilities requested: " << *lpDDSCaps2 <<
					" Attached number of surfaces: " << AttachedSurfaceMap.size() << " MaxMipMapLevel: " << MaxMipMapLevel << " Created surface desc: " << originalDesc2);
			}
			else
			{
				LOG_LIMIT(100, __FUNCTION__ << " (" << this << ")" << " Error: failed to find attached surface that matches the capabilities requested: " << *lpDDSCaps2 <<
					" Attached number of surfaces: " << AttachedSurfaceMap.size() << " Created surface desc: " << originalDesc2);
			}
			return DDERR_NOTFOUND;
		}

		*lplpDDAttachedSurface = (LPDIRECTDRAWSURFACE7)lpFoundSurface->GetWrapperInterfaceX(DirectXVersion);

		(*lplpDDAttachedSurface)->AddRef();

		return DD_OK;
	}

	DDSCAPS2 DDSCaps2;
	
	if (lpDDSCaps2)
	{
		DDSCaps2 = *lpDDSCaps2;

		lpDDSCaps2 = &DDSCaps2;

		if (ProxyDirectXVersion != DirectXVersion)
		{
			DDSCaps2.dwCaps2 = 0;
			DDSCaps2.dwCaps3 = 0;
			DDSCaps2.dwCaps4 = 0;
		}
	}

	HRESULT hr = ProxyInterface->GetAttachedSurface(lpDDSCaps2, lplpDDAttachedSurface);

	if (SUCCEEDED(hr) && lplpDDAttachedSurface)
	{
		*lplpDDAttachedSurface = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawSurface7>(*lplpDDAttachedSurface, DirectXVersion);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::GetBltStatus(DWORD dwFlags, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Check if device interface is lost
		HRESULT c_hr = CheckInterface(__FUNCTION__, true, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		// Inquires whether a blit involving this surface can occur immediately, and returns DD_OK if the blit can be completed.
		if (dwFlags == DDGBS_CANBLT)
		{
			if (IsSurfaceBlitting())
			{
				return DDERR_WASSTILLDRAWING;
			}
			if (IsSurfaceBusy(MipMapLevel))
			{
				return DDERR_SURFACEBUSY;
			}
			return DD_OK;
		}
		// Inquires whether the blit is done, and returns DD_OK if the last blit on this surface has completed.
		else if (dwFlags == DDGBS_ISBLTDONE)
		{
			if (IsSurfaceBlitting())
			{
				return DDERR_WASSTILLDRAWING;
			}
			return DD_OK;
		}

		return DDERR_INVALIDPARAMS;
	}

	return ProxyInterface->GetBltStatus(dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::GetCaps(LPDDSCAPS lpDDSCaps)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDSCaps)
		{
			return DDERR_INVALIDPARAMS;
		}

		DDSCAPS2 Caps2;

		HRESULT hr = GetCaps2(&Caps2);

		// Convert back to DDSCAPS
		if (SUCCEEDED(hr))
		{
			ConvertCaps(*lpDDSCaps, Caps2);
		}

		return hr;
	}

	return GetProxyInterfaceV3()->GetCaps(lpDDSCaps);
}

HRESULT m_IDirectDrawSurfaceX::GetCaps2(LPDDSCAPS2 lpDDSCaps2)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDSCaps2)
		{
			return DDERR_INVALIDPARAMS;
		}

		*lpDDSCaps2 = surfaceDesc2.ddsCaps;

		return DD_OK;
	}

	return ProxyInterface->GetCaps(lpDDSCaps2);
}

HRESULT m_IDirectDrawSurfaceX::GetClipper(LPDIRECTDRAWCLIPPER FAR * lplpDDClipper)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpDDClipper)
		{
			return DDERR_INVALIDPARAMS;
		}

		// No clipper attached
		if (!attachedClipper)
		{
			*lplpDDClipper = nullptr;
			return DDERR_NOCLIPPERATTACHED;
		}

		// Return attached clipper
		*lplpDDClipper = (LPDIRECTDRAWCLIPPER)attachedClipper;

		// Increase ref counter
		(*lplpDDClipper)->AddRef();

		// Success
		return DD_OK;
	}

	HRESULT hr = ProxyInterface->GetClipper(lplpDDClipper);

	if (SUCCEEDED(hr) && lplpDDClipper)
	{
		*lplpDDClipper = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawClipper>(*lplpDDClipper);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::GetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Check index
		if (!lpDDColorKey)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Get color key index
		DWORD dds = 0;
		switch (dwFlags)
		{
		case DDCKEY_DESTBLT:
			dds = DDSD_CKDESTBLT;
			break;
		case DDCKEY_DESTOVERLAY:
			dds = DDSD_CKDESTOVERLAY;
			break;
		case DDCKEY_SRCBLT:
			dds = DDSD_CKSRCBLT;
			break;
		case DDCKEY_SRCOVERLAY:
			dds = DDSD_CKSRCOVERLAY;
			break;
		default:
			return DDERR_INVALIDPARAMS;
		}

		// Check if color key is set
		if (!(surfaceDesc2.dwFlags & dds))
		{
			return DDERR_NOCOLORKEY;
		}

		// Set color key
		switch (dds)
		{
		case DDSD_CKDESTBLT:
			*lpDDColorKey = surfaceDesc2.ddckCKDestBlt;
			break;
		case DDSD_CKDESTOVERLAY:
			*lpDDColorKey = surfaceDesc2.ddckCKDestOverlay;
			break;
		case DDSD_CKSRCBLT:
			*lpDDColorKey = surfaceDesc2.ddckCKSrcBlt;
			break;
		case DDSD_CKSRCOVERLAY:
			*lpDDColorKey = surfaceDesc2.ddckCKSrcOverlay;
			break;
		}

		// Return
		return DD_OK;
	}

	return ProxyInterface->GetColorKey(dwFlags, lpDDColorKey);
}

HRESULT m_IDirectDrawSurfaceX::GetDC(HDC FAR* lphDC, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")" <<
		" lpDC = " << (void*)lphDC <<
		" MipMapLevel = " << MipMapLevel;

	if (Config.Dd7to9)
	{
		if (!lphDC)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lphDC = nullptr;

		// Check for device interface
		CheckCreateInterface(this, __FUNCTION__, true, true, true);

		// MipMap level support
		if (MipMapLevel && (IsUsingEmulation() || DCRequiresEmulation || IsDummyMipMap(MipMapLevel)))
		{
			// Prepare surfaceDesc
			DDSURFACEDESC2 Desc2 = {};
			Desc2.dwSize = sizeof(Desc2);
			GetSurfaceDesc2(&Desc2, MipMapLevel, 7);

			LOG_LIMIT(100, __FUNCTION__ << " Error: Emulated DC not supported from MipMap level: " << MipMapLevel
				<< " UsingEmulation: " << IsUsingEmulation()
				<< " RequiresEmulation: " << DCRequiresEmulation
				<< " DummyMipMap: " << IsDummyMipMap(MipMapLevel)
				<< " surface: " << Desc2
			);
			return DDERR_UNSUPPORTED;
		}

		if (GetDCLevel[MipMapLevel])
		{
			*lphDC = GetDCLevel[MipMapLevel];
			return DD_OK;
		}

		// Present before write if needed
		BeginWritePresent(false);

#ifdef ENABLE_PROFILING
		auto startTime = std::chrono::high_resolution_clock::now();
#endif

		HRESULT hr = DD_OK;

		do {
			ScopedCriticalSection ThreadLock(GetCriticalSection());

			// Check interface after critical section
			CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

			// Compute new surface write
			if (surface.SurfaceWrites)
			{
				ComputeSurfaceWrites();
			}

			// Check if render target should use shadow
			if (ShouldUseShadowSurface(MipMapLevel, true))
			{
				SetRenderTargetShadow();
			}

			if (IsUsingEmulation() || DCRequiresEmulation)
			{
				if (!IsUsingEmulation())
				{
					if (FAILED(CreateDCSurface()))
					{
						hr = DDERR_GENERIC;
						break;
					}

					CopyToEmulatedSurface(nullptr);
				}

				// Set new palette data
				UpdatePaletteData();

				// Read surface from GDI
				if (ShouldReadFromGDI())
				{
					CopyEmulatedSurfaceFromGDI(nullptr);
				}

				// Prepare GameDC
				SetEmulationGameDC();

				*lphDC = surface.emu->GameDC;
			}
			else
			{
				// Get surface
				ScopedGetMipMapContext Dest(this, MipMapLevel);
				if (!Dest.GetSurface())
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not find surface!");
					hr = DDERR_GENERIC;
					break;
				}

				// Get device context
				hr = Dest.GetSurface()->GetDC(lphDC);
				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not get device context!");
					hr = DDERR_GENERIC;
					break;
				}
			}

			// Handle clipper
			if (attachedClipper && attachedClipper->HasClipList())
			{
				HRGN hClipRgn = CreateRectRgn(0, 0, 0, 0);
				if (SUCCEEDED(attachedClipper->GetClipRegion(hClipRgn)))
				{
					SelectClipRgn(*lphDC, hClipRgn);
				}
				DeleteObject(hClipRgn);
			}

			// Set DC level
			GetDCLevel[MipMapLevel] = *lphDC;

		} while (false);

		hr = LockReturnValue(hr, MipMapLevel, nullptr, 0, false);

#ifdef ENABLE_PROFILING
		Logging::Log() << __FUNCTION__ << " (" << this << ")" <<
			" Type = " << surface.Type << " " << surface.Pool <<
			" hr = " << (D3DERR)hr <<
			" Timing = " << Logging::GetTimeLapseInUS(startTime);
#endif

		return hr;
	}

	return ProxyInterface->GetDC(lphDC);
}

HRESULT m_IDirectDrawSurfaceX::GetFlipStatus(DWORD dwFlags, bool CheckOnly)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Handle games that call this from the backbuffer
		if ((surfaceDesc2.ddsCaps.dwCaps & (DDSCAPS_FLIP | DDSCAPS_BACKBUFFER)) == (DDSCAPS_FLIP | DDSCAPS_BACKBUFFER))
		{
			m_IDirectDrawSurfaceX* lpTargetSurface = this;
			do {
				DWORD dwCaps = 0;

				// Loop through each surface
				m_IDirectDrawSurfaceX* lpLastTargetSurface = lpTargetSurface;
				for (const auto& it : lpTargetSurface->AttachedSurfaceMap)
				{
					dwCaps = it.pSurface->GetSurfaceCaps().dwCaps;
					if (dwCaps & DDSCAPS_FLIP)
					{
						lpTargetSurface = it.pSurface;
						break;
					}
				}

				// Stop looping when at end of loop
				if (!lpTargetSurface || lpTargetSurface == this || lpTargetSurface == lpLastTargetSurface)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: Could not find front buffer!");
					return DDERR_INVALIDSURFACETYPE;
				}

				// Stop looping when frontbuffer is found
				if (dwCaps & DDSCAPS_FRONTBUFFER)
				{
					return lpTargetSurface->GetFlipStatus(dwFlags, CheckOnly);
				}
			} while (true);
		}

		// Flip can be called only for a surface that has the DDSCAPS_FLIP and DDSCAPS_FRONTBUFFER capabilities
		if (!IsFlipSurface())
		{
			if (!CheckOnly)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: This surface cannot be flipped: " << surfaceDesc2.ddsCaps);
			}
			return DDERR_INVALIDSURFACETYPE;
		}

		// Check if device interface is lost
		HRESULT c_hr = CheckInterface(__FUNCTION__, true, true, true);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		// Queries whether the surface can flip now. The method returns DD_OK if the flip can be completed.
		if ((dwFlags == DDGFS_CANFLIP))
		{
			// Check if flip is still happening
			if (IsInFlip)
			{
				return DDERR_WASSTILLDRAWING;
			}

			// Create flip list
			std::vector<m_IDirectDrawSurfaceX*> FlipList;
			HRESULT hr = GetFlipList(FlipList, nullptr);

			// Check if there is a backbuffer
			if (FlipList.size() < 2)
			{
				return DDERR_INVALIDSURFACETYPE;
			}

			// Check if surface is busy
			if (IsSurfaceBusy())
			{
				return DDERR_SURFACEBUSY;
			}
			if (FAILED(hr))
			{
				for (const auto& entry : FlipList)
				{
					if (entry->IsSurfaceBusy())
					{
						return DDERR_SURFACEBUSY;
					}
				}
			}
			return DD_OK;
		}
		// Queries whether the flip is done. The method returns DD_OK if the last flip on this surface has completed.
		else if (dwFlags == DDGFS_ISFLIPDONE)
		{
			if (IsInFlip)
			{
				return DDERR_WASSTILLDRAWING;
			}
			return DD_OK;
		}

		return DDERR_INVALIDPARAMS;
	}

	return ProxyInterface->GetFlipStatus(dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::GetOverlayPosition(LPLONG lplX, LPLONG lplY)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Not fully Implemented.");

		if (!lplX || !lplY)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Set lplX and lplY to X, Y of this overlay surface
		*lplX = overlayX;
		*lplY = overlayY;

		return DD_OK;
	}

	return ProxyInterface->GetOverlayPosition(lplX, lplY);
}

HRESULT m_IDirectDrawSurfaceX::GetPalette(LPDIRECTDRAWPALETTE FAR * lplpDDPalette)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpDDPalette)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpDDPalette = nullptr;

		// No palette attached
		if (!attachedPalette)
		{
			return DDERR_NOPALETTEATTACHED;
		}

		// Return attached palette
		*lplpDDPalette = (LPDIRECTDRAWPALETTE)attachedPalette;

		// Increase ref counter
		(*lplpDDPalette)->AddRef();

		// Success
		return DD_OK;
	}

	HRESULT hr = ProxyInterface->GetPalette(lplpDDPalette);

	if (SUCCEEDED(hr) && lplpDDPalette)
	{
		*lplpDDPalette = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDrawPalette>(*lplpDDPalette);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::GetPixelFormat(LPDDPIXELFORMAT lpDDPixelFormat)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDPixelFormat || lpDDPixelFormat->dwSize != sizeof(DDPIXELFORMAT))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid parameters. dwSize: " << ((lpDDPixelFormat) ? lpDDPixelFormat->dwSize : -1));
			return DDERR_INVALIDPARAMS;
		}

		// Update surface description
		UpdateSurfaceDesc();

		// Copy pixel format to lpDDPixelFormat
		*lpDDPixelFormat = surfaceDesc2.ddpfPixelFormat;

		return DD_OK;
	}

	return ProxyInterface->GetPixelFormat(lpDDPixelFormat);
}

HRESULT m_IDirectDrawSurfaceX::GetSurfaceDesc(LPDDSURFACEDESC lpDDSurfaceDesc, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (lpDDSurfaceDesc && lpDDSurfaceDesc->dwSize == sizeof(DDSURFACEDESC2))
		{
			return GetSurfaceDesc2((LPDDSURFACEDESC2)lpDDSurfaceDesc, MipMapLevel, DirectXVersion);
		}

		if (!lpDDSurfaceDesc || lpDDSurfaceDesc->dwSize != sizeof(DDSURFACEDESC))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid parameters. dwSize: " << (lpDDSurfaceDesc ? lpDDSurfaceDesc->dwSize : -1));
			return DDERR_INVALIDPARAMS;
		}

		DDSURFACEDESC2 Desc2 = {};
		Desc2.dwSize = sizeof(DDSURFACEDESC2);

		HRESULT hr = GetSurfaceDesc2(&Desc2, MipMapLevel, DirectXVersion);

		// Convert back to LPDDSURFACEDESC
		if (SUCCEEDED(hr))
		{
			ConvertSurfaceDesc(*lpDDSurfaceDesc, Desc2);
		}

		return hr;
	}

	return GetProxyInterfaceV3()->GetSurfaceDesc(lpDDSurfaceDesc);
}

HRESULT m_IDirectDrawSurfaceX::GetSurfaceDesc2(LPDDSURFACEDESC2 lpDDSurfaceDesc2, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (lpDDSurfaceDesc2 && lpDDSurfaceDesc2->dwSize == sizeof(DDSURFACEDESC))
		{
			return GetSurfaceDesc(reinterpret_cast<LPDDSURFACEDESC>(lpDDSurfaceDesc2), MipMapLevel, DirectXVersion);
		}

		if (!lpDDSurfaceDesc2 || lpDDSurfaceDesc2->dwSize != sizeof(DDSURFACEDESC2))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid parameters. dwSize: " << (lpDDSurfaceDesc2 ? lpDDSurfaceDesc2->dwSize : -1));
			return DDERR_INVALIDPARAMS;
		}

		// Update surfacedesc
		UpdateSurfaceDesc();

		// Copy surfacedesc to lpDDSurfaceDesc2
		*lpDDSurfaceDesc2 = surfaceDesc2;

		// Handle mipmaps
		if (MipMapLevel && MipMaps.size())
		{
			// Remove a couple of flags
			lpDDSurfaceDesc2->dwFlags &= ~(DDSD_LPSURFACE | DDSD_PITCH | DDSD_LINEARSIZE);
			lpDDSurfaceDesc2->lpSurface = nullptr;
			lpDDSurfaceDesc2->lPitch = 0;

			// Handle new v7 flag
			if (DirectXVersion == 7)
			{
				lpDDSurfaceDesc2->ddsCaps.dwCaps2 |= DDSCAPS2_MIPMAPSUBLEVEL;
			}

			// Handle dummy mipmaps
			if (IsDummyMipMap(MipMapLevel))
			{
				DWORD Level = (MipMapLevel & ~DXW_IS_MIPMAP_DUMMY);

				// Get width and height
				DWORD BitCount = surface.BitCount ? surface.BitCount : GetBitCount(lpDDSurfaceDesc2->ddpfPixelFormat);
				DWORD Width = surface.Width ? surface.Width : GetByteAlignedWidth(lpDDSurfaceDesc2->dwWidth, BitCount);
				DWORD Height = surface.Height ? surface.Height : GetByteAlignedWidth(lpDDSurfaceDesc2->dwHeight, BitCount);
				lpDDSurfaceDesc2->dwWidth = max(1, Width >> Level);
				lpDDSurfaceDesc2->dwHeight = max(1, Height >> Level);

				// Mipmap count
				lpDDSurfaceDesc2->dwMipMapCount = 1;
			}
			// Handle normal mipmaps
			else
			{
				// Check for device interface to ensure correct max MipMap level
				CheckInterface(__FUNCTION__, true, true, false);

				// Get width and height
				DWORD Level = min(MipMaps.size(), MipMapLevel) - 1;
				if ((!MipMaps[Level].dwWidth || !MipMaps[Level].dwHeight) && surface.Texture)
				{
					D3DSURFACE_DESC Desc = {};
					surface.Texture->GetLevelDesc(GetD9MipMapLevel(MipMapLevel), &Desc);
					MipMaps[Level].dwWidth = Desc.Width;
					MipMaps[Level].dwHeight = Desc.Height;
				}
				lpDDSurfaceDesc2->dwWidth = MipMaps[Level].dwWidth;
				lpDDSurfaceDesc2->dwHeight = MipMaps[Level].dwHeight;

				// Set pitch
				if (MipMaps[Level].lPitch)
				{
					lpDDSurfaceDesc2->dwFlags |= DDSD_PITCH;
					lpDDSurfaceDesc2->lPitch = MipMaps[Level].lPitch;
				}

				// Mipmap count
				lpDDSurfaceDesc2->dwMipMapCount = MaxMipMapLevel + 1 > MipMapLevel ? MaxMipMapLevel + 1 - MipMapLevel : 1;
			}

			// Set pitch
			if (!(lpDDSurfaceDesc2->dwFlags & DDSD_PITCH))
			{
				DWORD Pitch = ComputePitch(GetDisplayFormat(lpDDSurfaceDesc2->ddpfPixelFormat), lpDDSurfaceDesc2->dwWidth, lpDDSurfaceDesc2->dwHeight);
				if (Pitch)
				{
					lpDDSurfaceDesc2->dwFlags |= DDSD_PITCH;
					lpDDSurfaceDesc2->lPitch = Pitch;
				}
			}
		}
		else if (MipMapLevel)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: MipMap found with no MipMap list!");
		}

		// Set correct flags for textures
		if (ISDXTEX(surface.Format))
		{
			FixTextureFlags(lpDDSurfaceDesc2);
		}

		// Handle managed texture memory type
		if ((lpDDSurfaceDesc2->ddsCaps.dwCaps & DDSCAPS_TEXTURE) && (lpDDSurfaceDesc2->ddsCaps.dwCaps2 & DDSCAPS2_TEXTUREMANAGE))
		{
			lpDDSurfaceDesc2->ddsCaps.dwCaps = (lpDDSurfaceDesc2->ddsCaps.dwCaps & ~(DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM)) | DDSCAPS_SYSTEMMEMORY;
		}

		// Handle 3D zbuffers
		if (IsDepthStencil())
		{
			lpDDSurfaceDesc2->ddsCaps.dwCaps &= ~DDSCAPS_3DDEVICE;
		}

		// Return
		return DD_OK;
	}

	return ProxyInterface->GetSurfaceDesc(lpDDSurfaceDesc2);
}

HRESULT m_IDirectDrawSurfaceX::Initialize(LPDIRECTDRAW lpDD, LPDDSURFACEDESC lpDDSurfaceDesc)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (lpDDSurfaceDesc && lpDDSurfaceDesc->dwSize != sizeof(DDSURFACEDESC))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: Invalid parameters. dwSize: " << ((lpDDSurfaceDesc) ? lpDDSurfaceDesc->dwSize : -1));
		}

		DDSURFACEDESC2 Desc2 = {};
		Desc2.dwSize = sizeof(DDSURFACEDESC2);
		if (lpDDSurfaceDesc)
		{
			ConvertSurfaceDesc(Desc2, *lpDDSurfaceDesc);
		}

		return Initialize2(lpDD, (lpDDSurfaceDesc) ? &Desc2 : nullptr);
	}

	if (lpDD)
	{
		lpDD->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDD);
	}

	return GetProxyInterfaceV3()->Initialize(lpDD, lpDDSurfaceDesc);
}

HRESULT m_IDirectDrawSurfaceX::Initialize2(LPDIRECTDRAW lpDD, LPDDSURFACEDESC2 lpDDSurfaceDesc2)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Because the DirectDrawSurface object is initialized when it is created, this method always returns DDERR_ALREADYINITIALIZED.
		return DDERR_ALREADYINITIALIZED;
	}

	if (lpDD)
	{
		lpDD->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDD);
	}

	return ProxyInterface->Initialize(lpDD, lpDDSurfaceDesc2);
}

HRESULT m_IDirectDrawSurfaceX::IsLost()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!CanSurfaceBeLost())
		{
			return D3D_OK;
		}

		if (IsSurfaceMarkedAsLost())
		{
			return DDERR_SURFACELOST;
		}

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		switch (ddrawParent->TestD3D9CooperativeLevel())
		{
		case D3D_OK:
		case DDERR_NOEXCLUSIVEMODE:
			return DD_OK;
		case D3DERR_DEVICELOST:
		case D3DERR_DEVICENOTRESET:
			MarkSurfaceLost();
			return DDERR_SURFACELOST;
		default:
			return DDERR_WRONGMODE;
		}
	}

	return ProxyInterface->IsLost();
}

HRESULT m_IDirectDrawSurfaceX::Lock(LPRECT lpDestRect, LPDDSURFACEDESC lpDDSurfaceDesc, DWORD dwFlags, HANDLE hEvent, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	// Game using old DirectX, Convert to LPDDSURFACEDESC2
	if (Config.Dd7to9)
	{
		if (!lpDDSurfaceDesc || lpDDSurfaceDesc->dwSize != sizeof(DDSURFACEDESC))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid parameters. dwSize: " << (lpDDSurfaceDesc ? lpDDSurfaceDesc->dwSize : -1));
			return DDERR_INVALIDPARAMS;
		}

		DDSURFACEDESC2 Desc2 = {};
		Desc2.dwSize = sizeof(DDSURFACEDESC2);

		HRESULT hr = Lock2(lpDestRect, &Desc2, dwFlags, hEvent, MipMapLevel, DirectXVersion);

		// Convert back to LPDDSURFACEDESC
		ConvertSurfaceDesc(*lpDDSurfaceDesc, Desc2);

		return hr;
	}

	return GetProxyInterfaceV3()->Lock(lpDestRect, lpDDSurfaceDesc, dwFlags, hEvent);
}

HRESULT m_IDirectDrawSurfaceX::Lock2(LPRECT lpDestRect, LPDDSURFACEDESC2 lpDDSurfaceDesc2, DWORD dwFlags, HANDLE hEvent, DWORD MipMapLevel, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")" <<
		" Rect = " << lpDestRect <<
		" Desc = " << lpDDSurfaceDesc2 <<
		" Flags = " << Logging::hex(dwFlags) <<
		" Event = " << hEvent <<
		" MipMapLevel = " << MipMapLevel <<
		" Version = " << DirectXVersion;

	if (Config.Dd7to9)
	{
		// Check surfaceDesc size
		if (lpDDSurfaceDesc2 && lpDDSurfaceDesc2->dwSize == sizeof(DDSURFACEDESC))
		{
			return Lock(lpDestRect, reinterpret_cast<LPDDSURFACEDESC>(lpDDSurfaceDesc2), dwFlags, hEvent, MipMapLevel, DirectXVersion);
		}

		// Check surfaceDesc
		if (!lpDDSurfaceDesc2 || lpDDSurfaceDesc2->dwSize != sizeof(DDSURFACEDESC2))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid parameters. dwSize: " << (lpDDSurfaceDesc2 ? lpDDSurfaceDesc2->dwSize : -1));
			return DDERR_INVALIDPARAMS;
		}

		// If primary surface and palette surface and created via Lock() then mark as created by lock to emulate surface (eg. Diablo, Wizardry 8, Wizards and Warriors)
		if (ShouldEmulate != SC_FORCE_EMULATED &&
			ddrawParent &&
			!surface.Surface &&
			!surface.Texture &&
			!IsUsingEmulation() &&
			!IsSurfaceTexture() &&
			!IsRenderTarget() &&
			!IsDepthStencil() &&
			surfaceDesc2.dwBackBufferCount == 0 &&
			(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_FLIP) == 0 &&
			((!IsPrimaryOrBackBuffer() && (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) && IsDisplayResolution(surfaceDesc2.dwWidth, surfaceDesc2.dwHeight)) ||
				(IsPrimarySurface() && surfaceDesc2.dwFlags == DDSD_CAPS && ShouldEmulate == SC_NOT_CREATED && ddrawParent->GetDisplayBPP(ddrawParent->GetHMonitor()) == 8)))
		{
			ShouldEmulate = SC_FORCE_EMULATED;
			Logging::Log() << __FUNCTION__ << " Warning: forcing emulation on surface: " << surfaceDesc2;
		}

		// Check for device interface
		{
			HRESULT c_hr = CheckInterface(__FUNCTION__, true, true, true);

			// Prepare surfaceDesc
			GetSurfaceDesc2(lpDDSurfaceDesc2, MipMapLevel, DirectXVersion);
			if (!surface.UsingSurfaceMemory && !IsUsingEmulation())
			{
				lpDDSurfaceDesc2->dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
				lpDDSurfaceDesc2->lpSurface = dummySurface.data();
				lpDDSurfaceDesc2->lPitch = ComputePitch(surface.Format, lpDDSurfaceDesc2->dwWidth, lpDDSurfaceDesc2->dwHeight);
			}
			if (IsUsingEmulation())
			{
				D3DLOCKED_RECT LockedRect = {};
				if (lpDestRect && SUCCEEDED(LockEmulatedSurface(&LockedRect, lpDestRect)))
				{
					lpDDSurfaceDesc2->dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
					lpDDSurfaceDesc2->lpSurface = LockedRect.pBits;
					lpDDSurfaceDesc2->lPitch = LockedRect.Pitch;
				}
				else
				{
					lpDDSurfaceDesc2->dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
					lpDDSurfaceDesc2->lpSurface = surface.emu->pBits;
					lpDDSurfaceDesc2->lPitch = surface.emu->Pitch;
				}
			}
			else if (lpDDSurfaceDesc2->dwFlags & DDSD_LINEARSIZE)
			{
				lpDDSurfaceDesc2->dwFlags &= ~(DDSD_PITCH | DDSD_LINEARSIZE);
				lpDDSurfaceDesc2->dwLinearSize = 0;
			}

			// Clear lpSurface
			if (!surface.UsingSurfaceMemory &&
				(!(lpDDSurfaceDesc2->dwFlags & DDSD_LPSURFACE) || !(lpDDSurfaceDesc2->dwFlags & DDSD_PITCH) ||
					!lpDDSurfaceDesc2->lpSurface || !lpDDSurfaceDesc2->lPitch ||
					(DWORD)lpDDSurfaceDesc2->lPitch > lpDDSurfaceDesc2->dwWidth * 4 + 128))
			{
				lpDDSurfaceDesc2->dwFlags &= ~DDSD_LPSURFACE;
				lpDDSurfaceDesc2->lpSurface = nullptr;
			}

			// Return error for CheckInterface after preparing surfaceDesc
			if (FAILED(c_hr))
			{
				return c_hr;
			}
		}

		// Check if surface is not lockable
		if (surfaceDesc2.ddsCaps.dwCaps2 & DDSCAPS2_NOTUSERLOCKABLE)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: surface is not lockable!");
			return DDERR_CANTLOCKSURFACE;
		}

		// Check for video memory zbuffers
		if ((IsDepthStencil() || (surface.Usage & D3DUSAGE_DEPTHSTENCIL)) && IsD9UsingVideoMemory() && surface.Format != D3DFMT_D16_LOCKABLE)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: locking depth stencil surface is not implemented!");
			return DDERR_UNSUPPORTED;
		}

		LASTLOCK& LastLock = LockedLevel[MipMapLevel];

		// Check for already locked state
		if (!lpDestRect && !LastLock.LockRectList.empty())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: locking surface with NULL rect when surface is already locked!");
			return DDERR_INVALIDRECT;
		}

		// Update rect
		RECT DestRect = {};
		if (!CheckCoordinates(DestRect, lpDestRect, lpDDSurfaceDesc2) || (lpDestRect && (lpDestRect->left < 0 || lpDestRect->top < 0 ||
			lpDestRect->right <= lpDestRect->left || lpDestRect->bottom <= lpDestRect->top ||
			lpDestRect->right >(LONG)lpDDSurfaceDesc2->dwWidth || lpDestRect->bottom >(LONG)lpDDSurfaceDesc2->dwHeight)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpDestRect);
			return DDERR_INVALIDRECT;
		}

		// Handle dummy mipmaps
		if (IsDummyMipMap(MipMapLevel))
		{
			lpDDSurfaceDesc2->dwFlags |= DDSD_LPSURFACE;
			// Add surface size to dummy data address to ensure that each mipmap gets a unique address
			lpDDSurfaceDesc2->lpSurface = dummySurface.data() + (lpDDSurfaceDesc2->dwWidth * lpDDSurfaceDesc2->dwHeight * surface.BitCount);
			if (!(lpDDSurfaceDesc2->dwFlags & DDSD_PITCH))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: no pitch found!");
				return DDERR_GENERIC;
			}
			return DD_OK;
		}

		// Set to indicate that Lock should wait until it can obtain a valid memory pointer before returning.
		const bool LockWait = (((dwFlags & DDLOCK_WAIT) || DirectXVersion == 7) && (dwFlags & DDLOCK_DONOTWAIT) == 0);

		// If using read only and not write only
		dwFlags = (dwFlags & DDLOCK_READONLY) && !(dwFlags & DDLOCK_WRITEONLY) ? dwFlags : (dwFlags & ~(DDLOCK_READONLY | DDLOCK_WRITEONLY));

		// Convert flags to d3d9
		DWORD Flags = (dwFlags & D3DLOCK_READONLY) |
			((dwFlags & D3DLOCK_NOSYSLOCK) ? D3DLOCK_NOSYSLOCK : 0) |
			(!LockWait && !surface.Texture ? D3DLOCK_DONOTWAIT : 0) |
			((dwFlags & DDLOCK_NODIRTYUPDATE) ? D3DLOCK_NO_DIRTY_UPDATE : 0);

		// Check if the scene needs to be presented
		const bool IsSkipScene = (CheckRectforSkipScene(DestRect) || (Flags & D3DLOCK_READONLY));

		// Present before write if needed
		BeginWritePresent(IsSkipScene);

		// Check if locked from other thread
		if (LockWait)
		{
			// Wait for lock from other thread
			DWORD beginTime = timeGetTime();
			while (IsLockedFromOtherThread(MipMapLevel))
			{
				Utils::BusyWaitYield((DWORD)-1);

				// Break once timeout has passed
				if ((timeGetTime() - beginTime) >= SurfaceWaitTimeoutMS)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: wait time exceeded!");
					break;
				}
			}
		}

#ifdef ENABLE_PROFILING
		auto startTime = std::chrono::high_resolution_clock::now();
#endif

		HRESULT hr = DD_OK;

		do {
			ScopedCriticalSection ThreadLock(GetCriticalSection());

			// Check interface after critical section
			CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

			// Compute new surface write
			ComputeSurfaceWrites();

			const bool TooManyWrites = (surface.SurfaceWrites > 2);

			// Check if render target should use shadow (if not too many surface writes)
			if (surface.IsLockable && !Config.DdrawUseShadowSurface && !TooManyWrites)
			{
				// Don't use shadow for Lock()
				// Some games write to surface without locking so we don't want to give them a shadow surface or it could make the shadow surface out of sync
				PrepareRenderTarget();
			}
			else if (ShouldUseShadowSurface(MipMapLevel, TooManyWrites))
			{
				SetRenderTargetShadow();
			}

			// Emulated surface
			D3DLOCKED_RECT LockedRect = {};
			if (IsUsingEmulation())
			{
				// Set locked rect
				if (FAILED(LockEmulatedSurface(&LockedRect, &DestRect)))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock emulated surface!");
					hr = DDERR_GENERIC;
					break;
				}

				// Read surface from GDI
				if (ShouldReadFromGDI())
				{
					CopyEmulatedSurfaceFromGDI(&DestRect);
				}
			}
			// Lock surface
			else if (surface.Surface || surface.Texture)
			{
				// Lock surface
				hr = LockD3d9Surface(&LockedRect, &DestRect, Flags, MipMapLevel);
				if (FAILED(hr))
				{
					if (IsSurfaceLocked(MipMapLevel))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Warning: attempting to lock surface twice!");
						UnLockD3d9Surface(MipMapLevel);
					}
					hr = LockD3d9Surface(&LockedRect, &DestRect, Flags, MipMapLevel);
				}
				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock surface." << (surface.Surface ? " Is Surface." : " Is Texture.") <<
						" Size: " << lpDDSurfaceDesc2->dwWidth << "x" << lpDDSurfaceDesc2->dwHeight << " Format: " << surface.Format << " Flags: " << Logging::hex(Flags) <<
						" HasData: " << surface.HasData << " Locked: " << IsSurfaceLocked(MipMapLevel) << " DC: " << IsSurfaceInDC(MipMapLevel) << " Blt: " << IsSurfaceBlitting() << " hr: " << (D3DERR)hr);
					break;
				}
			}
			else
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not find surface!");
				hr = DDERR_GENERIC;
				break;
			}

			// Check pointer and pitch
			if (!LockedRect.pBits || !LockedRect.Pitch)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get surface address or pitch!");
				hr = DDERR_GENERIC;
				break;
			}

			// Set thread ID
			if (LastLock.LockedWithID && LastLock.LockedWithID != GetCurrentThreadId())
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: surface locked thread ID set! " << LastLock.LockedWithID);
			}
			LastLock.LockedWithID = GetCurrentThreadId();

			// Store locked rect
			if (lpDestRect)
			{
				RECT lRect = { lpDestRect->left, lpDestRect->top, lpDestRect->right, lpDestRect->bottom };
				LastLock.LockRectList.push_back(lRect);
			}

			// Set surfaceDesc
			lpDDSurfaceDesc2->lpSurface = LockedRect.pBits;
			lpDDSurfaceDesc2->dwFlags |= DDSD_LPSURFACE;

			// Pitch for DXT surfaces in DirectDraw is the full surface byte size
			if (!surface.UsingSurfaceMemory || !(surfaceDesc2.dwFlags & DDSD_PITCH))
			{
				LockedRect.Pitch =
					(ISDXTEX(surface.Format) || surface.Format == D3DFMT_YV12 || surface.Format == D3DFMT_NV12) ?
					ComputePitch(surface.Format, lpDDSurfaceDesc2->dwWidth, lpDDSurfaceDesc2->dwHeight) :
					LockedRect.Pitch;
			}
			lpDDSurfaceDesc2->lPitch = LockedRect.Pitch;
			lpDDSurfaceDesc2->dwFlags |= DDSD_PITCH;

			// Set surface pitch
			if (MipMapLevel && MipMaps.size())
			{
				DWORD Level = min(MipMaps.size(), MipMapLevel) - 1;
				if (MipMaps[Level].lPitch && MipMaps[Level].lPitch != LockedRect.Pitch)
				{
					LOG_LIMIT(100, __FUNCTION__ << " (" << this << ")" << " Warning: surface pitch does not match locked pitch! Format: " << surface.Format <<
						" Width: " << lpDDSurfaceDesc2->dwWidth << " Pitch: " << MipMaps[Level].lPitch << "->" << LockedRect.Pitch
						<< " MipMapLevel: " << MipMapLevel);
				}
				MipMaps[Level].lPitch = LockedRect.Pitch;
			}
			else
			{
				if ((surfaceDesc2.dwFlags & DDSD_PITCH) && surfaceDesc2.lPitch != LockedRect.Pitch)
				{
					LOG_LIMIT(100, __FUNCTION__ << " (" << this << ")" << " Warning: surface pitch does not match locked pitch! Format: " << surface.Format <<
						" Width: " << surfaceDesc2.dwWidth << " Pitch: " << surfaceDesc2.lPitch << "->" << LockedRect.Pitch <<
						" Default: " << ComputePitch(surface.Format, surface.Width, surface.BitCount) << " BitCount: " << surface.BitCount);
				}
				surfaceDesc2.lPitch = LockedRect.Pitch;
				surfaceDesc2.dwFlags |= DDSD_PITCH;
			}

			// Set correct flags for textures
			if (ISDXTEX(surface.Format))
			{
				FixTextureFlags(lpDDSurfaceDesc2);
			}

			// Emulate lock
			if (((Config.DdrawEmulateLock && !IsUsingEmulation()) || Config.DdrawFixByteAlignment) && !(Flags & D3DLOCK_READONLY) && MipMapLevel == 0)
			{
				LockEmuLock(lpDestRect, lpDDSurfaceDesc2);
			}

			// Backup last rect before removing scanlines
			LastLock.IsLocked = true;
			LastLock.ReadOnly = (Flags & D3DLOCK_READONLY);
			LastLock.IsSkipScene = IsSkipScene;
			LastLock.Rect = DestRect;
			LastLock.LockedRect.pBits = LockedRect.pBits;
			LastLock.LockedRect.Pitch = LockedRect.Pitch;
			LastLock.MipMapLevel = MipMapLevel;

			// Restore scanlines before returing surface memory
			if (Config.DdrawRemoveScanlines && IsPrimaryOrBackBuffer() && !(Flags & D3DLOCK_READONLY) && MipMapLevel == 0)
			{
				RestoreScanlines(LastLock);
			}

		} while (false);

		hr = LockReturnValue(hr, MipMapLevel, nullptr, 0, LockWait);

#ifdef ENABLE_PROFILING
		Logging::Log() << __FUNCTION__ << " (" << this << ")" <<
			" Type = " << surface.Type << " " << surface.Pool <<
			" hr = " << (D3DERR)hr <<
			" Timing = " << Logging::GetTimeLapseInUS(startTime);
#endif

		return hr;
	}

	return ProxyInterface->Lock(lpDestRect, lpDDSurfaceDesc2, dwFlags, hEvent);
}

HRESULT m_IDirectDrawSurfaceX::ReleaseDC(HDC hDC, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")" <<
		" DC = " << hDC;

	if (Config.Dd7to9)
	{
		// Check for device interface
		CheckCreateInterface(this, __FUNCTION__, true, true, false);

		// Check struct
		if (GetDCLevel.find(MipMapLevel) == GetDCLevel.end())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: DC level struct hasn't been created yet: " << MipMapLevel);
			return DDERR_NOTLOCKED;
		}

		if (!GetDCLevel[MipMapLevel])
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not in DC!");
			return DDERR_GENERIC;
		}

		if (GetDCLevel[MipMapLevel] != hDC)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: HDC doesn't match: " << GetDCLevel[MipMapLevel] << " -> " << hDC);
		}

#ifdef ENABLE_PROFILING
		auto startTime = std::chrono::high_resolution_clock::now();
#endif

		HRESULT hr = DD_OK;

		do {
			ScopedCriticalSection ThreadLock(GetCriticalSection());

			// Check interface after critical section
			CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

			if (IsUsingEmulation() || DCRequiresEmulation)
			{
				if (!IsUsingEmulation())
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: surface not using emulated DC!");
					hr = DDERR_GENERIC;
					break;
				}

				// Restore DC
				UnsetEmulationGameDC();
			}
			else
			{
				// Get surface
				ScopedGetMipMapContext Dest(this, MipMapLevel);
				if (!Dest.GetSurface())
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not find surface!");
					hr = DDERR_GENERIC;
					break;
				}

				// Release device context
				if (FAILED(Dest.GetSurface()->ReleaseDC(hDC)))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to release surface DC!");
					hr = DDERR_GENERIC;
					break;
				}
			}

			// Clear DC level
			GetDCLevel[MipMapLevel] = nullptr;

			// Keep surface insync
			EndWriteSyncSurfaces(nullptr, MipMapLevel, true);

		} while (false);

#ifdef ENABLE_PROFILING
		Logging::Log() << __FUNCTION__ << " (" << this << ") hr = " << (D3DERR)hr << " Timing = " << Logging::GetTimeLapseInUS(startTime);
#endif
		// Present surface
		if (SUCCEEDED(hr))
		{
			EndWritePresent(nullptr, MipMapLevel, false, false);
		}

		return hr;
	}

	return ProxyInterface->ReleaseDC(hDC);
}

HRESULT m_IDirectDrawSurfaceX::Restore()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (ComplexChild)
		{
			if (IsSurfaceMarkedAsLost())
			{
				return DDERR_IMPLICITLYCREATED;
			}
			return DD_OK;
		}

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		// A single call to this method will restore a DirectDrawSurface object's associated implicit surfaces (back buffers, and so on). 

		switch (ddrawParent->TestD3D9CooperativeLevel())
		{
		case D3DERR_DEVICENOTRESET:
			if (FAILED(ddrawParent->ResetD9Device()))
			{
				return DDERR_WRONGMODE;
			}
			[[fallthrough]];
		case D3D_OK:
		case DDERR_NOEXCLUSIVEMODE:
			if (FAILED(CheckInterface(__FUNCTION__, true, true, false)))
			{
				return DDERR_WRONGMODE;
			}
			ClearSurfaceLostFlag();
			return DD_OK;
		case D3DERR_DEVICELOST:
			return DDERR_NOEXCLUSIVEMODE;
		default:
			return DDERR_WRONGMODE;
		}
	}

	return ProxyInterface->Restore();
}

HRESULT m_IDirectDrawSurfaceX::SetClipper(LPDIRECTDRAWCLIPPER lpDDClipper)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDClipper && !attachedClipper)
		{
			return DDERR_NOCLIPPERATTACHED;
		}

		if (lpDDClipper == attachedClipper)
		{
			return DD_OK;
		}

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		// If clipper exists increament ref
		if (lpDDClipper)
		{
			if (!ProxyAddressLookupTableDdraw.IsValidWrapperAddress((m_IDirectDrawClipper*)lpDDClipper))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not find clipper " << lpDDClipper);
				return DDERR_INVALIDPARAMS;
			}

			lpDDClipper->AddRef();
		}

		// Decrement ref count
		if (attachedClipper && ddrawParent->DoesClipperExist(attachedClipper))
		{
			attachedClipper->Release();
		}

		// Set clipper address
		attachedClipper = (m_IDirectDrawClipper*)lpDDClipper;

		return DD_OK;
	}

	if (lpDDClipper)
	{
		lpDDClipper->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDClipper);
	}

	return ProxyInterface->SetClipper(lpDDClipper);
}

HRESULT m_IDirectDrawSurfaceX::SetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Get color key index
		DWORD dds = 0;
		switch (dwFlags & ~DDCKEY_COLORSPACE)
		{
		case DDCKEY_DESTBLT:
			dds = DDSD_CKDESTBLT;
			break;
		case DDCKEY_DESTOVERLAY:
			dds = DDSD_CKDESTOVERLAY;
			break;
		case DDCKEY_SRCBLT:
			dds = DDSD_CKSRCBLT;
			break;
		case DDCKEY_SRCOVERLAY:
			dds = DDSD_CKSRCOVERLAY;
			break;
		default:
			return DDERR_INVALIDPARAMS;
		}

		// Check for color space
		if (lpDDColorKey && (dwFlags & DDCKEY_COLORSPACE) && lpDDColorKey->dwColorSpaceLowValue != lpDDColorKey->dwColorSpaceHighValue)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: color space not supported!");
			return DDERR_NOCOLORKEYHW;
		}

		// Set color key
		if (!lpDDColorKey)
		{
			surfaceDesc2.dwFlags &= ~dds;
		}
		else
		{
			// You must add the flag DDCKEY_COLORSPACE, otherwise DirectDraw will collapse the range to one value
			DDCOLORKEY ColorKey = { lpDDColorKey->dwColorSpaceLowValue, lpDDColorKey->dwColorSpaceLowValue };

			// Set color key
			switch (dds)
			{
			case DDSD_CKDESTBLT:
				surfaceDesc2.ddckCKDestBlt = ColorKey;
				break;
			case DDSD_CKDESTOVERLAY:
				surfaceDesc2.ddckCKDestOverlay = ColorKey;
				break;
			case DDSD_CKSRCBLT:
				if (!(surfaceDesc2.dwFlags & dds) || ColorKey.dwColorSpaceLowValue != surfaceDesc2.ddckCKSrcBlt.dwColorSpaceLowValue)
				{
					ShaderColorKey.IsSet = false;
					surface.IsDrawTextureDirty = true;
				}
				surfaceDesc2.ddckCKSrcBlt = ColorKey;
				break;
			case DDSD_CKSRCOVERLAY:
				surfaceDesc2.ddckCKSrcOverlay = ColorKey;
				break;
			}

			// Set color key flag
			surfaceDesc2.dwFlags |= dds;
		}

		// Return
		return DD_OK;
	}

	return ProxyInterface->SetColorKey(dwFlags, lpDDColorKey);
}

HRESULT m_IDirectDrawSurfaceX::SetOverlayPosition(LONG lX, LONG lY)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Not fully Implemented.");

		// Store the new overlay position
		overlayX = lX;
		overlayY = lY;

		return DD_OK;
	}

	return ProxyInterface->SetOverlayPosition(lX, lY);
}

HRESULT m_IDirectDrawSurfaceX::SetPalette(LPDIRECTDRAWPALETTE lpDDPalette)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDPalette && !attachedPalette)
		{
			return DDERR_NOPALETTEATTACHED;
		}

		if (lpDDPalette == attachedPalette)
		{
			return DD_OK;
		}

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection());

		// If palette exists increament ref
		if (lpDDPalette)
		{
			if (!ddrawParent->DoesPaletteExist((m_IDirectDrawPalette*)lpDDPalette))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not find palette " << lpDDPalette);
				return DDERR_INVALIDPARAMS;
			}

			lpDDPalette->AddRef();

			// Set primary flag
			if (IsPrimarySurface())
			{
				((m_IDirectDrawPalette*)lpDDPalette)->SetPrimary();
			}
		}

		// Decrement ref count
		if (attachedPalette && ddrawParent->DoesPaletteExist(attachedPalette))
		{
			// Remove primary flag
			if (IsPrimarySurface() && attachedPalette != lpDDPalette)
			{
				attachedPalette->RemovePrimary();
			}

			attachedPalette->Release();
		}

		// Set palette address
		attachedPalette = (m_IDirectDrawPalette*)lpDDPalette;

		// Reset data for new palette
		surface.LastPaletteUSN = 0;
		surface.PaletteEntryArray = nullptr;

		// Set new palette data
		UpdatePaletteData();

		return DD_OK;
	}

	if (lpDDPalette)
	{
		lpDDPalette->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDPalette);
	}

	return ProxyInterface->SetPalette(lpDDPalette);
}

HRESULT m_IDirectDrawSurfaceX::Unlock(LPRECT lpRect, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")" <<
		" Rect = " << lpRect <<
		" MipMapLevel = " << MipMapLevel;

	if (Config.Dd7to9)
	{
		// Handle dummy mipmaps
		if (IsDummyMipMap(MipMapLevel))
		{
			return DD_OK;
		}

		// Check for device interface
		CheckCreateInterface(this, __FUNCTION__, true, true, false);

		// Check struct
		if (LockedLevel.find(MipMapLevel) == LockedLevel.end())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: locked level struct hasn't been created yet: " << MipMapLevel);
			return DDERR_NOTLOCKED;
		}

		LASTLOCK& LastLock = LockedLevel[MipMapLevel];

		// Check rect
		if (!lpRect && LastLock.LockRectList.size() > 1)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Rect cannot be NULL when locked with a specific rect!");
			return DDERR_INVALIDRECT;
		}

		// Check stored rect
		if (lpRect && LastLock.LockRectList.size() > 1)
		{
			auto it = std::find_if(LastLock.LockRectList.begin(), LastLock.LockRectList.end(),
				[=](auto Rect) -> bool { return (Rect.left == lpRect->left && Rect.top == lpRect->top && Rect.right == lpRect->right && Rect.bottom == lpRect->bottom); });

			if (it != LastLock.LockRectList.end())
			{
				LastLock.LockRectList.erase(it);

				// Unlock once all rects have been unlocked
				if (!LastLock.LockRectList.empty())
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: multiple locked rects found: " << LastLock.LockRectList.size());
					return DD_OK;
				}
			}
			else
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: Rect does not match locked rect: " << lpRect);
				return DDERR_INVALIDRECT;
			}
		}

#ifdef ENABLE_PROFILING
		auto startTime = std::chrono::high_resolution_clock::now();
#endif

		HRESULT hr = DD_OK;

		do {
			ScopedCriticalSection ThreadLock(GetCriticalSection());

			// Check interface after critical section
			CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

			// Emulate unlock
			if (EmuLock.Locked && MipMapLevel == 0)
			{
				UnlockEmuLock();
			}

			// Remove scanlines before unlocking surface
			if (Config.DdrawRemoveScanlines && IsPrimaryOrBackBuffer() && MipMapLevel == 0)
			{
				RemoveScanlines(LastLock);
			}

			// Fix alpha bit on fail-over alpha surface
			if (surface.IsUsingFailoverSurface && IsSurfaceTexture())
			{
				SetFailoverAlphaBits(LastLock);
			}

			// Emulated surface
			if (IsUsingEmulation())
			{
				// No need to unlock emulated surface
			}
			// Lock surface
			else if (surface.Surface || surface.Texture)
			{
				HRESULT ret = UnLockD3d9Surface(MipMapLevel);
				if (FAILED(ret))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to unlock surface texture." <<
						" Rect = " << lpRect <<
						" MipMapLevel = " << MipMapLevel <<
						" hr = " << (DDERR)ret);
					hr = DDERR_GENERIC;
					break;
				}
			}
			else
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not find surface!");
				hr = DDERR_GENERIC;
				break;
			}

			// Clear memory pointer
			LastLock.LockedRect.pBits = nullptr;

			// Clear vector
			LastLock.LockRectList.clear();

			// Reset locked flag
			LastLock.IsLocked = false;

			// Reset locked thread ID
			if (!IsSurfaceBlitting() && !IsSurfaceLocked(MipMapLevel))
			{
				LastLock.LockedWithID = 0;
			}

			// If surface was changed
			if (!LastLock.ReadOnly)
			{
				// Keep surface insync
				EndWriteSyncSurfaces(&LastLock.Rect, MipMapLevel, true);
			}

		} while (false);

#ifdef ENABLE_PROFILING
		Logging::Log() << __FUNCTION__ << " (" << this << ") hr = " << (D3DERR)hr << " Timing = " << Logging::GetTimeLapseInUS(startTime);
#endif

		// If surface was changed
		if (SUCCEEDED(hr) && !LastLock.ReadOnly)
		{
			// Present surface
			EndWritePresent(&LastLock.Rect, MipMapLevel, false, LastLock.IsSkipScene);
		}

		return hr;
	}

	return ProxyInterface->Unlock(lpRect);
}

HRESULT m_IDirectDrawSurfaceX::UpdateOverlay(LPRECT lpSrcRect, LPDIRECTDRAWSURFACE7 lpDDDestSurface, LPRECT lpDestRect, DWORD dwFlags, LPDDOVERLAYFX lpDDOverlayFx)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Check for overlay flag
		if (!(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_OVERLAY))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Not an overlay surface!");
			return DDERR_NOTAOVERLAYSURFACE;
		}

		// Turns off this overlay.
		if (dwFlags & DDOVER_HIDE)
		{
			SurfaceOverlay.OverlayEnabled = false;
			return DD_OK;
		}

		// Check for required DDOVERLAYFX structure
		bool RequiresFxStruct = (dwFlags & (DDOVER_DDFX | DDOVER_ALPHADESTCONSTOVERRIDE | DDOVER_ALPHADESTSURFACEOVERRIDE | DDOVER_ALPHAEDGEBLEND | DDOVER_ALPHASRCCONSTOVERRIDE |
			DDOVER_ALPHASRCSURFACEOVERRIDE | DDOVER_ARGBSCALEFACTORS | DDOVER_KEYDESTOVERRIDE | DDOVER_KEYSRCOVERRIDE));
		if (RequiresFxStruct && !lpDDOverlayFx)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: DDOVERLAYFX structure not found!");
			return DDERR_INVALIDPARAMS;
		}

		// Check for DDOVERLAYFX structure size
		if (RequiresFxStruct && lpDDOverlayFx->dwSize != sizeof(DDOVERLAYFX))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: DDOVERLAYFX structure is not initialized to the correct size: " << lpDDOverlayFx->dwSize);
			return DDERR_INVALIDPARAMS;
		}

		// Cehck for auto flip flag
		if (dwFlags & DDOVER_AUTOFLIP)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: overlay flip not implemented!");
			return DDERR_UNSUPPORTED;
		}

		// Check for alpha flags
		if (dwFlags & (DDOVER_ALPHADEST | DDOVER_ALPHADESTCONSTOVERRIDE | DDOVER_ALPHADESTNEG | DDOVER_ALPHADESTSURFACEOVERRIDE |
			DDOVER_ALPHAEDGEBLEND | DDOVER_ALPHASRC | DDOVER_ALPHASRCCONSTOVERRIDE | DDOVER_ALPHASRCNEG | DDOVER_ALPHASRCSURFACEOVERRIDE))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: overlay alpha not implemented!");
			return DDERR_NOALPHAHW;
		}

		// Check scaling flags
		if (dwFlags & (DDOVER_ARGBSCALEFACTORS | DDOVER_DEGRADEARGBSCALING))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: overlay scale factors not implemented!");
		}

		// Check BOB flags
		if (dwFlags & (DDOVER_BOB | DDOVER_BOBHARDWARE | DDOVER_OVERRIDEBOBWEAVE))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: overlay BOB not implemented!");
		}

		// Check interleave flags
		if (dwFlags & (DDOVER_INTERLEAVED))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: overlay interleave not implemented!");
		}

		// Handle refresh flags
		if (dwFlags & (DDOVER_REFRESHALL | DDOVER_REFRESHDIRTYRECTS))
		{
			// Present surface
			EndWritePresent(nullptr, 0, false, false);

			return DD_OK;
		}

		// Check dirty flag
		if (dwFlags & DDOVER_ADDDIRTYRECT)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: overlay dirty rect not implemented!");
			return DD_OK;	// Just return ok for now, nothing else may be needed here
		}

		// Get WrapperX
		if (!lpDDDestSurface)
		{
			return DDERR_INVALIDPARAMS;
		}
		m_IDirectDrawSurfaceX* lpDDDestSurfaceX = nullptr;
		lpDDDestSurface->QueryInterface(IID_GetInterfaceX, (LPVOID*)&lpDDDestSurfaceX);
		if (!lpDDDestSurfaceX)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not get surfaceX!");
			return DDERR_INVALIDPARAMS;
		}
		if (lpDDDestSurfaceX == this)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: cannot overlay surface onto itself!");
			return DDERR_INVALIDPARAMS;
		}

		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, true, true, true);
		HRESULT s_hr = lpDDDestSurfaceX->CheckInterface(__FUNCTION__, true, true, true);
		if (FAILED(c_hr) || FAILED(s_hr))
		{
			return (c_hr == DDERR_SURFACELOST || s_hr == DDERR_SURFACELOST) ? DDERR_SURFACELOST : FAILED(c_hr) ? c_hr : s_hr;
		}

		// Check rect
		if ((lpSrcRect && !CheckCoordinates(lpSrcRect)) ||
			(lpDestRect && !lpDDDestSurfaceX->CheckCoordinates(lpDestRect)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpSrcRect << " -> " << lpDestRect);
			return DDERR_INVALIDRECT;
		}

		// Add entry to overlay vector
		SURFACEOVERLAY Overlay;
		Overlay.OverlayEnabled = (SurfaceOverlay.OverlayEnabled || (dwFlags & DDOVER_SHOW));
		if (lpSrcRect)
		{
			Overlay.isSrcRectNull = false;
			Overlay.SrcRect = *lpSrcRect;
		}
		Overlay.lpDDDestSurface = lpDDDestSurface;
		Overlay.lpDDDestSurfaceX = lpDDDestSurfaceX;
		if (lpDestRect)
		{
			Overlay.isDestRectNull = false;
			Overlay.DestRect = *lpDestRect;
		}
		Overlay.DDOverlayFxFlags = dwFlags;
		Overlay.DDBltFx.dwSize = sizeof(DDBLTFX);
		if (lpDDOverlayFx)
		{
			Overlay.DDOverlayFx = *lpDDOverlayFx;

			// Color keying
			if (dwFlags & DDOVER_KEYDESTOVERRIDE)
			{
				Overlay.DDBltFxFlags |= (DDBLT_DDFX | DDBLT_KEYDESTOVERRIDE);
				Overlay.DDBltFx.ddckDestColorkey = lpDDOverlayFx->dckDestColorkey;
			}
			else if (dwFlags & DDOVER_KEYSRCOVERRIDE)
			{
				Overlay.DDBltFxFlags |= (DDBLT_DDFX | DDBLT_KEYSRCOVERRIDE);
				Overlay.DDBltFx.ddckSrcColorkey = lpDDOverlayFx->dckSrcColorkey;
			}
			// DDOverlayFx flags
			if (dwFlags & DDOVER_DDFX)
			{
				Overlay.DDBltFxFlags |= DDBLT_DDFX;
				Overlay.DDBltFx.dwDDFX = (lpDDOverlayFx->dwFlags & (DDBLTFX_ARITHSTRETCHY | DDBLTFX_MIRRORLEFTRIGHT | DDBLTFX_MIRRORUPDOWN));
			}
		}

		// Update overlay
		SurfaceOverlay = Overlay;

		// Return
		return DD_OK;
	}

	if (lpDDDestSurface)
	{
		lpDDDestSurface->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDDestSurface);
	}

	return ProxyInterface->UpdateOverlay(lpSrcRect, lpDDDestSurface, lpDestRect, dwFlags, lpDDOverlayFx);
}

HRESULT m_IDirectDrawSurfaceX::UpdateOverlayDisplay(DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Not Implemented");
		return DDERR_UNSUPPORTED;
	}

	return ProxyInterface->UpdateOverlayDisplay(dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::UpdateOverlayZOrder(DWORD dwFlags, LPDIRECTDRAWSURFACE7 lpDDSReference)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Not Implemented");
		return DDERR_UNSUPPORTED;
	}

	if (lpDDSReference)
	{
		lpDDSReference->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDSReference);
	}

	return ProxyInterface->UpdateOverlayZOrder(dwFlags, lpDDSReference);
}

// ******************************
// IDirectDrawSurface v2 functions
// ******************************

HRESULT m_IDirectDrawSurfaceX::GetDDInterface(LPVOID FAR * lplpDD, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (!lplpDD)
	{
		return DDERR_INVALIDPARAMS;
	}
	*lplpDD = nullptr;

	if (Config.Dd7to9)
	{
		// Check for device interface
		HRESULT c_hr = CheckInterface(__FUNCTION__, false, false, false);
		if (FAILED(c_hr))
		{
			return c_hr;
		}

		*lplpDD = ddrawParent->GetWrapperInterfaceX(DirectXVersion);

		ddrawParent->AddRef(DirectXVersion);

		return DD_OK;
	}

	LPVOID NewDD = nullptr;
	HRESULT hr = ProxyInterface->GetDDInterface(&NewDD);

	if (SUCCEEDED(hr))
	{
		// Calling the GetDDInterface method from any surface created under DirectDrawEx will return a pointer to the 
		// IUnknown interface instead of a pointer to an IDirectDraw interface. Applications must use the
		// IUnknown::QueryInterface method to retrieve the IDirectDraw, IDirectDraw2, or IDirectDraw3 interfaces.
		IID tmpID = (DirectXVersion == 1) ? IID_IDirectDraw :
			(DirectXVersion == 2) ? IID_IDirectDraw2 :
			(DirectXVersion == 3) ? IID_IDirectDraw3 :
			(DirectXVersion == 4) ? IID_IDirectDraw4 :
			(DirectXVersion == 7) ? IID_IDirectDraw7 : IID_IDirectDraw7;

		hr = ((IUnknown*)NewDD)->QueryInterface(tmpID, lplpDD);
		if (FAILED(hr))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get DirectDraw interface: " << (DDERR)hr);
			return hr;
		}

		((IUnknown*)NewDD)->Release();

		*lplpDD = ProxyAddressLookupTableDdraw.FindAddress<m_IDirectDraw7>(*lplpDD, DirectXVersion);
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::PageLock(DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// This method was not implemented in the IDirectDraw interface.
		return DD_OK;
	}

	return ProxyInterface->PageLock(dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::PageUnlock(DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// This method was not implemented in the IDirectDraw interface.
		return DD_OK;
	}

	return ProxyInterface->PageUnlock(dwFlags);
}

// ******************************
// IDirectDrawSurface v3 functions
// ******************************

HRESULT m_IDirectDrawSurfaceX::SetSurfaceDesc(LPDDSURFACEDESC lpDDSurfaceDesc, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpDDSurfaceDesc)
		{
			return DDERR_INVALIDPARAMS;
		}

		DDSURFACEDESC2 Desc2 = {};
		Desc2.dwSize = sizeof(DDSURFACEDESC2);
		ConvertSurfaceDesc(Desc2, *lpDDSurfaceDesc);

		return SetSurfaceDesc2(&Desc2, dwFlags);
	}

	return GetProxyInterfaceV3()->SetSurfaceDesc(lpDDSurfaceDesc, dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::SetSurfaceDesc2(LPDDSURFACEDESC2 lpDDSurfaceDesc2, DWORD dwFlags)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (lpDDSurfaceDesc2 && lpDDSurfaceDesc2->dwSize == sizeof(DDSURFACEDESC))
		{
			return SetSurfaceDesc(reinterpret_cast<LPDDSURFACEDESC>(lpDDSurfaceDesc2), dwFlags);
		}

		if (!lpDDSurfaceDesc2)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Check flags
		DWORD SurfaceFlags = lpDDSurfaceDesc2->dwFlags;

		bool RecreateDevice = false;

		// Handle lpSurface flag
		if (SurfaceFlags & DDSD_LPSURFACE)
		{
			// Check lpSurface contents
			if (lpDDSurfaceDesc2->lpSurface == nullptr)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: lpSurface flag without any data.");
				return DDERR_INVALIDPARAMS;
			}

			// Check pixel format and size
			if ((ResetDisplayFlags & DDSD_PIXELFORMAT) ||
				(ResetDisplayFlags & DDSD_WIDTH) ||
				(ResetDisplayFlags & DDSD_HEIGHT))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: lpSurface requires pixel format and static size.");
				return DDERR_INVALIDPARAMS;
			}

			// Limit surface memory to system memory only
			if (!(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: lpSurface requires system memory.");
				return DDERR_INVALIDPARAMS;
			}

			// Disallow surface memory on primary, flip and complex surfaces
			if (surfaceDesc2.ddsCaps.dwCaps & (DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: lpSurface not supported on primary, flip or complex surfaces.");
				return DDERR_INVALIDPARAMS;
			}

			// Limit what surface format is allowed for surface memory
			if (surfaceDesc2.ddpfPixelFormat.dwRGBBitCount == 0 ||
				(!IsPixelFormatRGB(surfaceDesc2.ddpfPixelFormat) && !IsPixelFormatPalette(surfaceDesc2.ddpfPixelFormat)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: lpSurface not implemented for DXT or FourCC formats.");
				return DDERR_INVALIDPARAMS;
			}

			// Check byte alignement
			if ((!(surfaceDesc2.dwFlags & DDSD_PITCH) || surfaceDesc2.lPitch == 0) &&
				(surfaceDesc2.ddpfPixelFormat.dwRGBBitCount * surfaceDesc2.dwWidth) % 32 != 0)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: lpSurface using a non-byte aligned surface:" <<
					" BitCount: " << surfaceDesc2.ddpfPixelFormat.dwRGBBitCount << " Width: " << surfaceDesc2.dwWidth);
			}

			LOG_LIMIT(100, __FUNCTION__ << " Warning: lpSurface not fully Implemented.");

			SurfaceFlags &= ~DDSD_LPSURFACE;
			surfaceDesc2.dwFlags |= DDSD_LPSURFACE;
			surfaceDesc2.lpSurface = lpDDSurfaceDesc2->lpSurface;
			surfaceDesc2.ddsCaps.dwCaps &= ~(DDSCAPS_LOCALVIDMEM | DDSCAPS_VIDEOMEMORY);	// Lock at system memory
			surface.UsingSurfaceMemory = true;
			if (surface.Surface || surface.Texture)
			{
				RecreateDevice = true;
			}
		}

		// Handle width, height and pitch flags
		if (SurfaceFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: surfaceDesc flags being updated: " << Logging::hex(SurfaceFlags));
			bool Flag = false;
			if ((SurfaceFlags & DDSD_WIDTH) && lpDDSurfaceDesc2->dwWidth)
			{
				Flag = Flag || (surfaceDesc2.dwWidth != lpDDSurfaceDesc2->dwWidth);
				SurfaceFlags &= ~DDSD_WIDTH;
				surfaceDesc2.dwFlags |= DDSD_WIDTH;
				surfaceDesc2.dwWidth = lpDDSurfaceDesc2->dwWidth;
			}
			if ((SurfaceFlags & DDSD_HEIGHT) && lpDDSurfaceDesc2->dwHeight)
			{
				Flag = Flag || (surfaceDesc2.dwHeight != lpDDSurfaceDesc2->dwHeight);
				SurfaceFlags &= ~DDSD_HEIGHT;
				surfaceDesc2.dwFlags |= DDSD_HEIGHT;
				surfaceDesc2.dwHeight = lpDDSurfaceDesc2->dwHeight;
			}
			if (SurfaceFlags & DDSD_PITCH)
			{
				SurfaceFlags &= ~DDSD_PITCH;
			}
			if (Flag && (surface.Surface || surface.Texture))
			{
				RecreateDevice = true;
			}
		}

		// Recreate device
		if (RecreateDevice)
		{
			CreateD9Surface();
		}

		// Check for unhandled flags
		if (SurfaceFlags)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: flags not implemented " << Logging::hex(SurfaceFlags));
			return DDERR_UNSUPPORTED;
		}

		return DD_OK;
	}

	return ProxyInterface->SetSurfaceDesc(lpDDSurfaceDesc2, dwFlags);
}

// ******************************
// IDirectDrawSurface v4 functions
// ******************************

HRESULT m_IDirectDrawSurfaceX::SetPrivateData(REFGUID guidTag, LPVOID lpData, DWORD cbSize, DWORD dwFlags, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpData || cbSize == 0)
		{
			return DDERR_INVALIDPARAMS;
		}

		if ((dwFlags & DDSPD_IUNKNOWNPOINTER) && cbSize < sizeof(DWORD_PTR))
		{
			return DDERR_INVALIDPARAMS;
		}

		// Release old IUnknown if replacing
		{
			auto item = PrivateDataMap.find(MipMapLevel);
			if (item != PrivateDataMap.end())
			{
				auto it = item->second.Data.find(guidTag);
				if (it != item->second.Data.end())
				{
					ReleaseIUnknownPrivateData(it->second);
				}
			}
		}

		PRIVATE_DATA_ENTRY entry;
		entry.Flags = dwFlags;

		entry.Data.resize(cbSize);
		memcpy(entry.Data.data(), lpData, cbSize);

		if (dwFlags & DDSPD_IUNKNOWNPOINTER)
		{
			IUnknown* pUnk = reinterpret_cast<IUnknown*>(*(DWORD_PTR*)entry.Data.data());
			if (pUnk)
			{
				pUnk->AddRef();
			}
		}

		PrivateDataMap[MipMapLevel].Data[guidTag] = std::move(entry);

		return DD_OK;
	}

	return ProxyInterface->SetPrivateData(guidTag, lpData, cbSize, dwFlags);
}

HRESULT m_IDirectDrawSurfaceX::GetPrivateData(REFGUID guidTag, LPVOID lpData, LPDWORD lpcbSize, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpcbSize)
		{
			return DDERR_INVALIDPARAMS;
		}

		auto item = PrivateDataMap.find(MipMapLevel);
		if (item == PrivateDataMap.end())
		{
			return DDERR_NOTFOUND;
		}
		auto it = item->second.Data.find(guidTag);
		if (it == item->second.Data.end())
		{
			return DDERR_NOTFOUND;
		}

		const PRIVATE_DATA_ENTRY& entry = it->second;

		if ((entry.Flags & DDSPD_VOLATILE) && entry.Expired)
		{
			return DDERR_EXPIRED;
		}

		DWORD size = static_cast<DWORD>(entry.Data.size());

		if (!lpData || *lpcbSize < size)
		{
			*lpcbSize = size;
			return DDERR_MOREDATA;
		}

		memcpy(lpData, entry.Data.data(), size);
		*lpcbSize = size;

		return DD_OK;
	}

	return ProxyInterface->GetPrivateData(guidTag, lpData, lpcbSize);
}

HRESULT m_IDirectDrawSurfaceX::FreePrivateData(REFGUID guidTag, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

		auto item = PrivateDataMap.find(MipMapLevel);
		if (item == PrivateDataMap.end())
		{
			return DDERR_NOTFOUND;
		}
		auto it = item->second.Data.find(guidTag);
		if (it == item->second.Data.end())
		{
			return DDERR_NOTFOUND;
		}

		// Release IUnknown if needed
		ReleaseIUnknownPrivateData(it->second);

		// Remove the entry
		item->second.Data.erase(it);

		return DD_OK;
	}

	return ProxyInterface->FreePrivateData(guidTag);
}

HRESULT m_IDirectDrawSurfaceX::GetUniquenessValue(LPDWORD lpValue, DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpValue)
		{
			return DDERR_INVALIDPARAMS;
		}

		// The only defined uniqueness value is 0, which indicates that the surface is likely to be changing beyond the control of DirectDraw.

		if (MipMapLevel == 0)
		{
			*lpValue = UniquenessValue;
		}
		else
		{
			*lpValue = 0;

			if (MipMapLevel <= MipMaps.size())
			{
				*lpValue = MipMaps[MipMapLevel - 1].UniquenessValue;
			}
		}

		return DD_OK;
	}

	return ProxyInterface->GetUniquenessValue(lpValue);
}

HRESULT m_IDirectDrawSurfaceX::ChangeUniquenessValue(DWORD MipMapLevel)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Manually updates the uniqueness value for this surface.
		if (MipMapLevel == 0)
		{
			UniquenessValue++;
		}

		// Mark mipmap data flag
		if (MipMapLevel && MipMapLevel <= MipMaps.size())
		{
			MipMaps[MipMapLevel - 1].UniquenessValue++;
		}

		return DD_OK;
	}

	return ProxyInterface->ChangeUniquenessValue();
}

// ******************************
// IDirect3DTexture v7 functions moved here
// ******************************

HRESULT m_IDirectDrawSurfaceX::SetPriority(DWORD dwPriority)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Applications can call this method only for managed textures (those that were created with the DDSCAPS2_TEXTUREMANAGE flag).
		// Calling this method on a nonmanaged texture causes the method to fail and return DDERR_INVALIDOBJECT. 
		if (!IsSurfaceTexture() || !IsSurfaceManaged())
		{
			return DDERR_INVALIDOBJECT;
		}

		Priority = dwPriority;

		if (surface.Texture)
		{
			surface.Texture->SetPriority(Priority);
		}

		return DD_OK;
	}

	return ProxyInterface->SetPriority(dwPriority);
}

HRESULT m_IDirectDrawSurfaceX::GetPriority(LPDWORD lpdwPriority)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpdwPriority)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Applications can call this method only for managed textures (those that were created with the DDSCAPS2_TEXTUREMANAGE flag).
		// Calling this method on a nonmanaged texture causes the method to fail and return DDERR_INVALIDOBJECT. 
		if (!IsSurfaceTexture() || !IsSurfaceManaged())
		{
			return DDERR_INVALIDOBJECT;
		}

		*lpdwPriority = Priority;

		return DD_OK;
	}

	return ProxyInterface->GetPriority(lpdwPriority);
}

HRESULT m_IDirectDrawSurfaceX::SetLOD(DWORD dwMaxLOD)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Applications can call this method only for managed textures (those that were created with the DDSCAPS2_TEXTUREMANAGE flag).
		// Calling this method on a nonmanaged texture causes the method to fail and return DDERR_INVALIDOBJECT. 
		if (!IsSurfaceTexture() || !IsSurfaceManaged())
		{
			return DDERR_INVALIDOBJECT;
		}

		DWORD levelCount = GetLevelCount();
		DWORD maxLOD = (levelCount > 0) ? (levelCount - 1) : 0;

		DWORD NewLODLevel = min(dwMaxLOD, maxLOD);

		if (NewLODLevel < LODLevel && IsMipMapGenerated())
		{
			IsMipMapReadyToUse = false;
		}

		LODLevel = NewLODLevel;

		if (surface.Texture)
		{
			surface.Texture->SetLOD(LODLevel);
		}

		return DD_OK;
	}

	return ProxyInterface->SetLOD(dwMaxLOD);
}

HRESULT m_IDirectDrawSurfaceX::GetLOD(LPDWORD lpdwMaxLOD)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpdwMaxLOD)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Applications can call this method only for managed textures (those that were created with the DDSCAPS2_TEXTUREMANAGE flag).
		// Calling this method on a nonmanaged texture causes the method to fail and return DDERR_INVALIDOBJECT. 
		if (!IsSurfaceTexture() || !IsSurfaceManaged())
		{
			return DDERR_INVALIDOBJECT;
		}

		// Send LOD value
		*lpdwMaxLOD = LODLevel;

		return DD_OK;
	}

	return ProxyInterface->GetLOD(lpdwMaxLOD);
}

// ******************************
// Helper functions
// ******************************

void m_IDirectDrawSurfaceX::InitInterface(DWORD DirectXVersion)
{
	if (ddrawParent)
	{
		ddrawParent->AddSurface(this);
	}

	if (Config.Dd7to9)
	{
		AddRef(DirectXVersion);

		if (!InitializeCriticalSectionAndSpinCount(&ddscs, 4000))
		{
			Logging::Log() << __FUNCTION__ << " Warning: failed to initialize CriticalSectionAndSpinCount for ddscs.  Failing over to CriticalSection!";
			InitializeCriticalSection(&ddscs);
		}

		if (ddrawParent)
		{
			d3d9Device = ddrawParent->GetDirectD9Device();

			CreatedByDDFactory = ddrawParent->IsCreatedByDDFactory();
		}

		// Set Uniqueness Value
		UniquenessValue = 1;

		// Update surface description and create backbuffers
		InitSurfaceDesc(DirectXVersion);
	}
}

void m_IDirectDrawSurfaceX::ReleaseInterface()
{
	if (Config.Exiting)
	{
		return;
	}

	// Don't delete wrapper interface
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface, IsPrimaryOrBackBuffer());
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface2, IsPrimaryOrBackBuffer());
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface3, IsPrimaryOrBackBuffer());
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface4, IsPrimaryOrBackBuffer());
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface7, IsPrimaryOrBackBuffer());

	ReleaseDirectDrawResources();

	if (Config.Dd7to9)
	{
		ReleaseD9Surface(false, false, false);
		ReleaseDCSurface();
	}

	// Clean up mipmaps
	if (!MipMaps.empty())
	{
		for (const auto& entry : MipMaps)
		{
			if (entry.Addr) delete entry.Addr;
			if (entry.Addr2) delete entry.Addr2;
			if (entry.Addr3) delete entry.Addr3;
			if (entry.Addr4) delete entry.Addr4;
			if (entry.Addr7) delete entry.Addr7;
		}
		MipMaps.clear();
	}

	if (Config.Dd7to9)
	{
		// Delete critical section last
		DeleteCriticalSection(&ddscs);
	}
}

ULONG m_IDirectDrawSurfaceX::AddRefRoot(LPDIRECTDRAWSURFACE7 WrapperAddress)
{
	if (!WrapperAddress)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: no wrapper address sent!");
		return 0;
	}

	LPDIRECTDRAWSURFACE7 WrapperRootX = GetWrapperInterfaceRootX(WrapperAddress);
	if (WrapperRootX)
	{
		return WrapperRootX->AddRef();
	}

	return 0;
}

ULONG m_IDirectDrawSurfaceX::ReleaseRoot(LPDIRECTDRAWSURFACE7 WrapperAddress)
{
	if (!WrapperAddress)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: no wrapper address sent!");
		return 0;
	}

	LPDIRECTDRAWSURFACE7 WrapperRootX = GetWrapperInterfaceRootX(WrapperAddress);
	if (WrapperRootX)
	{
		return WrapperRootX->Release();
	}

	return 0;
}

LPDIRECTDRAWSURFACE7 m_IDirectDrawSurfaceX::GetWrapperInterfaceRootX(LPDIRECTDRAWSURFACE7 WrapperAddress)
{
	if (!WrapperAddress || !ComplexChild)
	{
		return WrapperAddress;
	}

	const DWORD DirectXVersion =
		((void*)WrapperAddress == (void*)WrapperInterface7) ? 7 :
		((void*)WrapperAddress == (void*)WrapperInterface4) ? 4 :
		((void*)WrapperAddress == (void*)WrapperInterface3) ? 3 :
		((void*)WrapperAddress == (void*)WrapperInterface2) ? 2 :
		((void*)WrapperAddress == (void*)WrapperInterface) ? 1 :
		0;

	if (!DirectXVersion)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not find wrapper address! " << WrapperAddress);
		return nullptr;
	}

	m_IDirectDrawSurfaceX* lpTargetSurface = this;
	do {
		// Loop through each surface
		m_IDirectDrawSurfaceX* lpLastTargetSurface = lpTargetSurface;
		for (const auto& it : lpTargetSurface->AttachedSurfaceMap)
		{
			if (it.pSurface->ComplexChild || it.pSurface->ComplexRoot)
			{
				lpTargetSurface = it.pSurface;
				break;
			}
		}

		// Stop looping when at end of loop
		if (!lpTargetSurface || lpTargetSurface == this || lpTargetSurface == lpLastTargetSurface)
		{
			break;
		}

		// Stop looping when complex root is found
		if (lpTargetSurface->ComplexRoot)
		{
			return (LPDIRECTDRAWSURFACE7)lpTargetSurface->GetWrapperInterfaceX(DirectXVersion);
		}
	} while (true);

	LOG_LIMIT(100, __FUNCTION__ << " Error: Could not find ComplexRoot!");
	return nullptr;
}

HRESULT m_IDirectDrawSurfaceX::CheckLostInterface(char* FunctionName)
{
	// Check if device is lost
	if (CanSurfaceBeLost())
	{
		HRESULT hr = ddrawParent->TestD3D9CooperativeLevel();
		switch (hr)
		{
		case DD_OK:
		case DDERR_NOEXCLUSIVEMODE:
			break;
		case D3DERR_DEVICENOTRESET:
			if (FAILED(ddrawParent->ResetD9Device()))
			{
				return DDERR_WRONGMODE;
			}
			[[fallthrough]];
		case D3DERR_DEVICELOST:
			MarkSurfaceLost();
			break;
		default:
			LOG_LIMIT(100, FunctionName << " Error: TestCooperativeLevel = " << (D3DERR)hr);
			return DDERR_WRONGMODE;
		}

		if (IsSurfaceMarkedAsLost() && !LostDeviceBackup.empty())
		{
			LOG_LIMIT(100, FunctionName << " Warning: surface is lost and there is no backup for it!");
			return DDERR_SURFACELOST;
		}
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CheckOnlyInterface(char* FunctionName, bool CheckLostSurface)
{
	// Check for device interface
	if (!ddrawParent || !d3d9Device || !*d3d9Device || (!surface.Surface && !surface.Texture))
	{
		LOG_LIMIT(100, FunctionName << " Error: failed to get interface!");
		return DDERR_GENERIC;
	}

	// Check if device is lost
	if (CheckLostSurface)
	{
		HRESULT hr = CheckLostInterface(FunctionName);
		if (FAILED(hr))
		{
			return hr;
		}
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CheckInterface(char* FunctionName, bool CheckD3DDevice, bool CheckD3DSurface, bool CheckLostSurface)
{
	// Check ddrawParent device
	if (!ddrawParent)
	{
		m_IDirectDrawX* pInterface = m_IDirectDrawX::GetDirectDrawInterface();
		if (pInterface)
		{
			LOG_LIMIT(100, FunctionName << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		SetDdrawParent(pInterface);
		ddrawParent->AddSurface(this);
	}

	// Check d3d9 device
	if (CheckD3DDevice)
	{
		if (!ddrawParent->CheckD9Device(FunctionName) || !d3d9Device || !*d3d9Device)
		{
			HWND hWnd = ddrawParent->GetHwnd();
			if (IsWindow(hWnd) && IsIconic(hWnd))
			{
				return DDERR_SURFACELOST;
			}
			LOG_LIMIT(100, FunctionName << " Error: d3d9 device not setup!");
			return DDERR_INVALIDOBJECT;
		}
		if (ShouldPresentToWindow(true))
		{
			HWND CurrentClipperHWnd = ddrawParent->GetClipperHWnd();

			HWND hWnd = nullptr;
			if (attachedClipper)
			{
				attachedClipper->GetHWnd(&hWnd);
				if (IsWindow(hWnd) && hWnd != CurrentClipperHWnd)
				{
					ddrawParent->SetClipperHWnd(hWnd);
				}
			}
			if (!IsWindow(hWnd) && (!IsWindow(CurrentClipperHWnd) || !Utils::IsMainWindow(CurrentClipperHWnd)))
			{
				hWnd = Utils::GetMainWindowForProcess(GetCurrentProcessId());
				if (hWnd != CurrentClipperHWnd)
				{
					ddrawParent->SetClipperHWnd(hWnd);
				}
			}
		}
	}

	// Check if device is lost
	if (CheckLostSurface)
	{
		HRESULT hr = CheckLostInterface(FunctionName);
		if (FAILED(hr))
		{
			return hr;
		}
	}

	// Check surface
	if (CheckD3DSurface)
	{
		// Check if using windowed mode
		bool LastWindowedMode = surface.IsUsingWindowedMode;
		surface.IsUsingWindowedMode = !ddrawParent->IsExclusiveMode();

		// Check if using Direct3D
		bool LastUsing3D = Using3D;
		Using3D = ddrawParent->IsUsing3D();

		// Remove emulated surface if not needed
		if (IsUsingEmulation() && !CanSurfaceUseEmulation() && !IsSurfaceBusy())
		{
			ReleaseDCSurface();
		}

		// Clear Using 3D if not needed
		if (!Using3D && LastUsing3D)
		{
			ClearUsing3DFlag();
		}

		// Make sure surface exists, if not then create it
		if ((!surface.Surface && !surface.Texture) ||											// Surface not created yet
			(attached3DTexture && surface.Pool != D3DPOOL_MANAGED) ||							// Surface changed to be a texture but not using the correct memory pool
			(IsPrimaryOrBackBuffer() && LastWindowedMode != surface.IsUsingWindowedMode) ||		// Primary surface and window mode changed
			(PrimaryDisplayTexture && !ShouldPresentToWindow(false)))							// Needs to present to a window but display texture not setup
		{
			if (FAILED(CreateD9Surface()))
			{
				LOG_LIMIT(100, FunctionName << " Error: d3d9 surface texture not setup!");
				return DDERR_WRONGMODE;
			}
		}
	}

	return DD_OK;
}

void* m_IDirectDrawSurfaceX::GetWrapperInterfaceX(DWORD DirectXVersion)
{
	switch (DirectXVersion)
	{
	case 0:
		if (WrapperInterface7) return WrapperInterface7;
		if (WrapperInterface4) return WrapperInterface4;
		if (WrapperInterface3) return WrapperInterface3;
		if (WrapperInterface2) return WrapperInterface2;
		if (WrapperInterface) return WrapperInterface;
		break;
	case 1:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface, (LPDIRECTDRAWSURFACE)ProxyInterface, this);
	case 2:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface2, (LPDIRECTDRAWSURFACE2)ProxyInterface, this);
	case 3:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface3, (LPDIRECTDRAWSURFACE3)ProxyInterface, this);
	case 4:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface4, (LPDIRECTDRAWSURFACE4)ProxyInterface, this);
	case 7:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface7, (LPDIRECTDRAWSURFACE7)ProxyInterface, this);
	}
	LOG_LIMIT(100, __FUNCTION__ << " Error: wrapper interface version not found: " << DirectXVersion);
	return nullptr;
}

void m_IDirectDrawSurfaceX::SetDdrawParent(m_IDirectDrawX* ddraw)
{
	if (!ddraw)
	{
		return;
	}

	if (ddrawParent && ddrawParent != ddraw)
	{
		Logging::Log() << __FUNCTION__ << " Warning: ddrawParent interface has already been set!";
	}

	ddrawParent = ddraw;

	d3d9Device = ddrawParent->GetDirectD9Device();
}

void m_IDirectDrawSurfaceX::ClearDdraw()
{
	ddrawParent = nullptr;
	d3d9Device = nullptr;

	if (attachedPalette)
	{
		attachedPalette->Release();
		attachedPalette = nullptr;
	}

	if (attachedClipper)
	{
		attachedClipper->Release();
		attachedClipper = nullptr;
	}
}

void m_IDirectDrawSurfaceX::ReleaseDirectDrawResources()
{
	if (Config.Exiting)
	{
		return;
	}

	if (ddrawParent)
	{
		ddrawParent->ClearSurface(this);
	}

	if (attached3DDevice)
	{
		delete attached3DDevice;
		attached3DDevice = nullptr;
	}

	if (attached3DTexture)
	{
		delete attached3DTexture;
		attached3DTexture = nullptr;
	}

	if (attachedPalette)
	{
		attachedPalette->Release();
		attachedPalette = nullptr;
	}

	if (attachedClipper)
	{
		attachedClipper->Release();
		attachedClipper = nullptr;
	}

	for (auto& item : PrivateDataMap)
	{
		for (auto& [guid, entry] : item.second.Data)
		{
			ReleaseIUnknownPrivateData(entry);
		}
	}
	PrivateDataMap.clear();

	while (!AttachedSurfaceMap.empty())
	{
		auto it = AttachedSurfaceMap.begin();
		DWORD RefCount = it->RefCount;
		DWORD DxVersion = it->DxVersion;
		m_IDirectDrawSurfaceX* lpSurfaceX = it->pSurface;

		AttachedSurfaceMap.erase(it);	// Erase from list before releasing

		if (RefCount == 1)
		{
			lpSurfaceX->Release(DxVersion);
		}
	}
}

void m_IDirectDrawSurfaceX::ClearPalette(m_IDirectDrawPalette* lpPalette)
{
	if (attachedPalette == lpPalette)
	{
		attachedPalette = nullptr;
	}
}

void m_IDirectDrawSurfaceX::ClearClipper(m_IDirectDrawClipper* lpClipper)
{
	if (attachedClipper == lpClipper)
	{
		attachedClipper = nullptr;
	}
}

LPDIRECT3DSURFACE9 m_IDirectDrawSurfaceX::GetD9Surface()
{
	// Check for device interface
	if (FAILED(CheckInterface(__FUNCTION__, true, true, true)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface not setup!");
		return nullptr;
	}

	return Get3DSurface();
}

LPDIRECT3DSURFACE9 m_IDirectDrawSurfaceX::Get3DSurface()
{
	if (surface.Surface)
	{
		return surface.Surface;
	}
	else if (surface.Texture)
	{
		if (surface.Context || SUCCEEDED(surface.Texture->GetSurfaceLevel(0, &surface.Context)))
		{
			return surface.Context;
		}
	}
	return nullptr;
}

LPDIRECT3DSURFACE9 m_IDirectDrawSurfaceX::Get3DMipMapSurface(DWORD MipMapLevel)
{
	if (IsUsingShadowSurface())
	{
		return surface.Shadow;
	}
	else if (MipMapLevel == 0 || surface.Type != D3DTYPE_TEXTURE)
	{
		return Get3DSurface();
	}
	else if (surface.Texture)
	{
		LPDIRECT3DSURFACE9 pSurfaceD9 = nullptr;
		surface.Texture->GetSurfaceLevel(GetD9MipMapLevel(MipMapLevel), &pSurfaceD9);
		return pSurfaceD9;
	}
	return nullptr;
}

void m_IDirectDrawSurfaceX::Release3DMipMapSurface(LPDIRECT3DSURFACE9 pSurfaceD9, DWORD MipMapLevel)
{
	if (pSurfaceD9 && MipMapLevel != 0 && surface.Type == D3DTYPE_TEXTURE && !IsUsingShadowSurface())
	{
		pSurfaceD9->Release();
	}
}

LPDIRECT3DTEXTURE9 m_IDirectDrawSurfaceX::GetD9DrawTexture(D3DCOLOR RGBColorKey, bool OverRideColorKey)
{
	// Check if texture already exists
	if (surface.DrawTexture)
	{
		if (surface.IsDrawTextureDirty && FAILED(CopyToDrawTexture(nullptr, RGBColorKey, OverRideColorKey)))
		{
			return nullptr;
		}
		return surface.DrawTexture;
	}

	// Create texture
	if (surface.Texture || surface.Surface)
	{
		const DWORD Level = IsMipMapAutogen() || MaxMipMapLevel ? 0 : 1;
		const DWORD Usage = (Level != 1 ? D3DUSAGE_AUTOGENMIPMAP : 0);
		if (FAILED((*d3d9Device)->CreateTexture(surface.Width, surface.Height, Level, Usage, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &surface.DrawTexture, nullptr)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create alpha color key texture. Size: " << surface.Width << "x" << surface.Height <<
				" Level: " << Level << " Usage: " << Logging::hex(Usage) <<
				" Format: " << surface.Format << " dwCaps: " << surfaceDesc2.ddsCaps);
			return nullptr;
		}
		if (FAILED(CopyToDrawTexture(nullptr, RGBColorKey, OverRideColorKey)))
		{
			return nullptr;
		}
		return surface.DrawTexture;
	}
	return nullptr;
}

LPDIRECT3DTEXTURE9 m_IDirectDrawSurfaceX::GetD9Texture(bool InterfaceCheck)
{
	if (InterfaceCheck)
	{
		// Check for device interface
		if (FAILED(CheckInterface(__FUNCTION__, true, true, false)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: texture not setup!");
			return nullptr;
		}

		// Check texture pool
		if ((surface.Pool == D3DPOOL_SYSTEMMEM || surface.Pool == D3DPOOL_SCRATCH) && IsSurfaceTexture())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: texture pool does not support Driect3D: " << surface.Format << " Pool: " << surface.Pool <<
				" Caps: " << surfaceDesc2.ddsCaps << " Attached: " << attached3DTexture);
			return nullptr;
		}
	}

	return Get3DTexture();
}

LPDIRECT3DTEXTURE9 m_IDirectDrawSurfaceX::Get3DTexture()
{
	// Primary display texture
	if (PrimaryDisplayTexture && ShouldPresentToWindow(true))
	{
		if (IsPalette() && surface.IsUsingWindowedMode && (surface.DisplayTexture || !primary.PaletteTexture))
		{
			Logging::Log() << __FUNCTION__ << " Error: using non-shader palette surface on window mode not supported!";
		}
		return PrimaryDisplayTexture;
	}

	// Prepare paletted surface for display
	if (surface.IsPaletteDirty && IsUsingEmulation() && !primary.PaletteTexture)
	{
		CopyEmulatedPaletteSurface(nullptr);
	}

	// Return palette display texture
	if (surface.DisplayTexture)
	{
		return surface.DisplayTexture;
	}

	// Return surface texture
	return surface.Texture;
}

void m_IDirectDrawSurfaceX::CheckMipMapLevelGen()
{
	if (!IsMipMapReadyToUse)
	{
		for (UINT x = LODLevel ? LODLevel - 1 : 0; x < min(MaxMipMapLevel, MipMaps.size()); x++)
		{
			if (!MipMaps[x].IsDummy && MipMaps[x].MipMapUSN != CurrentSurfaceUSN)
			{
				return;
			}
		}
		IsMipMapReadyToUse = true;
	}
}

HRESULT m_IDirectDrawSurfaceX::GenerateMipMapLevels()
{
	if (!surface.Texture || MipMaps.empty() || IsMipMapAutogen())
	{
		return DD_OK;
	}

	IDirect3DSurface9* pSourceSurfaceD9 = Get3DMipMapSurface(0);
	if (!pSourceSurfaceD9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not get surface level!");
		return DDERR_GENERIC;
	}

#ifdef ENABLE_PROFILING
	Logging::Log() << __FUNCTION__ << " Warning: generating MipMap levels may cause slowdowns!";
#endif

	for (UINT x = LODLevel ? LODLevel - 1 : 0; x < min(MaxMipMapLevel, MipMaps.size()); x++)
	{
		if (!MipMaps[x].IsDummy && MipMaps[x].MipMapUSN != CurrentSurfaceUSN)
		{
			ScopedGetMipMapContext Dest(this, x + 1);
			if (Dest.GetSurface())
			{
				LOG_LIMIT(100, __FUNCTION__ << " (" << this << ") Warning: attempting to add missing data to MipMap surface level: " << (x + 1) <<
					" USN: " << MipMaps[x].MipMapUSN << " -> " << CurrentSurfaceUSN);

				const DWORD D3DXFilter = IsPalette() ? D3DX_FILTER_POINT : D3DX_FILTER_LINEAR;

				if (SUCCEEDED(D3DXLoadSurfaceFromSurface(Dest.GetSurface(), nullptr, nullptr, pSourceSurfaceD9, nullptr, nullptr, D3DXFilter, 0)))
				{
					MipMaps[x].MipMapUSN = CurrentSurfaceUSN;
				}
				else
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not copy MipMap surface level!");
				}
			}
		}
	}

	CheckMipMapLevelGen();

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CreateD9AuxiliarySurfaces()
{
	// Create primary surface texture
	if (!PrimaryDisplayTexture && ShouldPresentToWindow(false))
	{
		D3DSURFACE_DESC Desc;
		if (FAILED(surface.Surface ? surface.Surface->GetDesc(&Desc) : surface.Texture->GetLevelDesc(0, &Desc)) ||
			FAILED((*d3d9Device)->CreateTexture(Desc.Width, Desc.Height, 1, 0, Desc.Format, D3DPOOL_DEFAULT, &PrimaryDisplayTexture, nullptr)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create primary surface texture. Size: " << surface.Width << "x" << surface.Height << " Format: " << surface.Format << " dwCaps: " << surfaceDesc2.ddsCaps);
			return DDERR_GENERIC;
		}
	}

	// Create palette surface
	if (!primary.PaletteTexture && IsPrimarySurface() && surface.Format == D3DFMT_P8)
	{
		if (FAILED((*d3d9Device)->CreateTexture(MaxPaletteSize, MaxPaletteSize, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &primary.PaletteTexture, nullptr)))
		{
			// Try failover format
			if (FAILED((*d3d9Device)->CreateTexture(MaxPaletteSize, MaxPaletteSize, 1, 0, GetFailoverFormat(D3DFMT_X8R8G8B8), D3DPOOL_MANAGED, &primary.PaletteTexture, nullptr)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create palette surface texture");
				return DDERR_GENERIC;
			}
		}
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CreateD9Surface()
{
	// Don't recreate surface while it is locked
	if ((surface.Surface || surface.Texture) && IsSurfaceBusy())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: surface is busy! Locked: " << IsSurfaceLocked() << " DC: " << IsSurfaceInDC() << " Blt: " << IsSurfaceBlitting());
	}

	// Check for device interface
	if (FAILED(CheckInterface(__FUNCTION__, true, false, false)))
	{
		return DDERR_GENERIC;
	}

	ScopedCriticalSection ThreadLock(GetCriticalSection());

	// Release existing surface
	ReleaseD9Surface(true, false, false);

	// Update surface description
	UpdateSurfaceDesc();

	// Check and update resolution of primary surface (ensures primary surface size isn't off by 1 or 2 pixels when using static size)
	if (IsPrimaryOrBackBuffer() && ddrawParent->IsExclusiveMode() && !(ResetDisplayFlags & (DDSD_WIDTH | DDSD_HEIGHT)))
	{
		DWORD FoundWidth = surfaceDesc2.dwWidth;
		DWORD FoundHeight = surfaceDesc2.dwHeight;

		ddrawParent->CheckFixResolution(surfaceDesc2.dwWidth, surfaceDesc2.dwHeight, FoundWidth, FoundHeight);
	}

	// Get texture format
	const bool CanUseEmulation = CanSurfaceUseEmulation();
	const bool IsMipMapEnabled = (surfaceDesc2.dwFlags & DDSD_MIPMAPCOUNT) && surfaceDesc2.dwMipMapCount != 1 && IsSurfaceTexture();
	surface.Format = GetDisplayFormat(surfaceDesc2.ddpfPixelFormat);
	surface.Format = ((surfaceDesc2.ddsCaps.dwCaps2 & DDSCAPS2_NOTUSERLOCKABLE) && surface.Format == D3DFMT_D16_LOCKABLE) ? D3DFMT_D16 : surface.Format;
	surface.BitCount = GetBitCount(surface.Format);
	SurfaceRequiresEmulation = (CanUseEmulation && ((!IsMipMapEnabled && (Config.DdrawEmulateSurface || ShouldEmulate == SC_FORCE_EMULATED)) ||
		surface.Format == D3DFMT_A8B8G8R8 || surface.Format == D3DFMT_X8B8G8R8 || surface.Format == D3DFMT_B8G8R8 || surface.Format == D3DFMT_R8G8B8));
	const bool CreateSurfaceEmulated = (CanUseEmulation && (SurfaceRequiresEmulation ||
		(IsPrimaryOrBackBuffer() && (Config.DdrawWriteToGDI || Config.DdrawReadFromGDI || Config.DdrawRemoveScanlines))));
	DCRequiresEmulation = (CanUseEmulation &&
		surface.Format != D3DFMT_R5G6B5 && surface.Format != D3DFMT_X1R5G5B5 && surface.Format != D3DFMT_A1R5G5B5 && surface.Format != D3DFMT_R8G8B8 &&
		surface.Format != D3DFMT_X8R8G8B8 && surface.Format != D3DFMT_A8R8G8B8);
	const D3DFORMAT Format = ConvertSurfaceFormat(surface.Format);

	// Check if surface should be a texture
	const bool IsTexture = ((IsPrimaryOrBackBuffer() && !ShouldPresentToWindow(false)) || IsPalette() || IsSurfaceTexture());

	// Get memory pool
	const bool UseVideoMemory = IsRenderTarget() || IsDepthStencil();
	surface.Pool = (IsPrimaryOrBackBuffer() && ShouldPresentToWindow(false)) ? D3DPOOL_SYSTEMMEM :
		IsSurfaceManaged() ? D3DPOOL_MANAGED :
		UseVideoMemory ? (((surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) || IsPrimaryOrBackBuffer()) ? D3DPOOL_DEFAULT :
			(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ? D3DPOOL_SYSTEMMEM : D3DPOOL_DEFAULT) :
		((IsPrimaryOrBackBuffer() || IsSurfaceTexture()) ? D3DPOOL_MANAGED :									// For now use managed for all textures
			(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ? D3DPOOL_SYSTEMMEM : D3DPOOL_SYSTEMMEM);		// Default to system memory for Lock()

	// Default usage
	surface.Usage = 0;

	// Adjust Width to be byte-aligned
	surface.Width = GetByteAlignedWidth(surfaceDesc2.dwWidth, surface.BitCount);
	surface.Height = surfaceDesc2.dwHeight;

	// Set lockable
	surface.IsLockable = true;

	// Anti-aliasing (enabling this causes Lock to fail on some games with the Primary/Backbuffer surfaces)
	/*if (IsRenderTarget())
	{
		bool AntiAliasing = (surfaceDesc2.ddsCaps.dwCaps2 & DDSCAPS2_HINTANTIALIASING) || (surfaceDesc2.ddsCaps.dwCaps3 & DDSCAPS3_MULTISAMPLE_MASK);
		if (AntiAliasing && !surface.MultiSampleType && !Config.DisableAntiAliasing)
		{
			DWORD MaxSamples = 0;
			DWORD Mask =
				!(surfaceDesc2.ddsCaps.dwCaps3 & DDSCAPS3_MULTISAMPLE_MASK) ? 0 :
				surfaceDesc2.ddpfPixelFormat.MultiSampleCaps.wBltMSTypes > surfaceDesc2.ddpfPixelFormat.MultiSampleCaps.wFlipMSTypes ?
				surfaceDesc2.ddpfPixelFormat.MultiSampleCaps.wBltMSTypes : surfaceDesc2.ddpfPixelFormat.MultiSampleCaps.wFlipMSTypes;
			if (Mask)
			{
				while ((Mask & 1) == 0)
				{
					Mask >>= 1;
					MaxSamples++;
				}
			}
			// Default to 8 samples as some games have issues with more samples
			surface.MultiSampleType = ddrawParent->GetMultiSampleTypeQuality(Format, MaxSamples ? MaxSamples : D3DMULTISAMPLE_8_SAMPLES, surface.MultiSampleQuality);
		}
	}*/

	// Set created by
	ShouldEmulate = (ShouldEmulate == SC_NOT_CREATED) ? SC_DONT_FORCE : ShouldEmulate;

	Logging::LogDebug() << __FUNCTION__ " (" << this << ") D3d9 Surface. Size: " << surface.Width << "x" << surface.Height << " Format: " << surface.Format <<
		" Pool: " << surface.Pool << " dwCaps: " << surfaceDesc2.ddsCaps << " " << surfaceDesc2;

	// Save primary surface size info for use with ie. mouse clipping
	if (Config.EnableCursorClip && IsPrimarySurface())
	{
		const HWND hWnd = ddrawParent->GetHwnd();
		auto WndDataStruct = WndProc::AddWndProc(hWnd);

		if (WndDataStruct)
		{
			WndDataStruct->ClipWidth = surface.Width;
			WndDataStruct->ClipHeight = surface.Height;

			Utils::ClipMouseCursor(hWnd, surface.Width, surface.Height);
		}
	}

	HRESULT hr = DD_OK;

	do {
		// Create depth stencil surface
		if (IsDepthStencil() &&	(surface.Pool != D3DPOOL_SYSTEMMEM
				/* ToDo: allow 3DDEVICE flag to indicate it is a DepthStencil, once they can be lock. || (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_3DDEVICE)*/))
		{
			surface.IsLockable = false;
			surface.Type = D3DTYPE_DEPTHSTENCIL;
			surface.Usage = D3DUSAGE_DEPTHSTENCIL;
			surface.Pool = D3DPOOL_DEFAULT;

			// Get multisample type and quality
			ddrawParent->GetMultiSampleTypeQuality(surface.MultiSampleType, surface.MultiSampleQuality);

			BOOL Discard = surface.MultiSampleType != D3DMULTISAMPLE_NONE;

			HRESULT hr_ds = (*d3d9Device)->CreateDepthStencilSurface(surface.Width, surface.Height, Format, surface.MultiSampleType, surface.MultiSampleQuality, Discard, &surface.Surface, nullptr);

			// Failover format if needed
			if (FAILED(hr_ds))
			{
				hr_ds = (*d3d9Device)->CreateDepthStencilSurface(surface.Width, surface.Height, GetFailoverFormat(Format), surface.MultiSampleType, surface.MultiSampleQuality, Discard, &surface.Surface, nullptr);
			}

			if (FAILED(hr_ds))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create depth stencil surface. Size: " << surface.Width << "x" << surface.Height << " Format: " << Format << " dwCaps: " << surfaceDesc2.ddsCaps);
				hr = DDERR_GENERIC;
				break;
			}
		}
		// Create render target
		else if (IsRenderTarget())
		{
			// ToDo: if render surface is a texture then create as a texture (MipMaps can be supported on render target textures)
			surface.Usage = D3DUSAGE_RENDERTARGET;
			surface.Pool = D3DPOOL_DEFAULT;
			if (IsSurfaceTexture() || IsPalette())
			{
				surface.IsLockable = false;
				surface.Type = D3DTYPE_TEXTURE;

				HRESULT hr_tex = (*d3d9Device)->CreateTexture(surface.Width, surface.Height, 1, surface.Usage, Format, surface.Pool, &surface.Texture, nullptr);

				// Failover format if needed
				if (FAILED(hr_tex))
				{
					hr_tex = (*d3d9Device)->CreateTexture(surface.Width, surface.Height, 1, surface.Usage, GetFailoverFormat(Format), surface.Pool, &surface.Texture, nullptr);
				}

				if (FAILED(hr_tex))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create render target texture. Size: " << surface.Width << "x" << surface.Height << " Format: " << Format << " dwCaps: " << surfaceDesc2.ddsCaps);
					hr = DDERR_GENERIC;
					break;
				}
			}
			else
			{
				surface.Type = D3DTYPE_RENDERTARGET;

				// Get multisample info
				ddrawParent->GetMultiSampleTypeQuality(surface.MultiSampleType, surface.MultiSampleQuality);

				// Determine if lockable
				surface.IsLockable = !surface.MultiSampleType && !Config.DdrawUseShadowSurface && !(surfaceDesc2.ddsCaps.dwCaps2 & DDSCAPS2_NOTUSERLOCKABLE);
				BOOL IsLockable = surface.IsLockable;

				HRESULT hr_rt = (*d3d9Device)->CreateRenderTarget(surface.Width, surface.Height, Format, surface.MultiSampleType, surface.MultiSampleQuality, IsLockable, &surface.Surface, nullptr);

				// Failover format if needed
				if (FAILED(hr_rt))
				{
					hr_rt = (*d3d9Device)->CreateRenderTarget(surface.Width, surface.Height, GetFailoverFormat(Format), surface.MultiSampleType, surface.MultiSampleQuality, IsLockable, &surface.Surface, nullptr);
				}

				if (FAILED(hr_rt))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create render target surface. Size: " << surface.Width << "x" << surface.Height << " Format: " << Format << " dwCaps: " << surfaceDesc2.ddsCaps);
					hr = DDERR_GENERIC;
					break;
				}
			}
			// Update attached stencil surface
			m_IDirectDrawSurfaceX* lpAttachedSurfaceX = GetAttachedDepthStencil();
			if (lpAttachedSurfaceX)
			{
				UpdateAttachedDepthStencil(lpAttachedSurfaceX);
			}
		}
		// Create texture
		else if (IsTexture)
		{
			surface.Type = D3DTYPE_TEXTURE;

			// Determine mip levels
			DWORD MipMapLevel = (IsMipMapEnabled && !CreateSurfaceEmulated) ? surfaceDesc2.dwMipMapCount : 1;

			// Determine usage
			surface.Usage = 0;
			if (Config.DdrawForceMipMapAutoGen && MipMapLevel > 1 && (surface.Pool == D3DPOOL_DEFAULT || surface.Pool == D3DPOOL_MANAGED))
			{
				surface.Usage = D3DUSAGE_AUTOGENMIPMAP;
			}

			// Adjust levels for autogen mip
			DWORD Levels = (surface.Usage & D3DUSAGE_AUTOGENMIPMAP) ? 0 : MipMapLevel;

			HRESULT hr_t = (*d3d9Device)->CreateTexture(surface.Width, surface.Height, Levels, surface.Usage, Format, surface.Pool, &surface.Texture, nullptr);

			// Failover format if needed
			if (FAILED(hr_t))
			{
				hr_t = (*d3d9Device)->CreateTexture(surface.Width, surface.Height, Levels, surface.Usage, GetFailoverFormat(Format), surface.Pool, &surface.Texture, nullptr);
			}

			if (FAILED(hr_t))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create surface texture. Size: " << surface.Width << "x" << surface.Height << " Format: " << Format << " dwCaps: " << surfaceDesc2.ddsCaps);
				hr = DDERR_GENERIC;
				break;
			}

			// Set max mip level
			MaxMipMapLevel = Levels ? Levels - 1 : 0;

			// Ensure MipMaps vector has correct size
			while (MipMaps.size() < MaxMipMapLevel)
			{
				MipMaps.emplace_back();
			}

			// Set current LOD level
			if (LODLevel != 0)
			{
				surface.Texture->SetLOD(LODLevel);
			}

			// Set current priority
			if (Priority != 0)
			{
				surface.Texture->SetPriority(Priority);
			}
		}
		// Create offscreen plain surface
		else
		{
			const D3DFORMAT NewFormat = IsDepthStencil() ? GetStencilEmulatedFormat(surface.BitCount) : Format;
			surface.Type = D3DTYPE_OFFPLAINSURFACE;

			HRESULT hr_off = (*d3d9Device)->CreateOffscreenPlainSurface(surface.Width, surface.Height, NewFormat, surface.Pool, &surface.Surface, nullptr);

			// Failover format if needed
			if (FAILED(hr_off))
			{
				hr_off = (*d3d9Device)->CreateOffscreenPlainSurface(surface.Width, surface.Height, GetFailoverFormat(NewFormat), surface.Pool, &surface.Surface, nullptr);
			}

			if (FAILED(hr_off))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create offplain surface. Size: " << surface.Width << "x" << surface.Height << " Format: " << NewFormat << " dwCaps: " << surfaceDesc2.ddsCaps);
				hr = DDERR_GENERIC;
				break;
			}
		}
		if (FAILED(CreateD9AuxiliarySurfaces()))
		{
			hr = DDERR_GENERIC;
			break;
		}

		surface.IsPaletteDirty = IsPalette();

	} while (false);

	// Check if surface format is using failover
	surface.IsUsingFailoverSurface = false;
	if (surface.Texture)
	{
		D3DSURFACE_DESC Desc = {};
		if (SUCCEEDED(surface.Texture->GetLevelDesc(0, &Desc)) &&
			surface.Format != Desc.Format && GetFailoverFormat(surface.Format) == Desc.Format)
		{
			surface.IsUsingFailoverSurface = true;
		}
	}
	else if (surface.Surface)
	{
		D3DSURFACE_DESC Desc = {};
		if (SUCCEEDED(surface.Surface->GetDesc(&Desc)) &&
			surface.Format != Desc.Format && GetFailoverFormat(surface.Format) == Desc.Format)
		{
			surface.IsUsingFailoverSurface = true;
		}
	}

	// Create emulated surface using device context for creation
	bool EmuSurfaceCreated = false;
	if ((CreateSurfaceEmulated || IsUsingEmulation()) && !DoesDCMatch(surface.emu))
	{
		EmuSurfaceCreated = true;
		CreateDCSurface();
	}

	// Reset flags
	surface.HasData = false;
	surface.UsingShadowSurface = false;
	surface.LastShadowUSN = 0;

	// Restore d3d9 surface texture data
	if (surface.Surface || surface.Texture)
	{
		// Fill surface with color
		if (Config.DdrawFillSurfaceColor)
		{
			static DWORD Count = 0;
			struct COLORS {
				DWORD a;
				DWORD r;
				DWORD g;
				DWORD b;
			};
			COLORS Colors[] = {
				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0x00000000 },
				{ 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF, 0x00000000 },
				{ 0xFFFFFFFF, 0x00000000, 0x00000000, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x55555555, 0x00000000 },
				{ 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF, 0x55555555 },
				{ 0xFFFFFFFF, 0x55555555, 0x00000000, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0x55555555 },
				{ 0xFFFFFFFF, 0x55555555, 0xFFFFFFFF, 0x00000000 },
				{ 0xFFFFFFFF, 0x00000000, 0x55555555, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x55555555, 0x55555555 },
				{ 0xFFFFFFFF, 0x55555555, 0xFFFFFFFF, 0x55555555 },
				{ 0xFFFFFFFF, 0x55555555, 0x55555555, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000 },
				{ 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF, 0xFFFFFFFF },
				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF },
				{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000 },
				{ 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x55555555 },
				{ 0xFFFFFFFF, 0x55555555, 0xFFFFFFFF, 0xFFFFFFFF },
				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x55555555, 0xFFFFFFFF },

				{ 0xFFFFFFFF, 0xFFFFFFFF, 0x55555555, 0xFFFFFFFF },
				{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x55555555 },
				{ 0xFFFFFFFF, 0x55555555, 0xFFFFFFFF, 0xFFFFFFFF },
			};

			if (Format == D3DFMT_P8)
			{
				ColorFill(nullptr, 10 * (Count + 1), 0);
			}
			else if (IsPixelFormatRGB(surfaceDesc2.ddpfPixelFormat))
			{
				ColorFill(nullptr,
					(Colors[Count].a & surfaceDesc2.ddpfPixelFormat.dwRGBAlphaBitMask) +
					(Colors[Count].r & surfaceDesc2.ddpfPixelFormat.dwRBitMask) +
					(Colors[Count].g & surfaceDesc2.ddpfPixelFormat.dwGBitMask) +
					(Colors[Count].b & surfaceDesc2.ddpfPixelFormat.dwBBitMask), 0);
			}
			else
			{
				ComPtr<IDirect3DSurface9> SrcSurface;
				DWORD t_Width = 128, t_Height = 128;
				if (SUCCEEDED((*d3d9Device)->CreateOffscreenPlainSurface(t_Width, t_Height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, SrcSurface.GetAddressOf(), nullptr)))
				{
					D3DCOLOR NewColor =
						(Colors[Count].a & 0xFF000000) +
						(Colors[Count].r & 0x00FF0000) +
						(Colors[Count].g & 0x0000FF00) +
						(Colors[Count].b & 0x000000FF);
					D3DLOCKED_RECT LockedRect = {};
					if (SUCCEEDED(SrcSurface->LockRect(&LockedRect, nullptr, 0)))
					{
						BYTE* pBuffer = (BYTE*)LockedRect.pBits;
						for (UINT x = 0; x < t_Width; x++)
						{
							for (UINT y = 0; y < LockedRect.Pitch / sizeof(D3DCOLOR); y++)
							{
								((DWORD*)pBuffer)[y] = NewColor;
							}
							pBuffer += LockedRect.Pitch;
						}
						SrcSurface->UnlockRect();

						LPDIRECT3DSURFACE9 DstSurface = Get3DSurface();
						if (DstSurface)
						{
							D3DXLoadSurfaceFromSurface(DstSurface, nullptr, nullptr, SrcSurface.Get(), nullptr, nullptr, D3DX_FILTER_POINT, 0);
						}
					}
				}
			}
			if (++Count >= 24)
			{
				Count = 0;
			}
		}

		// Restore surface texture data
		bool RestoreData = false;
		if (IsUsingEmulation() && !EmuSurfaceCreated)
		{
			// Copy surface to emulated surface
			CopyFromEmulatedSurface(nullptr);
			RestoreData = true;
			surface.HasData = true;
		}
		else if (!LostDeviceBackup.empty())
		{
			if ((LostDeviceBackup[0].Format == Format || GetFailoverFormat(LostDeviceBackup[0].Format) == Format || LostDeviceBackup[0].Format == GetFailoverFormat(Format)) &&
				LostDeviceBackup[0].Width == surface.Width && LostDeviceBackup[0].Height == surface.Height)
			{
				for (UINT Level = 0; Level < LostDeviceBackup.size(); Level++)
				{
					// Check if render target should use shadow
					if (ShouldUseShadowSurface(Level, false))
					{
						SetRenderTargetShadow();
					}

					D3DLOCKED_RECT LockRect = {};
					if (FAILED(LockD3d9Surface(&LockRect, nullptr, 0, Level)))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: failed to restore surface data!");
						break;
					}

					Logging::LogDebug() << __FUNCTION__ << " Restoring Direct3D9 texture surface data: " << Format;

					D3DSURFACE_DESC Desc = {};
					if (FAILED(surface.Surface ? surface.Surface->GetDesc(&Desc) : surface.Texture->GetLevelDesc(GetD9MipMapLevel(Level), &Desc)))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get surface desc!");
						break;
					}

					if (LostDeviceBackup[Level].Format == Desc.Format && LostDeviceBackup[Level].Width == Desc.Width && LostDeviceBackup[Level].Height == Desc.Height)
					{
						size_t size = GetSurfaceSize(Desc.Format, Desc.Width, Desc.Height, LockRect.Pitch);

						if (size == LostDeviceBackup[Level].Bits.size())
						{
							memcpy(LockRect.pBits, LostDeviceBackup[Level].Bits.data(), size);
						}
						else
						{
							BYTE* pSrcSurface = LostDeviceBackup[Level].Bits.data();
							BYTE* pDestSurface = (BYTE*)LockRect.pBits;
							DWORD MinPitchSize = min((UINT)LockRect.Pitch, LostDeviceBackup[Level].Pitch);

							for (UINT x = 0; x < surface.Height; x++)
							{
								memcpy(pDestSurface, pSrcSurface, MinPitchSize);

								pSrcSurface += LostDeviceBackup[Level].Pitch;
								pDestSurface += LockRect.Pitch;
							}
						}

						RestoreData = true;
						surface.HasData = true;
					}
					else
					{
						LOG_LIMIT(100, __FUNCTION__ << " Warning: restore backup surface data mismatch! For Level: " << Level << " " <<
							LostDeviceBackup[Level].Format << " -> " << Format << " " << LostDeviceBackup[Level].Width << "x" << LostDeviceBackup[Level].Height << " -> " <<
							surface.Width << "x" << surface.Height << " " << LostDeviceBackup[Level].Pitch << " - > " << LockRect.Pitch);
					}

					UnLockD3d9Surface(Level);

					// Copy surface to emulated surface
					if (IsUsingEmulation() && Level == 0 && surface.HasData)
					{
						CopyToEmulatedSurface(nullptr);
					}
				}
			}
			else
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: restore backup surface data mismatch!: " <<
					LostDeviceBackup[0].Format << " -> " << Format << " " << LostDeviceBackup[0].Width << "x" << LostDeviceBackup[0].Height << " -> " <<
					surface.Width << "x" << surface.Height);
			}
		}

		// Copy surface to display texture
		if (RestoreData && PrimaryDisplayTexture)
		{
			IDirect3DSurface9* pSrcSurfaceD9 = Get3DSurface();
			if (pSrcSurfaceD9)
			{
				ComPtr<IDirect3DSurface9> pPrimaryDisplaySurfaceD9;
				if (SUCCEEDED(PrimaryDisplayTexture->GetSurfaceLevel(0, pPrimaryDisplaySurfaceD9.GetAddressOf())))
				{
					D3DXLoadSurfaceFromSurface(pPrimaryDisplaySurfaceD9.Get(), nullptr, nullptr, pSrcSurfaceD9, nullptr, nullptr, D3DX_FILTER_NONE, 0);
				}
			}
		}

		// Data is no longer needed
		LostDeviceBackup.clear();
	}

	// Delete emulatd surface if not needed
	if (!CreateSurfaceEmulated && IsUsingEmulation())
	{
		ReleaseDCSurface();
	}

	return hr;
}

bool m_IDirectDrawSurfaceX::DoesDCMatch(EMUSURFACE* pEmuSurface) const
{
	if (!pEmuSurface || !pEmuSurface->DC || !pEmuSurface->pBits)
	{
		return false;
	}

	// Adjust Width to be byte-aligned
	DWORD Width = GetByteAlignedWidth(surfaceDesc2.dwWidth, surface.BitCount);
	DWORD Height = surfaceDesc2.dwHeight;
	DWORD Pitch = ComputePitch(surface.Format, Width, surface.BitCount);

	if (pEmuSurface->bmi->bmiHeader.biWidth == (LONG)Width &&
		pEmuSurface->bmi->bmiHeader.biHeight == -(LONG)Height &&
		pEmuSurface->bmi->bmiHeader.biBitCount == (WORD)surface.BitCount &&
		pEmuSurface->Format == surface.Format &&
		pEmuSurface->Pitch == Pitch)
	{
		return true;
	}

	return false;
}

void m_IDirectDrawSurfaceX::SetEmulationGameDC()
{
	if (IsUsingEmulation() && !surface.emu->UsingGameDC)
	{
		// Restore old object into DC
		HGDIOBJ NewObject = SelectObject(surface.emu->DC, surface.emu->OldDCObject);
		if (!NewObject || NewObject == HGDI_ERROR)
		{
			Logging::Log() << __FUNCTION__ << " Error: failed to select old object into DC!";
			return;
		}
		// Select bitmap into GameDC
		surface.emu->OldGameDCObject = SelectObject(surface.emu->GameDC, surface.emu->bitmap);
		if (!surface.emu->OldGameDCObject || surface.emu->OldGameDCObject == HGDI_ERROR)
		{
			Logging::Log() << __FUNCTION__ << " Error: failed to select bitmap into GameDC!";
			return;
		}
		// Set DC flag
		surface.emu->UsingGameDC = true;
	}
}

void m_IDirectDrawSurfaceX::UnsetEmulationGameDC()
{
	if (IsUsingEmulation() && surface.emu->UsingGameDC)
	{
		// Restore old object into GameDC
		HGDIOBJ NewObject = SelectObject(surface.emu->GameDC, surface.emu->OldGameDCObject);
		if (!NewObject || NewObject == HGDI_ERROR)
		{
			Logging::Log() << __FUNCTION__ << " Error: failed to select old object into GameDC!";
			return;
		}
		// Select bitmap into DC
		surface.emu->OldDCObject = SelectObject(surface.emu->DC, surface.emu->bitmap);
		if (!surface.emu->OldDCObject || surface.emu->OldDCObject == HGDI_ERROR)
		{
			Logging::Log() << __FUNCTION__ << " Error: failed to select bitmap into GameDC!";
			return;
		}
		// Unset DC flag
		surface.emu->UsingGameDC = false;
	}
}

HRESULT m_IDirectDrawSurfaceX::CreateDCSurface()
{
	ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection());

	// Check if emulated surface already exists
	if (surface.emu)
	{
		// Restore DC
		UnsetEmulationGameDC();

		// Check if emulated memory is good
		if (!IsUsingEmulation())
		{
			DeleteEmulatedMemory(&surface.emu);
		}
		else
		{
			// Check if current emulated surface is still ok
			if (DoesDCMatch(surface.emu))
			{
				return DD_OK;
			}

			// Save current emulated surface and prepare for creating a new one.
			if (ShareEmulatedMemory)
			{
				memorySurfaces.push_back(surface.emu);
				surface.emu = nullptr;
			}
			else
			{
				DeleteEmulatedMemory(&surface.emu);
			}
		}
	}

	// If sharing memory than check the shared memory vector for a surface that matches
	if (ShareEmulatedMemory)
	{
		for (auto it = memorySurfaces.begin(); it != memorySurfaces.end(); it++)
		{
			EMUSURFACE* pEmuSurface = *it;

			if (DoesDCMatch(pEmuSurface))
			{
				surface.emu = pEmuSurface;

				it = memorySurfaces.erase(it);

				break;
			}
		}

		if (surface.emu && surface.emu->pBits)
		{
			ZeroMemory(surface.emu->pBits, surface.emu->Size);

			return DD_OK;
		}
	}

	// Check if color masks are needed
	const bool ColorMaskReq = (surface.BitCount == 16 || surface.BitCount == 32) &&
		(surfaceDesc2.ddpfPixelFormat.dwRBitMask || surfaceDesc2.ddpfPixelFormat.dwGBitMask || surfaceDesc2.ddpfPixelFormat.dwBBitMask);

	// Adjust Width to be byte-aligned
	DWORD Width = GetByteAlignedWidth(surfaceDesc2.dwWidth, surface.BitCount);
	DWORD Height = surfaceDesc2.dwHeight;
	DWORD Pitch = ((Width * surface.BitCount + 31) & ~31) / 8;

	Logging::LogDebug() << __FUNCTION__ " (" << this << ") creating emulated surface. Size: " << Width << "x" << Height << " Format: " << surface.Format << " dwCaps: " << surfaceDesc2.ddsCaps;

	// Create new emulated surface structure
	surface.emu = new EMUSURFACE;

	BITMAPINFO* bmi = surface.emu->bmi;

	bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi->bmiHeader.biWidth = Width;
	bmi->bmiHeader.biHeight = -((LONG)Height + (LONG)ExtraHeightPadding);
	bmi->bmiHeader.biPlanes = 1;
	bmi->bmiHeader.biBitCount = (WORD)surface.BitCount;
	bmi->bmiHeader.biSizeImage = Pitch * Height;

	if (surface.BitCount == 8)
	{
		bmi->bmiHeader.biCompression = BI_RGB;

		for (int i = 0; i < 256; i++)
		{
			bmi->bmiColors[i].rgbRed = (BYTE)i;
			bmi->bmiColors[i].rgbGreen = (BYTE)i;
			bmi->bmiColors[i].rgbBlue = (BYTE)i;
			bmi->bmiColors[i].rgbReserved = 0;
		}
	}
	else if (surface.BitCount == 24)
	{
		bmi->bmiHeader.biCompression = BI_RGB;
	}
	else if (ColorMaskReq)
	{
		// BI_BITFIELDS is only valid for 16-bpp and 32-bpp bitmaps.
		bmi->bmiHeader.biCompression = BI_BITFIELDS;

		BITMAPV4HEADER& bmiv4 = *reinterpret_cast<BITMAPV4HEADER*>(surface.emu->bmi);

		bmiv4.bV4Size = sizeof(BITMAPV4HEADER);
		bmiv4.bV4CSType = LCS_sRGB;		// Optional: recommended for standard RGB
		bmiv4.bV4RedMask = surfaceDesc2.ddpfPixelFormat.dwRBitMask;
		bmiv4.bV4GreenMask = surfaceDesc2.ddpfPixelFormat.dwGBitMask;
		bmiv4.bV4BlueMask = surfaceDesc2.ddpfPixelFormat.dwBBitMask;
		bmiv4.bV4AlphaMask = surfaceDesc2.ddpfPixelFormat.dwRGBAlphaBitMask;
	}
	else
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: failed to set bmi colors! " << surface.Format << " " << surface.BitCount);

		DeleteEmulatedMemory(&surface.emu);
		return DDERR_GENERIC;
	}

	// Create a memory DC
	surface.emu->DC = CreateCompatibleDC(nullptr);
	surface.emu->GameDC = CreateCompatibleDC(nullptr);

	if (!surface.emu->DC || !surface.emu->GameDC)
	{
		DWORD Error = GetLastError();
		LOG_LIMIT(100, __FUNCTION__ << " CreateCompatibleDC failed: " << Error);

		DeleteEmulatedMemory(&surface.emu);
		return DDERR_GENERIC;
	}

	// Create DIB section
	surface.emu->bitmap = CreateDIBSection(nullptr, surface.emu->bmi, DIB_RGB_COLORS, &surface.emu->pBits, nullptr, 0);

	if (!surface.emu->bitmap || !surface.emu->pBits)
	{
		DWORD Error = GetLastError();
		LOG_LIMIT(100, __FUNCTION__ << " CreateDIBSection failed: " << Error);

		DeleteEmulatedMemory(&surface.emu);
		return DDERR_GENERIC;
	}

	// Select bitmap into DC
	surface.emu->OldDCObject = SelectObject(surface.emu->DC, surface.emu->bitmap);

	if (!surface.emu->OldDCObject || surface.emu->OldDCObject == HGDI_ERROR)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: failed to replace object in DC!");

		DeleteEmulatedMemory(&surface.emu);
		return DDERR_GENERIC;
	}

	surface.emu->bmi->bmiHeader.biHeight = -(LONG)Height;
	surface.emu->Format = surface.Format;
	surface.emu->Pitch = Pitch;
	surface.emu->Size = Height * Pitch;

	return DD_OK;
}

bool m_IDirectDrawSurfaceX::IsSurface3D() const
{
	if ((surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_3DDEVICE) != 0)
	{
		return true;
	}

	// Need to count older dx surfaces as 3D device cap because these versions didn't use this flag (e.g. The Longest Journey)
	if (IsPrimaryOrBackBuffer() && WrapperInterface3 == nullptr && WrapperInterface4 == nullptr && WrapperInterface7 == nullptr)
	{
		return true;
	}

	return false;
}

// Check surface for alpha channel
bool m_IDirectDrawSurfaceX::HasAlphaChannel(bool UsingColorKey) const
{
	if (surfaceDesc2.ddpfPixelFormat.dwFlags & DDPF_ALPHAPIXELS)
	{
		return true;
	}
	switch (surfaceDesc2.ddpfPixelFormat.dwFourCC)
	{
	case D3DFMT_DXT1:
		// ToDo: maybe need to check if DXT1 texture has alpha bits
	case D3DFMT_DXT2:
	case D3DFMT_DXT3:
	case D3DFMT_DXT4:
	case D3DFMT_DXT5:
		return true;
	}
	if (UsingColorKey)
	{
		return IsColorKeyTexture();
	}
	return false;
}

void m_IDirectDrawSurfaceX::UpdateAttachedDepthStencil(m_IDirectDrawSurfaceX* lpAttachedSurfaceX)
{
	bool HasChanged = false;
	// Verify depth stencil's with and height
	if ((surfaceDesc2.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) == (DDSD_WIDTH | DDSD_HEIGHT) &&
		(surfaceDesc2.dwWidth != lpAttachedSurfaceX->surfaceDesc2.dwWidth || surfaceDesc2.dwHeight != lpAttachedSurfaceX->surfaceDesc2.dwHeight))
	{
		HasChanged = true;
		lpAttachedSurfaceX->surfaceDesc2.dwWidth = surfaceDesc2.dwWidth;
		lpAttachedSurfaceX->surfaceDesc2.dwHeight = surfaceDesc2.dwHeight;
	}
	// Set depth stencil multisampling
	if (surface.MultiSampleType != lpAttachedSurfaceX->surface.MultiSampleType || surface.MultiSampleQuality != lpAttachedSurfaceX->surface.MultiSampleQuality)
	{
		HasChanged = true;
		lpAttachedSurfaceX->surface.MultiSampleType = surface.MultiSampleType;
		lpAttachedSurfaceX->surface.MultiSampleQuality = surface.MultiSampleQuality;
	}
	// If depth stencil changed
	if (HasChanged)
	{
		lpAttachedSurfaceX->ReleaseD9Surface(false, false, false);
	}
	// Set depth stencil
	if (ddrawParent->GetRenderTargetSurface() == this)
	{
		ddrawParent->SetDepthStencilSurface(lpAttachedSurfaceX);
	}
}

void m_IDirectDrawSurfaceX::UpdateSurfaceDesc()
{
	const DWORD LastWidth = surfaceDesc2.dwWidth;
	const DWORD LastHeight = surfaceDesc2.dwHeight;

	if (FAILED(CheckInterface(__FUNCTION__, false, false, false)))
	{
		return;
	}

	// Get surface flags
	bool IsResolutionChanged = false;
	{
		DWORD Flags = surfaceDesc2.dwFlags;
		if (ShouldResetDisplayFlags)
		{
			Flags &= ~ResetDisplayFlags;
		}

		// Add missing flags
		if ((Flags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) != (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) ||
			((Flags & DDSD_REFRESHRATE) && !surfaceDesc2.dwRefreshRate))
		{
			// Get resolution
			DWORD Width, Height, RefreshRate, BPP;
			ddrawParent->GetSurfaceDisplay(Width, Height, BPP, RefreshRate);

			// Set Height and Width
			if (Width && Height &&
				(Flags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT))
			{
				ResetDisplayFlags |= DDSD_WIDTH | DDSD_HEIGHT;
				Flags |= DDSD_WIDTH | DDSD_HEIGHT;
				surfaceDesc2.dwFlags |= DDSD_WIDTH | DDSD_HEIGHT;
				surfaceDesc2.dwWidth = Width;
				surfaceDesc2.dwHeight = Height;
				surfaceDesc2.lPitch = 0;
			}
			// Set Refresh Rate
			if (RefreshRate && ((Flags & DDSD_REFRESHRATE) || IsPrimaryOrBackBuffer()))
			{
				Flags |= DDSD_REFRESHRATE;
				surfaceDesc2.dwFlags |= DDSD_REFRESHRATE;
				surfaceDesc2.dwRefreshRate = RefreshRate;
			}
			// Set PixelFormat
			if (BPP && !(Flags & DDSD_PIXELFORMAT))
			{
				ResetDisplayFlags |= DDSD_PIXELFORMAT;
				Flags |= DDSD_PIXELFORMAT;
				surfaceDesc2.dwFlags |= DDSD_PIXELFORMAT;
				ddrawParent->GetDisplayPixelFormat(surfaceDesc2.ddpfPixelFormat, BPP);
				surfaceDesc2.lPitch = 0;
			}
		}
		IsResolutionChanged = (LastWidth != surfaceDesc2.dwWidth || LastHeight != surfaceDesc2.dwHeight) && (surfaceDesc2.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) == (DDSD_WIDTH | DDSD_HEIGHT);

		// Reset MipMap level pitch
		if (IsResolutionChanged && MipMaps.size())
		{
			for (auto& entry : MipMaps)
			{
				entry.dwWidth = 0;
				entry.dwHeight = 0;
				entry.lPitch = 0;
			}
		}

		// Clear reset flag
		if ((Flags & ResetDisplayFlags) == ResetDisplayFlags)
		{
			ShouldResetDisplayFlags = false;
		}
	}
	// Remove surface memory pointer
	if (!surface.UsingSurfaceMemory)
	{
		surfaceDesc2.dwFlags &= ~DDSD_LPSURFACE;
		surfaceDesc2.lpSurface = nullptr;
	}
	// Unset lPitch
	if ((((surfaceDesc2.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) != (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) ||
		!(surfaceDesc2.dwFlags & DDSD_PITCH)) && !(surfaceDesc2.dwFlags & DDSD_LINEARSIZE)) || !surfaceDesc2.lPitch)
	{
		surfaceDesc2.dwFlags &= ~(DDSD_PITCH | DDSD_LINEARSIZE);
		surfaceDesc2.lPitch = 0;
	}
	// Set lPitch
	if ((surfaceDesc2.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) == (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) &&
		!(surfaceDesc2.dwFlags & DDSD_LINEARSIZE) && !(surfaceDesc2.dwFlags & DDSD_PITCH))
	{
		DWORD Pitch = ComputePitch(GetDisplayFormat(surfaceDesc2.ddpfPixelFormat), surfaceDesc2.dwWidth, surfaceDesc2.dwHeight);
		if (Pitch)
		{
			surfaceDesc2.dwFlags |= DDSD_PITCH;
			surfaceDesc2.lPitch = Pitch;
		}
	}
	// Set surface format
	if (surface.Format == D3DFMT_UNKNOWN && (surfaceDesc2.dwFlags & DDSD_PIXELFORMAT))
	{
		surface.Format = GetDisplayFormat(surfaceDesc2.ddpfPixelFormat);
	}
	// Set attached stencil surface size
	if (IsResolutionChanged)
	{
		// Also fixes up the depth Stencil
		m_IDirectDrawSurfaceX* lpAttachedSurfaceX = GetAttachedDepthStencil();

		// Reset depth stencil if needed
		if (ddrawParent->GetDepthStencilSurface() == lpAttachedSurfaceX)
		{
			ddrawParent->SetDepthStencilSurface(lpAttachedSurfaceX);
		}
	}
}

void m_IDirectDrawSurfaceX::SetAsRenderTarget()
{
	if (!surface.CanBeRenderTarget)
	{
		surface.CanBeRenderTarget = true;
		if (surface.Surface || surface.Texture)
		{
			CreateD9Surface();
		}
		if (!AttachedSurfaceMap.empty())
		{
			for (const auto& entry : AttachedSurfaceMap)
			{
				if (entry.pSurface->IsPrimaryOrBackBuffer() && entry.pSurface->IsSurface3D() && !entry.pSurface->IsRenderTarget())
				{
					entry.pSurface->SetAsRenderTarget();
				}
			}
		}
	}
}

DWORD m_IDirectDrawSurfaceX::GetAttachedDepthStencilZBits()
{
	m_IDirectDrawSurfaceX* lpAttachedSurfaceX = GetAttachedDepthStencil();
	if (lpAttachedSurfaceX)
	{
		DWORD ZMask = lpAttachedSurfaceX->surfaceDesc2.ddpfPixelFormat.dwZBitMask;
		DWORD ZBits = 0;
		while (ZMask)
		{
			ZBits += (ZMask & 1);
			ZMask >>= 1;
		}
		return max(ZBits, 15);
	}
	return 16; // safe default
}

void m_IDirectDrawSurfaceX::ClearUsing3DFlag()
{
	Using3D = false;

	if (surface.CanBeRenderTarget)
	{
		surface.CanBeRenderTarget = false;
		if (surface.Surface || surface.Texture)
		{
			CreateD9Surface();
		}
		if (!AttachedSurfaceMap.empty())
		{
			for (const auto& entry : AttachedSurfaceMap)
			{
				if (entry.pSurface->IsPrimaryOrBackBuffer() && entry.pSurface->IsRenderTarget())
				{
					entry.pSurface->ClearUsing3DFlag();
				}
			}
		}
	}
}

void m_IDirectDrawSurfaceX::ReleaseD9Surface(bool BackupData, bool ResetSurface, bool IsDeviceLost)
{
	ScopedCriticalSection ThreadLock(GetCriticalSection(), Config.Dd7to9);

	// Check if surface is busy
	if (IsSurfaceBusy())
	{
		Logging::Log() << __FUNCTION__ << " Warning: surface still in use! Locked: " << IsSurfaceLocked() << " DC: " << IsSurfaceInDC() << " Blt: " << IsSurfaceBlitting();
	}

	// Release DC levels (before releasing surface)
	for (auto& entry : GetDCLevel)
	{
		if (entry.second)
		{
			ReleaseDC(entry.second, entry.first);
			entry.second = nullptr;
		}
	}

	// Restore DC
	UnsetEmulationGameDC();

	// Unlock surface (before releasing)
	for (auto& entry : LockedLevel)
	{
		if (entry.second.IsLocked)
		{
			UnLockD3d9Surface(entry.first);
			entry.second.IsLocked = false;
			entry.second.LockedWithID = 0;
			entry.second.LockRectList.clear();
		}
	}

	IsInBlt = false;
	IsInBltBatch = false;
	LockedLevel[0].IsLocked = false;
	GetDCLevel[0] = nullptr;
	IsInFlip = false;

	// Mark content of surface changed
	if (CanSurfaceBeLost())
	{
		for (UINT x = 0; x < MaxMipMapLevel + 1; x++)
		{
			// Expire volitile private data
			ExpireVolatilePrivateData(x);

			// Update Uniqueness Value
			ChangeUniquenessValue(x);
		}
	}

	if (IsDeviceLost)
	{
		MarkSurfaceLost();
	}

	const bool ShouldReleaseMainSurface = (!ResetSurface || IsD9UsingVideoMemory());

	// Backup d3d9 surface texture
	if (BackupData)
	{
		if ((surface.Surface || surface.Texture) &&
			surface.HasData && ShouldReleaseMainSurface &&
			!(IsDepthStencil() || (surface.Usage & D3DUSAGE_DEPTHSTENCIL)))
		{
			if (!IsUsingEmulation() && LostDeviceBackup.empty())
			{
				for (UINT Level = 0; Level < ((IsMipMapAutogen() || !MaxMipMapLevel) ? 1 : MaxMipMapLevel); Level++)
				{
					// Check if render target should use shadow
					if (ShouldUseShadowSurface(Level, false))
					{
						SetRenderTargetShadow();
					}

					D3DLOCKED_RECT LockRect = {};
					if (FAILED(LockD3d9Surface(&LockRect, nullptr, D3DLOCK_READONLY, Level)))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: failed to backup surface data!");
						break;
					}

					D3DSURFACE_DESC Desc = {};
					if (FAILED(surface.Surface ? surface.Surface->GetDesc(&Desc) : surface.Texture->GetLevelDesc(GetD9MipMapLevel(Level), &Desc)))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get surface desc!");
						break;
					}

					Logging::LogDebug() << __FUNCTION__ << " Storing Direct3D9 texture surface data: " << Desc.Format;

					size_t size = GetSurfaceSize(Desc.Format, Desc.Width, Desc.Height, LockRect.Pitch);

					DDBACKUP entry;
					LostDeviceBackup.push_back(entry);
					if (size && LockRect.pBits && LostDeviceBackup.size() > Level)
					{
						LostDeviceBackup[Level].Format = Desc.Format;
						LostDeviceBackup[Level].Width = Desc.Width;
						LostDeviceBackup[Level].Height = Desc.Height;
						LostDeviceBackup[Level].Pitch = LockRect.Pitch;
						LostDeviceBackup[Level].Bits.resize(size);

						memcpy(LostDeviceBackup[Level].Bits.data(), LockRect.pBits, size);
					}
					else
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: mismatch in LostDeviceBackup data structure!");
					}

					UnLockD3d9Surface(Level);
				}
			}
		}
	}

	// Check if surface is render target or depth stencil
	if (ddrawParent &&
		(ddrawParent->GetRenderTargetSurface() == this || ddrawParent->GetDepthStencilSurface() == this))
	{
		ddrawParent->ClearRenderTarget();
	}

	ReleaseD9AuxiliarySurfaces(ResetSurface);

	// Release d3d9 3D surface
	if (surface.Surface && ShouldReleaseMainSurface)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 surface";
		ULONG ref = surface.Surface->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'surface3D' " << ref;
		}
		surface.Surface = nullptr;
	}

	// Release d3d9 surface texture
	if (surface.Texture && ShouldReleaseMainSurface)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 texture surface";
		ULONG ref = surface.Texture->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'surfaceTexture' " << ref;
		}
		surface.Texture = nullptr;
	}

	// Reset display flags
	if (ResetDisplayFlags && !ResetSurface)
	{
		ShouldResetDisplayFlags = true;
	}

	if (surfaceDesc2.dwFlags & DDSD_REFRESHRATE)
	{
		surfaceDesc2.dwRefreshRate = 0;
	}
}

void m_IDirectDrawSurfaceX::ReleaseD9AuxiliarySurfaces(bool ResetSurface)
{
	// Release d3d9 shadow surface when surface is released
	if (surface.Shadow && (!ResetSurface || !surface.Surface))
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 surface";
		ULONG ref = surface.Shadow->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'surface.Shadow' " << ref;
		}
		surface.Shadow = nullptr;
		surface.UsingShadowSurface = false;
		surface.LastShadowUSN = 0;
	}

	// Release d3d9 tmp shadow surface when surface is released
	if (tmpVideoMem.Surface)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 tmpVideoMem surface";
		ULONG ref = tmpVideoMem.Surface->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'tmpVideoMem.Surface' " << ref;
		}
		tmpVideoMem.Surface = nullptr;
	}
	if (tmpVideoMem.Texture)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 tmpVideoMem texture";
		ULONG ref = tmpVideoMem.Texture->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'tmpVideoMem.Texture' " << ref;
		}
		tmpVideoMem.Texture = nullptr;
	}
	if (tmpSystemMem.Offscreen)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 tmpSystemMem offscreen";
		ULONG ref = tmpSystemMem.Offscreen->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'tmpSystemMem.Offscreen' " << ref;
		}
		tmpSystemMem.Offscreen = nullptr;
		tmpSystemMem.OffscreenFormat = D3DFMT_UNKNOWN;
	}

	// Release primary display texture
	if (PrimaryDisplayTexture)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 primary display texture";
		ULONG ref = PrimaryDisplayTexture->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'PrimaryDisplayTexture' " << ref;
		}
		PrimaryDisplayTexture = nullptr;
	}

	// Release d3d9 palette surface texture
	if (primary.PaletteTexture && !ResetSurface)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 palette texture surface";
		ULONG ref = primary.PaletteTexture->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'paletteTexture' " << ref;
		}
		primary.PaletteTexture = nullptr;
	}

	// Release d3d9 color keyed surface texture
	if (surface.DrawTexture && (!ResetSurface || IsD9UsingVideoMemory()))
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 DrawTexture surface";
		ULONG ref = surface.DrawTexture->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'DrawTexture' " << ref;
		}
		surface.DrawTexture = nullptr;
	}

	// Release d3d9 context surface
	if (surface.Context)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 context surface";
		ULONG ref = surface.Context->Release();
		if (ref > 1)	// Ref count is higher becasue it is a surface of 'surfaceTexture'
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'contextSurface' " << ref;
		}
		surface.Context = nullptr;
	}

	// Release d3d9 palette context texture
	if (surface.DisplayContext)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 palette context texture";
		ULONG ref = surface.DisplayContext->Release();
		if (ref > 1)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'paletteDisplaySurface' " << ref;
		}
		surface.DisplayContext = nullptr;
	}

	// Release d3d9 palette display texture
	if (surface.DisplayTexture)
	{
		Logging::LogDebug() << __FUNCTION__ << " Releasing Direct3D9 palette display texture";
		ULONG ref = surface.DisplayTexture->Release();
		if (ref)
		{
			Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'paletteDisplayTexture' " << ref;
		}
		surface.DisplayTexture = nullptr;
	}
}

void m_IDirectDrawSurfaceX::ReleaseDCSurface()
{
	if (surface.emu)
	{
		ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection());

		if (!ShareEmulatedMemory || !IsUsingEmulation())
		{
			DeleteEmulatedMemory(&surface.emu);
		}
		else
		{
			memorySurfaces.push_back(surface.emu);
			surface.emu = nullptr;
		}
	}
}

HRESULT m_IDirectDrawSurfaceX::PresentSurface(LPRECT lpDestRect, bool IsSkipScene, bool SkipCriticalSection)
{
	// Check for device interface
	CheckCreateInterface(this, __FUNCTION__, true, true, true);

	// Check if scene should be skipped
	if ((IsSkipScene && !SceneReady) || IsPresentRunning)
	{
		Logging::LogDebug() << __FUNCTION__ << " Skipping scene!";
		return DD_OK;
	}
	// Check if is not primary surface
	else if (!IsPrimarySurface())
	{
		if (SceneReady && !IsPresentRunning)
		{
			m_IDirectDrawSurfaceX* lpDDSrcSurfaceX = ddrawParent->GetPrimarySurface();
			if (lpDDSrcSurfaceX)
			{
				return lpDDSrcSurfaceX->PresentSurface(lpDestRect, IsSkipScene, false);
			}
		}
		return DD_OK;
	}

	// Set scene ready
	SceneReady = true;

	ScopedCriticalSection ThreadLock(GetCriticalSection(), !SkipCriticalSection);

	// Set present flag
	ScopedFlagSet ScopedFlag(IsPresentRunning);

	// Check interface after critical section
	CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

	// Check if surface is locked or has an open DC
	if (IsSurfaceBusy())
	{
		Logging::LogDebug() << __FUNCTION__ << " Surface is busy!";
		return DDERR_SURFACEBUSY;
	}

	// Check if device is inscene
	if (ddrawParent->IsInScene())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: is in Direct3D scene already! PresentToWindow: " << ShouldPresentToWindow(true));
		return DDERR_GENERIC;
	}

	// Present to d3d9
	HRESULT hr = ddrawParent->PresentScene(this, lpDestRect);
	if (FAILED(hr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: failed to present 2D scene!");
	}

	return hr;
}

void m_IDirectDrawSurfaceX::ResetSurfaceDisplay()
{
	if (ResetDisplayFlags)
	{
		ReleaseD9Surface(true, false, false);
	}
}

bool m_IDirectDrawSurfaceX::CheckCoordinates(RECT& OutRect, LPRECT lpInRect, LPDDSURFACEDESC2 lpDDSurfaceDesc2)
{
	if (!lpDDSurfaceDesc2)
	{
		lpDDSurfaceDesc2 = &surfaceDesc2;
	}

	// Check device coordinates
	if (!lpDDSurfaceDesc2->dwWidth || !lpDDSurfaceDesc2->dwHeight)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface has no size!");
		return false;
	}

	if (lpInRect)
	{
		OutRect.left = lpInRect->left;
		OutRect.top = lpInRect->top;
		OutRect.right = lpInRect->right;
		OutRect.bottom = lpInRect->bottom;
	}
	else
	{
		OutRect.left = 0;
		OutRect.top = 0;
		OutRect.right = lpDDSurfaceDesc2->dwWidth;
		OutRect.bottom = lpDDSurfaceDesc2->dwHeight;
	}

	if (OutRect.left < 0)
	{
		OutRect.left = 0;
	}

	if (OutRect.right < 0)
	{
		OutRect.right = 0;
	}

	if (OutRect.top < 0)
	{
		OutRect.top = 0;
	}

	if (OutRect.bottom < 0)
	{
		OutRect.bottom = 0;
	}

	if (OutRect.left > (LONG)lpDDSurfaceDesc2->dwWidth)
	{
		OutRect.left = lpDDSurfaceDesc2->dwWidth;
	}

	if (OutRect.right > (LONG)lpDDSurfaceDesc2->dwWidth)
	{
		OutRect.right = lpDDSurfaceDesc2->dwWidth;
	}

	if (OutRect.top > (LONG)lpDDSurfaceDesc2->dwHeight)
	{
		OutRect.top = lpDDSurfaceDesc2->dwHeight;
	}

	if (OutRect.bottom > (LONG)lpDDSurfaceDesc2->dwHeight)
	{
		OutRect.bottom = lpDDSurfaceDesc2->dwHeight;
	}

	return OutRect.left < OutRect.right && OutRect.top < OutRect.bottom;
}

void m_IDirectDrawSurfaceX::LockEmuLock(LPRECT lpDestRect, LPDDSURFACEDESC2 lpDDSurfaceDesc)
{
	// Only works if entire surface is locked
	if (!lpDDSurfaceDesc || !lpDDSurfaceDesc->lPitch || (lpDestRect && lpDestRect->top != 0 && lpDestRect->left != 0))
	{
		return;
	}

	DWORD BBP = surface.BitCount;
	LONG NewPitch = (BBP / 8) * lpDDSurfaceDesc->dwWidth;

	bool LockOffPlain = Config.DdrawEmulateLock;
	bool LockByteAlign = (Config.DdrawFixByteAlignment && lpDDSurfaceDesc->lPitch != NewPitch);

	// Emulate lock for offscreen surfaces
	if ((BBP == 8 || BBP == 16 || BBP == 24 || BBP == 32) && (LockOffPlain || LockByteAlign))
	{
		// Set correct pitch
		NewPitch = LockByteAlign ? NewPitch : lpDDSurfaceDesc->lPitch;

		// Store old variables
		EmuLock.Locked = true;
		EmuLock.Addr = lpDDSurfaceDesc->lpSurface;
		EmuLock.Pitch = lpDDSurfaceDesc->lPitch;
		EmuLock.NewPitch = NewPitch;
		EmuLock.BBP = BBP;
		EmuLock.Width = lpDDSurfaceDesc->dwWidth;
		EmuLock.Height = lpDDSurfaceDesc->dwHeight;

		// Update surface memory and pitch
		size_t Size = NewPitch * (lpDDSurfaceDesc->dwHeight + ExtraHeightPadding);
		if (EmuLock.Mem.size() < Size)
		{
			EmuLock.Mem.resize(Size);
		}
		lpDDSurfaceDesc->lpSurface = EmuLock.Mem.data();
		lpDDSurfaceDesc->lPitch = NewPitch;

		// Copy surface data to memory
		BYTE* InAddr = (BYTE*)EmuLock.Addr;
		DWORD InPitch = EmuLock.Pitch;
		BYTE* OutAddr = EmuLock.Mem.data();
		DWORD OutPitch = EmuLock.NewPitch;
		size_t MemWidth = (EmuLock.BBP / 8) * EmuLock.Width;
		for (DWORD x = 0; x < EmuLock.Height; x++)
		{
			memcpy(OutAddr, InAddr, MemWidth);
			InAddr += InPitch;
			OutAddr += OutPitch;
		}

		// Mark as byte align locked
		WasBitAlignLocked = LockByteAlign;
	}
}

void m_IDirectDrawSurfaceX::UnlockEmuLock()
{
	if (EmuLock.Locked && EmuLock.Addr)
	{
		// Copy memory back to surface
		BYTE* InAddr = EmuLock.Mem.data();
		DWORD InPitch = EmuLock.NewPitch;
		BYTE* OutAddr = (BYTE*)EmuLock.Addr;
		DWORD OutPitch = EmuLock.Pitch;
		size_t MemWidth = (EmuLock.BBP / 8) * EmuLock.Width;
		for (DWORD x = 0; x < EmuLock.Height; x++)
		{
			memcpy(OutAddr, InAddr, MemWidth);
			InAddr += InPitch;
			OutAddr += OutPitch;
		}

		EmuLock.Locked = false;
		EmuLock.Addr = nullptr;
	}
}

void m_IDirectDrawSurfaceX::RestoreScanlines(LASTLOCK& LLock) const
{
	DWORD ByteCount = surface.BitCount / 8;
	DWORD RectWidth = LLock.Rect.right - LLock.Rect.left;
	DWORD RectHeight = LLock.Rect.bottom - LLock.Rect.top;

	if (!IsPrimaryOrBackBuffer() || !LLock.LockedRect.pBits ||
		!ByteCount || ByteCount > 4 || RectWidth != EmuScanLine.ScanlineWidth)
	{
		return;
	}

	DWORD size = RectWidth * ByteCount;
	BYTE* DestBuffer = (BYTE*)LLock.LockedRect.pBits;

	// Restore even scanlines
	if (EmuScanLine.bEvenScanlines)
	{
		constexpr DWORD Starting = 0;
		DestBuffer += LLock.LockedRect.Pitch * Starting;

		for (DWORD y = Starting; y < RectHeight; y = y + 2)
		{
			memcpy(DestBuffer, EmuScanLine.EvenScanLine.data(), size);
			DestBuffer += LLock.LockedRect.Pitch * 2;
		}
	}
	// Restore odd scanlines
	else if (EmuScanLine.bOddScanlines)
	{
		constexpr DWORD Starting = 1;
		DestBuffer += LLock.LockedRect.Pitch * Starting;

		for (DWORD y = Starting; y < RectHeight; y = y + 2)
		{
			memcpy(DestBuffer, EmuScanLine.OddScanLine.data(), size);
			DestBuffer += LLock.LockedRect.Pitch * 2;
		}
	}
}

void m_IDirectDrawSurfaceX::RemoveScanlines(LASTLOCK& LLock)
{
	DWORD ByteCount = surface.BitCount / 8;
	DWORD RectWidth = LLock.Rect.right - LLock.Rect.left;
	DWORD RectHeight = LLock.Rect.bottom - LLock.Rect.top;

	// Reset scanline flags
	bool LastSet = (EmuScanLine.bEvenScanlines || EmuScanLine.bOddScanlines);
	EmuScanLine.bOddScanlines = false;
	EmuScanLine.bEvenScanlines = false;

	if (!IsPrimaryOrBackBuffer() || !LLock.LockedRect.pBits ||
		!ByteCount || ByteCount > 4 || RectHeight < 100)
	{
		return;
	}

	DWORD size = EmuScanLine.ScanlineWidth * ByteCount;
	if (EmuScanLine.EvenScanLine.size() < size || EmuScanLine.OddScanLine.size() < size)
	{
		EmuScanLine.EvenScanLine.resize(size);
		EmuScanLine.OddScanLine.resize(size);
	}
	EmuScanLine.ScanlineWidth = RectWidth;

	BYTE* DestBuffer = (BYTE*)LLock.LockedRect.pBits;

	// Check if video has scanlines
	for (DWORD y = 0; y < RectHeight; y++)
	{
		// Check for even scanlines
		if (y % 2 == 0)
		{
			if (y == 0)
			{
				EmuScanLine.bEvenScanlines = true;
				memcpy(EmuScanLine.EvenScanLine.data(), DestBuffer, size);
			}
			else if (EmuScanLine.bEvenScanlines)
			{
				EmuScanLine.bEvenScanlines = (memcmp(EmuScanLine.EvenScanLine.data(), DestBuffer, size) == 0);
			}
		}
		// Check for odd scanlines
		else
		{
			if (y == 1)
			{
				EmuScanLine.bOddScanlines = true;
				memcpy(EmuScanLine.OddScanLine.data(), DestBuffer, size);
			}
			else if (EmuScanLine.bOddScanlines)
			{
				EmuScanLine.bOddScanlines = (memcmp(EmuScanLine.OddScanLine.data(), DestBuffer, size) == 0);
			}
		}
		// Exit if no scanlines found
		if (!EmuScanLine.bOddScanlines && !EmuScanLine.bEvenScanlines)
		{
			break;
		}
		DestBuffer += LLock.LockedRect.Pitch;
	}

	// If all scanlines are set then do nothing
	if (!LastSet && EmuScanLine.bEvenScanlines && EmuScanLine.bOddScanlines)
	{
		EmuScanLine.bEvenScanlines = false;
		EmuScanLine.bOddScanlines = false;
	}

	// Reset destination buffer
	DestBuffer = (BYTE*)LLock.LockedRect.pBits;

	// Double even scanlines
	if (EmuScanLine.bEvenScanlines)
	{
		constexpr DWORD Starting = 0;
		DestBuffer += LLock.LockedRect.Pitch * Starting;

		for (DWORD y = Starting; y < RectHeight - 1; y = y + 2)
		{
			memcpy(DestBuffer, DestBuffer + LLock.LockedRect.Pitch, size);
			DestBuffer += LLock.LockedRect.Pitch * 2;
		}
	}
	// Double odd scanlines
	else if (EmuScanLine.bOddScanlines)
	{
		constexpr DWORD Starting = 1;
		DestBuffer += LLock.LockedRect.Pitch * Starting;

		for (DWORD y = Starting; y < RectHeight; y = y + 2)
		{
			memcpy(DestBuffer, DestBuffer - LLock.LockedRect.Pitch, size);
			DestBuffer += LLock.LockedRect.Pitch * 2;
		}
	}
}

void m_IDirectDrawSurfaceX::SetFailoverAlphaBits(LASTLOCK& LLock) const
{
	if (!LLock.LockedRect.pBits || !LLock.LockedRect.Pitch)
	{
		return;
	}

	LONG RectWidth = LLock.Rect.right - LLock.Rect.left;
	LONG RectHeight = LLock.Rect.bottom - LLock.Rect.top;

	if (RectWidth <= 0 || RectHeight <= 0)
	{
		return;
	}

	BYTE* DestBuffer = (BYTE*)LLock.LockedRect.pBits;

	if (surface.Format == D3DFMT_X1R5G5B5)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: Filling alpha bit on fail-over surfaces may cause slowdowns!");

		for (LONG y = 0; y < RectHeight; y++)
		{
			WORD* row = (WORD*)(DestBuffer + y * LLock.LockedRect.Pitch);

			for (LONG x = 0; x < RectWidth; x++)
			{
				row[x] |= 0x8000; // Set alpha bit (bit 15)
			}
		}
	}
	else if (surface.Format == D3DFMT_X4R4G4B4)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: Filling alpha bits on fail-over surfaces may cause slowdowns!");

		for (LONG y = 0; y < RectHeight; y++)
		{
			WORD* row = (WORD*)(DestBuffer + y * LLock.LockedRect.Pitch);

			for (LONG x = 0; x < RectWidth; x++)
			{
				row[x] |= 0xF000; // Set alpha bits
			}
		}
	}
	else if (surface.Format == D3DFMT_X8R8G8B8 || surface.Format == D3DFMT_X8B8G8R8)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: Filling alpha bits on fail-over surfaces may cause slowdowns!");

		for (LONG y = 0; y < RectHeight; y++)
		{
			DWORD* row = (DWORD*)(DestBuffer + y * LLock.LockedRect.Pitch);

			for (LONG x = 0; x < RectWidth; x++)
			{
				row[x] |= 0xFF000000; // Set alpha bits
			}
		}
	}
}

HRESULT m_IDirectDrawSurfaceX::LockEmulatedSurface(D3DLOCKED_RECT* pLockedRect, LPRECT lpDestRect) const
{
	if (!pLockedRect)
	{
		return DDERR_GENERIC;
	}
	if (!IsUsingEmulation())
	{
		pLockedRect->Pitch = 0;
		pLockedRect->pBits = nullptr;
		return DDERR_GENERIC;
	}

	pLockedRect->Pitch = surface.emu->Pitch;
	pLockedRect->pBits = (lpDestRect) ? (void*)((DWORD)surface.emu->pBits + ((lpDestRect->top * pLockedRect->Pitch) + (lpDestRect->left * (surface.BitCount / 8)))) : surface.emu->pBits;

	return DD_OK;
}

void m_IDirectDrawSurfaceX::PrepareRenderTarget()
{
	if (surface.UsingShadowSurface && surface.Shadow)
	{
		if (surface.LastShadowUSN == surface.SurfaceUSN)
		{
			surface.UsingShadowSurface = false;
			return;
		}
		else if (SUCCEEDED((*d3d9Device)->UpdateSurface(surface.Shadow, nullptr, Get3DSurface(), nullptr)))
		{
			surface.UsingShadowSurface = false;
			surface.LastShadowUSN = surface.SurfaceUSN;
			return;
		}
		LOG_LIMIT(100, __FUNCTION__ << " Error: failed to update render target!");
	}
}

void m_IDirectDrawSurfaceX::SetRenderTargetShadow()
{
	if (!surface.UsingShadowSurface)
	{
		// Create shadow surface
		if (!surface.Shadow && (surface.Surface || surface.Texture) && (surface.Usage & D3DUSAGE_RENDERTARGET))
		{
			D3DSURFACE_DESC Desc;
			if (FAILED(surface.Surface ? surface.Surface->GetDesc(&Desc) : surface.Texture->GetLevelDesc(0, &Desc)) ||
				FAILED((*d3d9Device)->CreateOffscreenPlainSurface(Desc.Width, Desc.Height, Desc.Format, D3DPOOL_SYSTEMMEM, &surface.Shadow, nullptr)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create shadow surface. Size: " << surface.Width << "x" << surface.Height << " Format: " << surface.Format << " dwCaps: " << surfaceDesc2.ddsCaps);
				return;
			}
		}
		if (surface.Shadow)
		{
			if (surface.LastShadowUSN == surface.SurfaceUSN)
			{
				surface.UsingShadowSurface = true;
				return;
			}
			else if (SUCCEEDED((*d3d9Device)->GetRenderTargetData(Get3DSurface(), surface.Shadow)))
			{
				surface.UsingShadowSurface = true;
				surface.LastShadowUSN = surface.SurfaceUSN;
				return;
			}
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get render target data!");
		}
	}
}

void m_IDirectDrawSurfaceX::ExpireVolatilePrivateData(DWORD MipMapLevel)
{
	auto item = PrivateDataMap.find(MipMapLevel);
	if (item != PrivateDataMap.end())
	{
		for (auto& [guid, entry] : item->second.Data)
		{
			if ((entry.Flags & DDSPD_VOLATILE) && !entry.Expired)
			{
				// Release IUnknown pointer if present
				ReleaseIUnknownPrivateData(entry);

				// Mark as expired
				entry.Expired = true;
				entry.Data.clear();
			}
		}
	}
}

void m_IDirectDrawSurfaceX::ReleaseIUnknownPrivateData(PRIVATE_DATA_ENTRY& Data)
{
	// Release IUnknown pointer if present
	if (Data.Flags & DDSPD_IUNKNOWNPOINTER)
	{
		IUnknown* pUnk = reinterpret_cast<IUnknown*>(*(DWORD_PTR*)Data.Data.data());
		if (pUnk)
		{
			pUnk->Release();
		}
		Data.Flags &= ~DDSPD_IUNKNOWNPOINTER;	// To prevent second release
	}
}

void m_IDirectDrawSurfaceX::SetDirtyFlag(DWORD MipMapLevel)
{
	const bool AutoMipMap = IsMipMapAutogen();

	if (MipMapLevel == 0)
	{
		if (IsPrimarySurface() && ddrawParent && !ddrawParent->IsInScene())
		{
			dirtyFlag = true;
		}
		surface.IsDirtyFlag = true;
		surface.HasData = true;
		surface.IsDrawTextureDirty = true;
		IsMipMapReadyToUse = (AutoMipMap || MipMaps.empty());

		surface.SurfaceUSN++;
		CurrentSurfaceUSN++;
	}
	else if (!AutoMipMap && MipMapLevel <= MipMaps.size())
	{
		MipMaps[MipMapLevel - 1].MipMapUSN++;

		CheckMipMapLevelGen();
	}

	// Update Uniqueness Value
	ChangeUniquenessValue(MipMapLevel);

	// Expire volitile private data
	ExpireVolatilePrivateData(MipMapLevel);
}

void m_IDirectDrawSurfaceX::ClearDirtyFlags()
{
	// Reset dirty flag
	dirtyFlag = false;
	surface.IsDirtyFlag = false;

	// Reset scene ready
	SceneReady = false;
}

bool m_IDirectDrawSurfaceX::CanSurfaceBeLost() const
{
	if ((surface.Surface || surface.Texture) && (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) && !IsSurfaceManaged())
	{
		return true;
	}
	return false;
}

void m_IDirectDrawSurfaceX::MarkSurfaceLost()
{
	if (CanSurfaceBeLost())
	{
		IsSurfaceLost = true;
	}
}

void m_IDirectDrawSurfaceX::ClearSurfaceLostFlag()
{
	IsSurfaceLost = false;

	if (ComplexRoot)
	{
		m_IDirectDrawSurfaceX* lpTargetSurface = this;
		do {
			// Loop through each child surface
			m_IDirectDrawSurfaceX* lpLastTargetSurface = lpTargetSurface;
			for (const auto& it : lpTargetSurface->AttachedSurfaceMap)
			{
				if (it.pSurface->ComplexChild)
				{
					it.pSurface->IsSurfaceLost = false;
					lpTargetSurface = it.pSurface;
					break;
				}
			}

			// Stop looping when no more children are found
			if (!lpTargetSurface || lpTargetSurface == this || lpTargetSurface == lpLastTargetSurface)
			{
				break;
			}

		} while (true);
	}
}

HRESULT m_IDirectDrawSurfaceX::RestoreD9Surface()
{
	if (FAILED(CheckInterface(__FUNCTION__, true, true, false)))
	{
		return DDERR_WRONGMODE;
	}

	ClearSurfaceLostFlag();

	return DD_OK;
}

bool m_IDirectDrawSurfaceX::CheckRectforSkipScene(RECT& DestRect)
{
	bool isSingleLine = (DestRect.bottom - DestRect.top == 1);	// Only handles horizontal lines at this point

	return Config.DdrawRemoveInterlacing ? isSingleLine : false;
}

void m_IDirectDrawSurfaceX::ComputeSurfaceWrites()
{
	DWORD PresentUSN = 0;
	if (ddrawParent)
	{
		PresentUSN = ddrawParent->GetPresentUSN();
	}

	if (surface.LastPresentUSN != PresentUSN)
	{
		surface.SurfaceWrites = 0;
		surface.LastPresentUSN = PresentUSN;
	}
	surface.SurfaceWrites++;
}

void m_IDirectDrawSurfaceX::BeginWritePresent(bool IsSkipScene)
{
	// Check if data needs to be presented before write
	if (dirtyFlag && !ShouldWriteToGDI())
	{
		if (FAILED(PresentSurface(nullptr, IsSkipScene, false)))
		{
			PresentOnUnlock = true;
		}
	}
}

void m_IDirectDrawSurfaceX::EndWriteSyncSurfaces(LPRECT lpDestRect, DWORD MipMapLevel, bool EndWriteSurfaceSync)
{
	// Keep surface insync
	if (EndWriteSurfaceSync && MipMapLevel == 0)
	{
		// Copy emulated surface to real surface
		if (IsUsingEmulation())
		{
			CopyFromEmulatedSurface(lpDestRect);
		}

		// Pre-populate draw texture
		if (Using3D && IsSurfaceTexture() && IsColorKeyTexture() && !IsPrimaryOrBackBuffer() && !IsRenderTarget())
		{
			GetD9DrawTexture();
		}
	}

	// Set dirty flag
	SetDirtyFlag(MipMapLevel);
}

void m_IDirectDrawSurfaceX::EndWritePresent(LPRECT lpDestRect, DWORD MipMapLevel, bool SetVsync, bool IsSkipScene, bool SkipCriticalSection)
{
	// Set vertical sync wait timer
	if (SetVsync)
	{
		ddrawParent->SetVsync();
	}

	if (MipMapLevel == 0)
	{
		// Handle overlays
		PresentOverlay(lpDestRect);

		if (ShouldWriteToGDI())
		{
			if (IsPrimaryOrBackBuffer())
			{
				CopyEmulatedSurfaceToGDI(lpDestRect);
			}
		}
		// Present surface after each draw unless removing interlacing
		else if (PresentOnUnlock || !Config.DdrawRemoveInterlacing)
		{
			PresentSurface(lpDestRect, IsSkipScene, SkipCriticalSection);

			// Reset endscene lock
			PresentOnUnlock = false;
		}
	}
}

HRESULT m_IDirectDrawSurfaceX::LockReturnValue(HRESULT hr, DWORD MipMapLevel, m_IDirectDrawSurfaceX* pSrcSurface, DWORD SrcMipMapLevel, bool LockWait)
{
	return (SUCCEEDED(hr) || hr == DDERR_INVALIDRECT) ? hr :
		(hr == D3DERR_DEVICELOST || IsLost() == DDERR_SURFACELOST || (pSrcSurface && pSrcSurface->IsLost() == DDERR_SURFACELOST)) ? DDERR_SURFACELOST :
		(IsLockedFromOtherThread(MipMapLevel) || (pSrcSurface && pSrcSurface->IsLockedFromOtherThread(SrcMipMapLevel))) ? DDERR_SURFACEBUSY :
		(!LockWait && (hr == DDERR_WASSTILLDRAWING || ((IsPrimarySurface() || (pSrcSurface && pSrcSurface->IsPrimarySurface())) && IsPresentRunning))) ? DDERR_WASSTILLDRAWING : hr;
}

bool m_IDirectDrawSurfaceX::IsSurfaceLocked(DWORD MipMapLevel)
{
	if (MipMapLevel == DXW_ALL_SURFACE_LEVELS)
	{
		for (const auto& entry : LockedLevel)
		{
			if (entry.second.IsLocked)
			{
				return true;
			}
		}
		return false;
	}

	const auto it = LockedLevel.find(MipMapLevel);
	if (it != LockedLevel.end())
	{
		return it->second.IsLocked;
	}

	return false;
}

bool m_IDirectDrawSurfaceX::IsSurfaceInDC(DWORD MipMapLevel)
{
	if (MipMapLevel == DXW_ALL_SURFACE_LEVELS)
	{
		for (const auto& entry : GetDCLevel)
		{
			if (entry.second)
			{
				return true;
			}
		}
		return false;
	}

	const auto it = GetDCLevel.find(MipMapLevel);
	if (it != GetDCLevel.end())
	{
		return it->second != nullptr;
	}

	return false;
}

bool m_IDirectDrawSurfaceX::IsLockedFromOtherThread(DWORD MipMapLevel)
{
	if (IsSurfaceBlitting() || IsSurfaceLocked(MipMapLevel))
	{
		const auto it = LockedLevel.find(MipMapLevel);
		if (it != LockedLevel.end())
		{
			DWORD LockedWithID = it->second.LockedWithID;
			if (LockedWithID)
			{
				return LockedWithID != GetCurrentThreadId();
			}
		}
	}
	return false;
}

void m_IDirectDrawSurfaceX::InitSurfaceDesc(DWORD DirectXVersion)
{
	// Update dds caps flags
	surfaceDesc2.dwFlags |= DDSD_CAPS;
	if (surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE)
	{
		surfaceDesc2.ddsCaps.dwCaps |= DDSCAPS_VISIBLE;
	}
	if ((surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) ||
		(!(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) && !(surfaceDesc2.ddsCaps.dwCaps2 & DDSCAPS2_DONOTPERSIST)))
	{
		surfaceDesc2.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
		surfaceDesc2.ddsCaps.dwCaps &= ~DDSCAPS_NONLOCALVIDMEM;
	}
	if ((surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) && !(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY))
	{
		surfaceDesc2.ddsCaps.dwCaps &= ~(DDSCAPS_LOCALVIDMEM | DDSCAPS_NONLOCALVIDMEM);
	}

	// Create backbuffers
	if ((surfaceDesc2.dwFlags & DDSD_BACKBUFFERCOUNT) && surfaceDesc2.dwBackBufferCount)
	{
		DDSURFACEDESC2 Desc2 = surfaceDesc2;
		Desc2.ddsCaps.dwCaps4 &= ~(DDSCAPS4_CREATESURFACE);	// Clear surface creation flag
		Desc2.dwBackBufferCount--;
		Desc2.ddsCaps.dwCaps |= DDSCAPS_BACKBUFFER;
		Desc2.ddsCaps.dwCaps &= ~(DDSCAPS_VISIBLE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER);
		Desc2.ddsCaps.dwCaps4 |= DDSCAPS4_COMPLEXCHILD;

		if (surfaceDesc2.ddsCaps.dwCaps4 & DDSCAPS4_CREATESURFACE)
		{
			ComplexRoot = true;
			Desc2.dwReserved = (DWORD)this;
		}

		// Create complex surfaces
		BackBufferInterface = std::make_unique<m_IDirectDrawSurfaceX>(ddrawParent, DirectXVersion, &Desc2);

		m_IDirectDrawSurfaceX* attachedSurface = BackBufferInterface.get();

		AddAttachedSurfaceToMap(attachedSurface, false, DirectXVersion, 1);
	}

	// Set flags for complex child surface
	if (surfaceDesc2.ddsCaps.dwCaps4 & DDSCAPS4_COMPLEXCHILD)
	{
		// Add first surface as attached surface to the last surface in a surface chain
		if (surfaceDesc2.dwReserved && surfaceDesc2.dwBackBufferCount == 0)
		{
			m_IDirectDrawSurfaceX* attachedSurface = (m_IDirectDrawSurfaceX*)surfaceDesc2.dwReserved;

			// Check if source Surface exists add to surface map
			if (ddrawParent && ddrawParent->DoesSurfaceExist(attachedSurface))
			{
				AddAttachedSurfaceToMap(attachedSurface, false, DirectXVersion, 0);
			}
		}

		// Set complex child flags
		ComplexChild = true;
		surfaceDesc2.dwFlags &= ~DDSD_BACKBUFFERCOUNT;
		surfaceDesc2.dwBackBufferCount = 0;
	}

	// Mipmap textures
	if ((surfaceDesc2.dwFlags & DDSD_MIPMAPCOUNT) && (surfaceDesc2.dwMipMapCount > 1) &&
		((surfaceDesc2.ddsCaps.dwCaps & (DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_TEXTURE)) == (DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_TEXTURE)))
	{
		MaxMipMapLevel = surfaceDesc2.dwMipMapCount - 1;
	}
	// No mipmaps
	else
	{
		surfaceDesc2.dwFlags &= ~DDSD_MIPMAPCOUNT;
		surfaceDesc2.ddsCaps.dwCaps &= ~DDSCAPS_MIPMAP;
	}

	// Set using surface memory
	surface.UsingSurfaceMemory = ((surfaceDesc2.dwFlags & DDSD_LPSURFACE) && surfaceDesc2.lpSurface);
	if (surface.UsingSurfaceMemory)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: lpSurface not fully Implemented.");
		if (surfaceDesc2.dwMipMapCount > 1)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: lpSurface not supported with MipMaps!");
		}
	}

	// Clear flags used in creating a surface structure
	surfaceDesc2.ddsCaps.dwCaps4 = 0;
	surfaceDesc2.dwReserved = 0;

	// Clear unused values
	ClearUnusedValues(surfaceDesc2);
}

void m_IDirectDrawSurfaceX::AddAttachedSurfaceToMap(m_IDirectDrawSurfaceX* lpSurfaceX, bool MarkAttached, DWORD DxVersion, DWORD RefCount)
{
	if (!lpSurfaceX)
	{
		return;
	}

	if (DoesAttachedSurfaceExist(lpSurfaceX))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Surface is already attached: " << lpSurfaceX);
		return;
	}

	// Store surface
	ATTACHEDMAP AttachedSurface;
	AttachedSurface.pSurface = lpSurfaceX;
	AttachedSurface.isAttachedSurfaceAdded = MarkAttached;

	AttachedSurface.DxVersion = DxVersion;
	AttachedSurface.RefCount = RefCount;

	AttachedSurfaceMap.push_back(AttachedSurface);

	if (RefCount == 1)
	{
		lpSurfaceX->AddRef(DxVersion);
	}
}

void m_IDirectDrawSurfaceX::RemoveAttachedSurfaceFromMap(m_IDirectDrawSurfaceX* lpSurfaceX)
{
	auto it = std::find_if(AttachedSurfaceMap.begin(), AttachedSurfaceMap.end(),
		[=](auto Map) -> bool { return Map.pSurface == lpSurfaceX; });

	if (it != AttachedSurfaceMap.end())
	{
		DWORD RefCount = it->RefCount;
		DWORD DxVersion = it->DxVersion;
		AttachedSurfaceMap.erase(it);	// Erase from list before releasing
		if (RefCount == 1)
		{
			lpSurfaceX->Release(DxVersion);
		}
	}
}

bool m_IDirectDrawSurfaceX::DoesAttachedSurfaceExist(m_IDirectDrawSurfaceX* lpSurfaceX)
{
	if (!lpSurfaceX)
	{
		return false;
	}

	return (std::find_if(AttachedSurfaceMap.begin(), AttachedSurfaceMap.end(),
		[=](auto Map) -> bool { return Map.pSurface == lpSurfaceX; }) != AttachedSurfaceMap.end());
}

bool m_IDirectDrawSurfaceX::WasAttachedSurfaceAdded(m_IDirectDrawSurfaceX* lpSurfaceX)
{
	if (!lpSurfaceX)
	{
		return false;
	}

	return (std::find_if(AttachedSurfaceMap.begin(), AttachedSurfaceMap.end(),
		[=](auto Map) -> bool { return (Map.pSurface == lpSurfaceX) && Map.isAttachedSurfaceAdded; }) != AttachedSurfaceMap.end());
}

bool m_IDirectDrawSurfaceX::DoesFlipBackBufferExist(m_IDirectDrawSurfaceX* lpSurfaceX)
{
	if (!lpSurfaceX)
	{
		return false;
	}

	DWORD dwCaps = 0;
	m_IDirectDrawSurfaceX *lpTargetSurface = nullptr;

	// Loop through each surface
	for (const auto& it : AttachedSurfaceMap)
	{
		if (it.pSurface && (it.pSurface->GetSurfaceCaps().dwCaps & DDSCAPS_FLIP))
		{
			dwCaps = it.pSurface->GetSurfaceCaps().dwCaps;
			lpTargetSurface = it.pSurface;

			break;
		}
	}

	// Check if attached surface was not found
	if (!lpTargetSurface || (dwCaps & DDSCAPS_FRONTBUFFER))
	{
		return false;
	}

	// Check if attached surface was found
	if (lpTargetSurface == lpSurfaceX)
	{
		return true;
	}

	// Check next surface
	return lpTargetSurface->DoesFlipBackBufferExist(lpSurfaceX);
}

HRESULT m_IDirectDrawSurfaceX::ColorFill(RECT* pRect, D3DCOLOR dwFillColor, DWORD MipMapLevel, bool IsBlt)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	// Check for device interface.
	CheckOnlyInterfaceSafty(this, __FUNCTION__, false);

	// Get surface description for the requested mipmap level.
	DDSURFACEDESC2 Desc2 = {};
	Desc2.dwSize = sizeof(DDSURFACEDESC2);
	GetSurfaceDesc2(&Desc2, MipMapLevel, 7);

	// Validate and normalize the destination rectangle.
	RECT DestRect = {};
	if (!CheckCoordinates(DestRect, pRect, &Desc2))
	{
		return DDERR_INVALIDRECT;
	}

	// Clip the destination rectangle when a clipper is attached.
	if (attachedClipper)
	{
		RECT ClipBounds = {};

		if (attachedClipper->GetClipBoundsFromData(ClipBounds))
		{
			RECT ClippedDest = {};

			// Intersect destination rect with clip region.
			if (!IntersectRect(&ClippedDest, &DestRect, &ClipBounds))
			{
				// Fully clipped - no color fill needed.
				LOG_LIMIT(100, __FUNCTION__ << " Warning: dest rect is fully clipped!");
				return DD_OK;
			}

			DestRect = ClippedDest;
		}
	}

	HRESULT hr = DDERR_GENERIC;

	// -------------------------------------------------------------------------
	// Use Clear rather than ColorFill for render targets.
	// -------------------------------------------------------------------------

	if (IsRenderTarget() &&
		CanUseRenderTargetSurface() &&
		surface.Pool == D3DPOOL_DEFAULT &&
		(surfaceDesc2.ddpfPixelFormat.dwRGBBitCount == 16 ||
			surfaceDesc2.ddpfPixelFormat.dwRGBBitCount == 24 ||
			surfaceDesc2.ddpfPixelFormat.dwRGBBitCount == 32))
	{
		do
		{
			ScopedCriticalSection ThreadLockDD(
				DdrawWrapper::GetDDCriticalSection(),
				DdrawWrapper::GetDDCriticalSection() != GetCriticalSection());

			PrepareRenderTarget();

			const bool IsUsingCurrentRenderTarget =
				(ddrawParent->GetRenderTargetSurface() == this);

			ScopedGetMipMapContext Dest(this, MipMapLevel);

			// Temporarily replace the current render target when necessary.
			ComPtr<IDirect3DSurface9> pRenderTarget;
			ComPtr<IDirect3DSurface9> pDepthStencil;

			if (!IsUsingCurrentRenderTarget)
			{
				hr = (*d3d9Device)->GetDepthStencilSurface(pDepthStencil.GetAddressOf());

				if (FAILED(hr) && hr != D3DERR_NOTFOUND)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get depth buffer: " << (DDERR)hr);
					break;
				}

				hr = (*d3d9Device)->SetDepthStencilSurface(nullptr);

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to set depth buffer: " << (DDERR)hr);
					break;
				}

				hr = (*d3d9Device)->GetRenderTarget(0, pRenderTarget.GetAddressOf());

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get render target: " << (DDERR)hr);
					break;
				}

				hr = (*d3d9Device)->SetRenderTarget(0, Dest.GetSurface());

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to set render target: " << (DDERR)hr);
					break;
				}
			}

			// Query the render target dimensions.
			D3DSURFACE_DESC Desc = {};
			Dest.GetSurface()->GetDesc(&Desc);

			// Clear() operates in render-target coordinates, so use a
			// viewport matching the destination surface.
			{
				D3DVIEWPORT9 NewViewport = {
					0,
					0,
					Desc.Width,
					Desc.Height,
					0.0f,
					1.0f
				};

				(*d3d9Device)->SetViewport(&NewViewport);
			}

			RECT* pDestRect = pRect ? &DestRect : nullptr;

			const D3DCOLOR Color =
				ConvertPixelColor(dwFillColor, surfaceDesc2.ddpfPixelFormat);

			hr = (*d3d9Device)->Clear(pDestRect ? 1 : 0, (D3DRECT*)pDestRect, D3DCLEAR_TARGET, Color, 1.0f, 0);

			if (FAILED(hr))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to fill render target: " << (DDERR)hr);
			}

			// Restore the original render target and depth buffer.
			if (!IsUsingCurrentRenderTarget)
			{
				(*d3d9Device)->SetRenderTarget(0, pRenderTarget.Get());

				if (pDepthStencil.Get())
				{
					(*d3d9Device)->SetDepthStencilSurface(pDepthStencil.Get());
				}
			}

		} while (false);

		if (SUCCEEDED(hr))
		{
			return D3D_OK;
		}
	}

	// -------------------------------------------------------------------------
	// Use the D3D9 GPU ColorFill implementation.
	// -------------------------------------------------------------------------

	if (((surface.Usage & D3DUSAGE_RENDERTARGET) ||
		surface.Type == D3DTYPE_OFFPLAINSURFACE) &&
		CanUseRenderTargetSurface() &&
		surface.Pool == D3DPOOL_DEFAULT)
	{
		PrepareRenderTarget();

		ScopedGetMipMapContext Dest(this, MipMapLevel);

		if (Dest.GetSurface())
		{
			const D3DCOLOR Color =
				ConvertPixelColor(dwFillColor, surfaceDesc2.ddpfPixelFormat);

			hr = (*d3d9Device)->ColorFill(Dest.GetSurface(), &DestRect, Color);

			if (FAILED(hr))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not color fill: " << (D3DERR)hr);
			}
		}

		if (SUCCEEDED(hr))
		{
			return D3D_OK;
		}
	}

	// -------------------------------------------------------------------------
	// Lock the surface and manually fill it with the requested color.
	// -------------------------------------------------------------------------

	{
		LONG FillWidth = DestRect.right - DestRect.left;
		const LONG FillHeight = DestRect.bottom - DestRect.top;

		// Check supported pixel formats.
		if (surface.BitCount != 8 &&
			surface.BitCount != 12 &&
			surface.BitCount != 16 &&
			surface.BitCount != 24 &&
			surface.BitCount != 32)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid bit count: " << surface.BitCount << " Width: " << FillWidth);
			return DDERR_GENERIC;
		}

		// Check if the render target should use a shadow surface.
		if (ShouldUseShadowSurface(MipMapLevel, IsBlt))
		{
			SetRenderTargetShadow();
		}

		// Lock the destination surface.
		D3DLOCKED_RECT DestLockRect = {};

		const HRESULT LockResult =
			IsUsingEmulation()
			? LockEmulatedSurface(&DestLockRect, &DestRect)
			: LockD3d9Surface(&DestLockRect, &DestRect, 0, MipMapLevel);

		if (FAILED(LockResult))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not lock destination surface " << DestRect);

			return IsSurfaceLocked(MipMapLevel)
				? DDERR_SURFACEBUSY
				: DDERR_GENERIC;
		}

		// Determine whether the color can be written with memset().
		//
		// memset() is only correct when every byte of a pixel contains
		// the same value.
		const bool CanUseMemSet =
			surface.BitCount == 8 ? true :
			surface.BitCount == 12 || surface.BitCount == 16 ? (dwFillColor & 0xFF) == ((dwFillColor >> 8) & 0xFF) :
			surface.BitCount == 24 ? (dwFillColor & 0xFF) == ((dwFillColor >> 8) & 0xFF) && (dwFillColor & 0xFF) == ((dwFillColor >> 16) & 0xFF) :
			surface.BitCount == 32 ? (dwFillColor & 0xFF) == ((dwFillColor >> 8) & 0xFF) && (dwFillColor & 0xFF) == ((dwFillColor >> 16) & 0xFF) && (dwFillColor & 0xFF) == ((dwFillColor >> 24) & 0xFF) :
			false;

		// ---------------------------------------------------------------------
		// Fast path: the entire surface can be filled with memset().
		// ---------------------------------------------------------------------

		if (FillWidth == (LONG)surfaceDesc2.dwWidth && CanUseMemSet)
		{
			memset(DestLockRect.pBits, dwFillColor, DestLockRect.Pitch * FillHeight);
		}
		// ---------------------------------------------------------------------
		// General CPU fill path.
		// ---------------------------------------------------------------------
		else if (surface.BitCount == 8 ||
			(surface.BitCount == 12 && FillWidth % 2 == 0) ||
			surface.BitCount == 16 ||
			surface.BitCount == 24 ||
			surface.BitCount == 32)
		{
			DWORD ByteCount = surface.BitCount / 8;

			// Handle the special 12-bit surface format.
			if (surface.BitCount == 12)
			{
				ByteCount = 3;

				dwFillColor =
					(dwFillColor & 0xFFF) | ((dwFillColor & 0xFFF) << 12);

				FillWidth /= 2;
			}

			// Fill the first line using DWORD writes when the data is
			// aligned and the width permits it.
			const bool CanUseDwordFill =
				(surface.BitCount == 8 || surface.BitCount == 16 || surface.BitCount == 32) &&
				(FillWidth % (sizeof(DWORD) / ByteCount) == 0) &&
				(reinterpret_cast<uintptr_t>(DestLockRect.pBits) % sizeof(DWORD) == 0);

			if (CanUseDwordFill)
			{
				const DWORD Color =
					(surface.BitCount == 8) ? (dwFillColor & 0xFF) * 0x01010101 :
					(surface.BitCount == 16) ? (dwFillColor & 0xFFFF) * 0x00010001 :
					dwFillColor;

				DWORD* DestBuffer =
					reinterpret_cast<DWORD*>(DestLockRect.pBits);

				const LONG Iterations =
					FillWidth / (sizeof(DWORD) / ByteCount);

				for (LONG x = 0; x < Iterations; ++x)
				{
					*DestBuffer++ = Color;
				}
			}
			else
			{
				// Fill the first line one pixel at a time.
				BYTE* SrcColor =
					reinterpret_cast<BYTE*>(&dwFillColor);

				BYTE* DestBuffer =
					reinterpret_cast<BYTE*>(DestLockRect.pBits);

				for (LONG x = 0; x < FillWidth; ++x)
				{
					BYTE* Color = SrcColor;

					for (DWORD y = 0; y < ByteCount; ++y)
					{
						*DestBuffer++ = *Color++;
					}
				}
			}

			// Copy the completed first line to the remaining lines.
			BYTE* SrcBuffer =
				reinterpret_cast<BYTE*>(DestLockRect.pBits);

			BYTE* DestBuffer =
				reinterpret_cast<BYTE*>(DestLockRect.pBits) +
				DestLockRect.Pitch;

			const size_t Size = FillWidth * ByteCount;

			for (LONG y = 1; y < FillHeight; ++y)
			{
				memcpy(DestBuffer, SrcBuffer, Size);
				DestBuffer += DestLockRect.Pitch;
			}
		}
		else
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid bit count: " << surface.BitCount << " Width: " << FillWidth);
			return DDERR_GENERIC;
		}

		// Unlock the D3D9 surface.
		if (!IsUsingEmulation())
		{
			UnLockD3d9Surface(MipMapLevel);
		}
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::Load(LPDIRECTDRAWSURFACE7 lpDestTex, LPPOINT lpDestPoint, LPDIRECTDRAWSURFACE7 lpSrcTex, LPRECT lprcSrcRect, DWORD dwFlags)
{
	if (!lpDestTex || !lpSrcTex)
	{
		return  DDERR_INVALIDPARAMS;
	}

	// ToDo: support the following dwFlags: 
	// DDSCAPS2_CUBEMAP_ALLFACES - All faces should be loaded with the image data within the source texture.
	// DDSCAPS2_CUBEMAP_NEGATIVEX, DDSCAPS2_CUBEMAP_NEGATIVEY, or DDSCAPS2_CUBEMAP_NEGATIVEZ
	//     The negative x, y, or z faces should receive the image data.
	// DDSCAPS2_CUBEMAP_POSITIVEX, DDSCAPS2_CUBEMAP_POSITIVEY, or DDSCAPS2_CUBEMAP_POSITIVEZ
	//     The positive x, y, or z faces should receive the image data.

	if (dwFlags)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: flags not supported. dwFlags: " << Logging::hex(dwFlags));
	}

	HRESULT hr;
	if (!lprcSrcRect && (!lpDestPoint || (lpDestPoint && lpDestPoint->x == 0 && lpDestPoint->y == 0)))
	{
		hr = lpDestTex->Blt(nullptr, lpSrcTex, nullptr, 0, nullptr);
	}
	else
	{
		// Get source rect
		RECT SrcRect = {};
		if (lprcSrcRect)
		{
			SrcRect = *lprcSrcRect;
		}
		else
		{
			DDSURFACEDESC2 Desc2 = {};
			Desc2.dwSize = sizeof(DDSURFACEDESC2);
			lpSrcTex->GetSurfaceDesc(&Desc2);

			if ((Desc2.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: rect size doesn't match!");
				return DDERR_GENERIC;
			}

			SrcRect = { 0, 0, (LONG)Desc2.dwWidth, (LONG)Desc2.dwHeight };
		}

		// Get destination point
		POINT DestPoint = {};
		if (lpDestPoint)
		{
			DestPoint = *lpDestPoint;
		}

		// Get destination rect
		RECT DestRect = {
			DestPoint.x,									// left
			DestPoint.y,									// top
			DestPoint.x + (SrcRect.right - SrcRect.left),	// right
			DestPoint.y + (SrcRect.bottom - SrcRect.top),	// bottom
		};

		hr = lpDestTex->Blt(&DestRect, lpSrcTex, &SrcRect, 0, nullptr);
	}

	if (SUCCEEDED(hr))
	{
		// Load color key
		m_IDirectDrawSurfaceX* pSrcSurfaceX = nullptr;
		if (SUCCEEDED(lpSrcTex->QueryInterface(IID_GetInterfaceX, (LPVOID*)&pSrcSurfaceX)))
		{
			surfaceDesc2.dwFlags |= pSrcSurfaceX->surfaceDesc2.dwFlags & (DDSD_CKDESTBLT | DDSD_CKDESTOVERLAY | DDSD_CKSRCBLT | DDSD_CKSRCOVERLAY);
			if (surfaceDesc2.dwFlags & DDSD_CKDESTOVERLAY) surfaceDesc2.ddckCKDestOverlay = pSrcSurfaceX->surfaceDesc2.ddckCKDestOverlay;
			if (surfaceDesc2.dwFlags & DDSD_CKDESTBLT) surfaceDesc2.ddckCKDestBlt = pSrcSurfaceX->surfaceDesc2.ddckCKDestBlt;
			if (surfaceDesc2.dwFlags & DDSD_CKSRCOVERLAY) surfaceDesc2.ddckCKSrcOverlay = pSrcSurfaceX->surfaceDesc2.ddckCKSrcOverlay;
			if (surfaceDesc2.dwFlags & DDSD_CKSRCBLT) surfaceDesc2.ddckCKSrcBlt = pSrcSurfaceX->surfaceDesc2.ddckCKSrcBlt;
		}
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::DuplicateSurfaceContent(LPDIRECTDRAWSURFACE7 lpDDSrcSurface)
{
	return Blt(nullptr, lpDDSrcSurface, nullptr, 0, nullptr, 0);
}

inline HRESULT m_IDirectDrawSurfaceX::CopySurface(m_IDirectDrawSurfaceX* pSourceSurface, RECT* pSourceRect, RECT* pDestRect, D3DTEXTUREFILTERTYPE Filter, DWORD ColorKey, DWORD dwFlags, DWORD SrcMipMapLevel, DWORD MipMapLevel)
{
	// Check parameters
	if (!pSourceSurface)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: invalid parameters!");
		return DDERR_INVALIDPARAMS;
	}

	// Check for device interface
	CheckOnlyInterfaceSafty(this, __FUNCTION__, false);
	if (pSourceSurface != this)
	{
		CheckOnlyInterfaceSafty(pSourceSurface, __FUNCTION__, false);
	}

	// Get surface descriptions
	DDSURFACEDESC2 SrcDesc2 = {}, DestDesc2 = {};
	SrcDesc2.dwSize = sizeof(DDSURFACEDESC2);
	DestDesc2.dwSize = sizeof(DDSURFACEDESC2);
	pSourceSurface->GetSurfaceDesc2(&SrcDesc2, SrcMipMapLevel, 7);
	GetSurfaceDesc2(&DestDesc2, MipMapLevel, 7);

	// Copy rects and adjust for negative coordinates
	RECT SrcRect = pSourceRect ? *pSourceRect :
		RECT{ 0, 0, (LONG)SrcDesc2.dwWidth, (LONG)SrcDesc2.dwHeight };
	RECT DestRect = pDestRect ? *pDestRect :
		RECT{ 0, 0, (LONG)DestDesc2.dwWidth, (LONG)DestDesc2.dwHeight };

	LONG Left = min(SrcRect.left, DestRect.left);
	if (Left < 0)
	{
		SrcRect.left -= Left;
		DestRect.left -= Left;
	}

	LONG Top = min(SrcRect.top, DestRect.top);
	if (Top < 0)
	{
		SrcRect.top -= Top;
		DestRect.top -= Top;
	}

	// Get source and destination formats
	const D3DFORMAT SrcFormat = pSourceSurface->GetSurfaceFormat();
	const D3DFORMAT DestFormat = GetSurfaceFormat();

	const bool FormatMismatch = !(
		SrcFormat == DestFormat ||
		(ISDXTEX(SrcFormat) && ISDXTEX(DestFormat)) ||
		((SrcFormat == D3DFMT_A1R5G5B5 || SrcFormat == D3DFMT_X1R5G5B5) &&
			(DestFormat == D3DFMT_A1R5G5B5 || DestFormat == D3DFMT_X1R5G5B5)) ||
		((SrcFormat == D3DFMT_A4R4G4B4 || SrcFormat == D3DFMT_X4R4G4B4) &&
			(DestFormat == D3DFMT_A4R4G4B4 || DestFormat == D3DFMT_X4R4G4B4)) ||
		((SrcFormat == D3DFMT_A8R8G8B8 || SrcFormat == D3DFMT_X8R8G8B8) &&
			(DestFormat == D3DFMT_A8R8G8B8 || DestFormat == D3DFMT_X8R8G8B8)) ||
		((SrcFormat == D3DFMT_A8B8G8R8 || SrcFormat == D3DFMT_X8B8G8R8) &&
			(DestFormat == D3DFMT_A8B8G8R8 || DestFormat == D3DFMT_X8B8G8R8)));

	// Get copy flags
	const bool IsStretchRect =
		abs((SrcRect.right - SrcRect.left) - (DestRect.right - DestRect.left)) > 1 ||
		abs((SrcRect.bottom - SrcRect.top) - (DestRect.bottom - DestRect.top)) > 1;

	const bool IsColorKey = (dwFlags & BLT_COLORKEY) != 0;
	const bool IsMirrorLeftRight = (dwFlags & BLT_MIRRORLEFTRIGHT) != 0;
	const bool IsMirrorUpDown = (dwFlags & BLT_MIRRORUPDOWN) != 0;

	Filter = !IsStretchRect ? D3DTEXF_NONE :
		IsPalette() ? D3DTEXF_POINT :
		Config.DdrawLinearTextureFilter || Filter == D3DTEXF_LINEAR ? D3DTEXF_LINEAR :
		D3DTEXF_POINT;

	const DWORD D3DXFilter =
		Filter == D3DTEXF_NONE ? D3DX_FILTER_NONE :
		Filter == D3DTEXF_POINT ? D3DX_FILTER_POINT :
		D3DX_FILTER_LINEAR;

	const DWORD ColorKeyMask = GetUsedPixelBitsMask(SrcFormat, pSourceSurface->surface.BitCount);
	ColorKey &= ColorKeyMask;

#ifdef ENABLE_PROFILING
	Logging::Log() << __FUNCTION__ << " (" << pSourceSurface << ") -> (" << this << ")" <<
		" StretchRect = " << IsStretchRect <<
		" ColorKey = " << IsColorKey <<
		" MirrorLeftRight = " << IsMirrorLeftRight <<
		" MirrorUpDown = " << IsMirrorUpDown;
#endif

	// Check rect and do clipping
	if (!pSourceSurface->CheckCoordinates(SrcRect, &SrcRect, &SrcDesc2) ||
		!CheckCoordinates(DestRect, &DestRect, &DestDesc2))
	{
		return DDERR_INVALIDRECT;
	}

	// Handle clipper
	if (attachedClipper)
	{
		RECT ClipBounds = {};
		if (attachedClipper->GetClipBoundsFromData(ClipBounds))
		{
			RECT ClippedDest = {};
			if (!IntersectRect(&ClippedDest, &DestRect, &ClipBounds))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: dest rect is fully clipped!");
				return DD_OK;
			}

			if (IsStretchRect)
			{
				const float ScaleX = float(SrcRect.right - SrcRect.left) /
					float(DestRect.right - DestRect.left);
				const float ScaleY = float(SrcRect.bottom - SrcRect.top) /
					float(DestRect.bottom - DestRect.top);

				auto RoundF = [](float Value) {
					return int(Value + 0.5f);
				};

				SrcRect = {
					SrcRect.left + RoundF((ClippedDest.left - DestRect.left) * ScaleX),
					SrcRect.top + RoundF((ClippedDest.top - DestRect.top) * ScaleY),
					SrcRect.left + RoundF((ClippedDest.right - DestRect.left) * ScaleX),
					SrcRect.top + RoundF((ClippedDest.bottom - DestRect.top) * ScaleY)
				};
			}
			else
			{
				SrcRect.left += ClippedDest.left - DestRect.left;
				SrcRect.top += ClippedDest.top - DestRect.top;
				SrcRect.right -= DestRect.right - ClippedDest.right;
				SrcRect.bottom -= DestRect.bottom - ClippedDest.bottom;
			}

			if (SrcRect.left >= SrcRect.right || SrcRect.top >= SrcRect.bottom)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: source rect is fully clipped!");
				return DD_OK;
			}

			DestRect = ClippedDest;
		}
	}

	LONG SrcRectWidth = SrcRect.right - SrcRect.left;
	LONG SrcRectHeight = SrcRect.bottom - SrcRect.top;
	LONG DestRectWidth = DestRect.right - DestRect.left;
	LONG DestRectHeight = DestRect.bottom - DestRect.top;

	if (!IsStretchRect)
	{
		SrcRectWidth = min(SrcRectWidth, DestRectWidth);
		SrcRectHeight = min(SrcRectHeight, DestRectHeight);
		DestRectWidth = SrcRectWidth;
		DestRectHeight = SrcRectHeight;

		SrcRect.right = SrcRect.left + SrcRectWidth;
		SrcRect.bottom = SrcRect.top + SrcRectHeight;
		DestRect.right = DestRect.left + DestRectWidth;
		DestRect.bottom = DestRect.top + DestRectHeight;
	}

	// Read surface from GDI
	if (ShouldReadFromGDI())
	{
		CopyEmulatedSurfaceFromGDI(&DestRect);
	}

	HRESULT hr = DDERR_GENERIC;
	bool UnlockSrc = false;
	bool UnlockDest = false;
	bool UnlockOffscreen = false;
	D3DLOCKED_RECT DestLockRect = {};

	do
	{
		// -------------------------------------------------------------------------
		//  Use StretchRect for video memory to video memory copies.
		// -------------------------------------------------------------------------

		// StretchRect
		if (!IsColorKey &&
			!IsMirrorLeftRight &&
			!IsMirrorUpDown &&
			!IsUsingEmulation() &&
			CanUseRenderTargetSurface() &&
			pSourceSurface->CanUseRenderTargetSurface() &&
			IsPalette() == pSourceSurface->IsPalette() &&
			surface.Pool == D3DPOOL_DEFAULT &&
			pSourceSurface->surface.Pool == D3DPOOL_DEFAULT &&
			((surface.Type != D3DTYPE_TEXTURE && pSourceSurface->surface.Type != D3DTYPE_TEXTURE) || ddrawParent->CanStrectRectTextures()) &&
			(!IsStretchRect ||
				((IsPixelFormatRGB(surfaceDesc2.ddpfPixelFormat) || IsPixelFormatPalette(surfaceDesc2.ddpfPixelFormat)) &&
					(IsPixelFormatRGB(pSourceSurface->surfaceDesc2.ddpfPixelFormat) || IsPixelFormatPalette(pSourceSurface->surfaceDesc2.ddpfPixelFormat)))))
		{
			PrepareRenderTarget();
			pSourceSurface->PrepareRenderTarget();

			ScopedGetMipMapContext Src(pSourceSurface, SrcMipMapLevel);
			ScopedGetMipMapContext Dest(this, MipMapLevel);

			if (Src.GetSurface() && Dest.GetSurface())
			{
				// Stretching is not allowed on the same source and destination surface.
				// Stretching to an off-screen plain surface requires an off-screen plain source.
				if (!IsStretchRect ||
					(Src.GetSurface() != Dest.GetSurface() &&
						(surface.Type != D3DTYPE_OFFPLAINSURFACE || pSourceSurface->surface.Type == D3DTYPE_OFFPLAINSURFACE)))
				{
					hr = (*d3d9Device)->StretchRect(Src.GetSurface(), &SrcRect, Dest.GetSurface(), &DestRect, Filter);
				}
				else
				{
					// Use intermediate tmpVideoMem surface
					if (!tmpVideoMem.Surface)
					{
						LOG_LIMIT(100, __FUNCTION__ << " Creating tmpVideoMem surface.");

						D3DSURFACE_DESC Desc = {};
						Dest.GetSurface()->GetDesc(&Desc);

						if (surface.Type == D3DTYPE_OFFPLAINSURFACE)
						{
							if (FAILED((*d3d9Device)->CreateOffscreenPlainSurface(Desc.Width, Desc.Height, Desc.Format, surface.Pool, &tmpVideoMem.Surface, nullptr)))
							{
								LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create offplain tmpVideoMem.Surface. Size: " << Desc.Width << "x" << Desc.Height << " Format: " << Desc.Format);
							}
						}
						else if (surface.Type == D3DTYPE_RENDERTARGET)
						{
							if (FAILED((*d3d9Device)->CreateRenderTarget(Desc.Width, Desc.Height, Desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &tmpVideoMem.Surface, nullptr)))
							{
								LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create render target tmpVideoMem.Surface. Size: " << Desc.Width << "x" << Desc.Height << " Format: " << Desc.Format);
							}
						}
						else if (surface.Type == D3DTYPE_TEXTURE)
						{
							if (!tmpVideoMem.Texture &&
								FAILED((*d3d9Device)->CreateTexture(Desc.Width, Desc.Height, 1, surface.Usage, Desc.Format, surface.Pool, &tmpVideoMem.Texture, nullptr)))
							{
								LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create texture tmpVideoMem.Texture. Size: " << Desc.Width << "x" << Desc.Height << " Format: " << Desc.Format);
							}

							if (tmpVideoMem.Texture &&
								FAILED(tmpVideoMem.Texture->GetSurfaceLevel(0, &tmpVideoMem.Surface)))
							{
								LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get surface level for tmpVideoMem.Texture. Size: " << Desc.Width << "x" << Desc.Height << " Format: " << Desc.Format);
							}
						}
					}

					if (tmpVideoMem.Surface)
					{
						hr = (*d3d9Device)->StretchRect(Src.GetSurface(), &SrcRect, tmpVideoMem.Surface, &DestRect, Filter);

						if (FAILED(hr))
						{
							LOG_LIMIT(100, __FUNCTION__ << " Error: failed to StretchRect to tmpVideoMem.Surface!");
						}

						if (SUCCEEDED(hr))
						{
							hr = (*d3d9Device)->StretchRect(tmpVideoMem.Surface, &DestRect, Dest.GetSurface(), &DestRect, D3DTEXF_NONE);

							if (FAILED(hr))
							{
								LOG_LIMIT(100, __FUNCTION__ << " Error: failed to StretchRect from tmpVideoMem.Surface!");
							}
						}
					}
				}
			}

			if (FAILED(hr))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not copy rect: " << SrcDesc2.ddsCaps << " -> " << DestDesc2.ddsCaps << " " <<
					SrcFormat << " -> " << DestFormat << " " << SrcRect << " -> " << DestRect << " " << IsStretchRect << " " <<
					Src.GetSurface() << " -> " << Dest.GetSurface() << " " << (D3DERR)hr);
			}

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Use UpdateSurface for copying system memory to video memory.
		// -------------------------------------------------------------------------

		// UpdateSurface normal
		if (!IsColorKey &&
			!IsStretchRect &&
			!IsMirrorLeftRight &&
			!IsMirrorUpDown &&
			!IsUsingEmulation() &&
			CanUseRenderTargetSurface() &&
			surface.Format == pSourceSurface->surface.Format &&
			surface.Pool == D3DPOOL_DEFAULT &&
			(pSourceSurface->surface.Pool == D3DPOOL_SYSTEMMEM || pSourceSurface->CanUseShadowSurface()) &&
			!pSourceSurface->surface.UsingSurfaceMemory &&
			// Some games (eg. Tropico, Wizards and Warriors) modify system memory surfaces outside of lock/unlock pair
			// so the emulated surface will have the most recent changes and the real surface may be out of sync
			(!pSourceSurface->IsUsingEmulation() || pSourceSurface->surface.Pool != D3DPOOL_SYSTEMMEM))
		{
			PrepareRenderTarget();
			pSourceSurface->SetRenderTargetShadow();

			ScopedGetMipMapContext Src(pSourceSurface, SrcMipMapLevel);
			ScopedGetMipMapContext Dest(this, MipMapLevel);

			if (Src.GetSurface() && Dest.GetSurface())
			{
				hr = (*d3d9Device)->UpdateSurface(Src.GetSurface(), &SrcRect, Dest.GetSurface(), (LPPOINT)&DestRect);

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not update surface: " << SrcDesc2.ddsCaps << " -> " << DestDesc2.ddsCaps << " " <<
						SrcFormat << " -> " << DestFormat << " " << SrcRect << " -> " << DestRect << " " << IsStretchRect << " " << (D3DERR)hr);
				}
			}

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Use DrawPrimitiveUP for copying to a Render Target.
		// -------------------------------------------------------------------------

		// DrawSurfaceToRenderTarget.
		if (!IsPalette() &&
			!IsUsingEmulation() &&
			CanUseRenderTargetSurface() &&
			(surface.Usage & D3DUSAGE_RENDERTARGET) &&
			(pSourceSurface->surface.Type == D3DTYPE_TEXTURE || pSourceSurface->surface.Type == D3DTYPE_OFFPLAINSURFACE) &&
			!(pSourceSurface->surface.Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) &&
			!pSourceSurface->surface.UsingSurfaceMemory &&
			// Some games (eg. Tropico, Wizards and Warriors) modify system memory surfaces outside of lock/unlock pair
			// so the emulated surface will have the most recent changes and the real surface may be out of sync
			(!pSourceSurface->IsUsingEmulation() || pSourceSurface->surface.Pool != D3DPOOL_SYSTEMMEM))
		{
			PrepareRenderTarget();

			D3DCOLOR RGBColorKey = IsColorKey ? GetARGBColorKey(ColorKey, pSourceSurface->surfaceDesc2.ddpfPixelFormat) : 0;

			hr = DrawSurfaceToRenderTarget(pSourceSurface, SrcRect, DestRect, Filter, SrcMipMapLevel, RGBColorKey, IsColorKey, IsMirrorLeftRight, IsMirrorUpDown);

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Use UpdateSurface for copying to video memory using the shadow surface.
		// -------------------------------------------------------------------------

		// UpdateSurface using destination shadow as source
		if (!IsColorKey &&
			!IsStretchRect &&
			!IsMirrorLeftRight &&
			!IsMirrorUpDown &&
			!IsUsingEmulation() &&
			CanUseRenderTargetSurface() &&
			surface.Shadow &&
			surface.Format == pSourceSurface->surface.Format &&
			(surface.BitCount == 8 || surface.BitCount == 16 || surface.BitCount == 24 || surface.BitCount == 32) &&
			surface.Pool == D3DPOOL_DEFAULT &&
			!pSourceSurface->surface.UsingSurfaceMemory &&
			(pSourceSurface->surface.Pool != D3DPOOL_DEFAULT || pSourceSurface->CanUseShadowSurface() || pSourceSurface->IsUsingEmulation()))
		{
			PrepareRenderTarget();
			pSourceSurface->SetRenderTargetShadow();

			ScopedGetMipMapContext Dest(this, MipMapLevel);

			if (Dest.GetSurface())
			{
				do
				{
					D3DLOCKED_RECT SrcLockedRect = {};
					if (FAILED(pSourceSurface->LockD3d9Surface(&SrcLockedRect, &SrcRect, D3DLOCK_READONLY, SrcMipMapLevel)))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock source surface for update!");
						break;
					}

					D3DLOCKED_RECT DestLockedRect = {};
					if (FAILED(surface.Shadow->LockRect(&DestLockedRect, &DestRect, 0)))
					{
						LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock shadow surface for update!");
						pSourceSurface->UnLockD3d9Surface(SrcMipMapLevel);
						break;
					}

					BYTE* SrcBytes = (BYTE*)SrcLockedRect.pBits;
					BYTE* DestBytes = (BYTE*)DestLockedRect.pBits;
					const size_t Size = DestRectWidth * surface.BitCount / 8;

					for (LONG y = 0; y < DestRectHeight; ++y)
					{
						memcpy(DestBytes, SrcBytes, Size);
						SrcBytes += SrcLockedRect.Pitch;
						DestBytes += DestLockedRect.Pitch;
					}

					surface.Shadow->UnlockRect();
					pSourceSurface->UnLockD3d9Surface(SrcMipMapLevel);

					// Updating the whole surface or surface is already up-to-date
					if (CanUseShadowSurface() ||
						(DestRect.left == 0 && DestRect.right == 0 &&
						DestRect.right == (LONG)surfaceDesc2.dwWidth && DestRect.bottom == (LONG)surfaceDesc2.dwHeight))
					{
						surface.UsingShadowSurface = true;
						hr = DD_OK;
					}
					else
					{
						surface.UsingShadowSurface = false;
						hr = (*d3d9Device)->UpdateSurface(surface.Shadow, &DestRect, Dest.GetSurface(), (LPPOINT)&DestRect);
					}

				} while (false);

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not update surface: " << SrcDesc2.ddsCaps << " -> " << DestDesc2.ddsCaps << " " <<
						SrcFormat << " -> " << DestFormat << " " << SrcRect << " -> " << DestRect << " " << IsStretchRect << " " << (D3DERR)hr);
				}
			}

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Use BitBlt/StretchBlt to copy the surface using the surface DC.
		// -------------------------------------------------------------------------

		// BitBlt / StretchBlt
		if (!IsColorKey &&
			IsEmulationDCReady() &&
			pSourceSurface->IsEmulationDCReady())
		{
			LONG DestLeft = DestRect.left;
			LONG DestTop = DestRect.top;
			LONG DestWidth = DestRectWidth;
			LONG DestHeight = DestRectHeight;

			if (IsMirrorLeftRight)
			{
				DestLeft = DestRect.right;
				DestWidth = -DestWidth;
			}

			if (IsMirrorUpDown)
			{
				DestTop = DestRect.bottom;
				DestHeight = -DestHeight;
			}

			UpdatePaletteData();
			pSourceSurface->UpdatePaletteData();

			if (IsStretchRect)
			{
				// After setting the HALFTONE stretching mode, an application must call
				// SetBrushOrgEx to set the brush origin. Otherwise brush misalignment occurs.
				POINT org;
				GetBrushOrgEx(surface.emu->DC, &org);
				SetStretchBltMode(surface.emu->DC, Filter == D3DTEXF_LINEAR ? HALFTONE : COLORONCOLOR);
				SetBrushOrgEx(surface.emu->DC, org.x, org.y, nullptr);
			}

			const bool Success =
				(IsStretchRect || IsMirrorLeftRight || IsMirrorUpDown) ?
				StretchBlt(surface.emu->DC,
					DestLeft, DestTop, DestWidth, DestHeight,
					pSourceSurface->surface.emu->DC,
					SrcRect.left, SrcRect.top,
					SrcRect.right - SrcRect.left,
					SrcRect.bottom - SrcRect.top,
					SRCCOPY) :
				BitBlt(surface.emu->DC,
					DestRect.left, DestRect.top,
					DestRectWidth, DestRectHeight,
					pSourceSurface->surface.emu->DC,
					SrcRect.left, SrcRect.top, SRCCOPY);

			if (Success)
			{
				hr = DD_OK;
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Prepare Render Target shadow surface for copy.
		// -------------------------------------------------------------------------

		// Check if source/destination render targets should use shadow surfaces
		if (pSourceSurface->ShouldUseShadowSurface(SrcMipMapLevel, true))
		{
			pSourceSurface->SetRenderTargetShadow();
		}

		if (ShouldUseShadowSurface(MipMapLevel, true))
		{
			SetRenderTargetShadow();
		}

		// -------------------------------------------------------------------------
		//  Use D3DXLoadSurfaceFromSurface to copy the surface.
		// -------------------------------------------------------------------------

		// D3DXLoadSurfaceFromSurface
		if (!IsColorKey &&
			!IsMirrorLeftRight &&
			!IsMirrorUpDown &&
			!IsUsingEmulation() &&
			!surface.UsingSurfaceMemory &&
			!pSourceSurface->surface.UsingSurfaceMemory &&
			surface.Type == pSourceSurface->surface.Type &&
			// Some games (eg. Tropico, Wizards and Warriors) modify system memory surfaces outside of lock/unlock pair
			// so the emulated surface will have the most recent changes and the real surface may be out of sync
			(!pSourceSurface->IsUsingEmulation() || pSourceSurface->surface.Pool != D3DPOOL_SYSTEMMEM))
		{
			ScopedGetMipMapContext Src(pSourceSurface, SrcMipMapLevel);
			ScopedGetMipMapContext Dest(this, MipMapLevel);

			if (Src.GetSurface() && Dest.GetSurface())
			{
				if (surface.PaletteEntryArray == pSourceSurface->surface.PaletteEntryArray)
				{
					hr = D3DXLoadSurfaceFromSurface(Dest.GetSurface(), nullptr, &DestRect, Src.GetSurface(), nullptr, &SrcRect, D3DXFilter, 0);
				}
				else
				{
					hr = D3DXLoadSurfaceFromSurface(Dest.GetSurface(), surface.PaletteEntryArray, &DestRect, Src.GetSurface(), pSourceSurface->surface.PaletteEntryArray, &SrcRect, D3DXFilter, 0);
				}

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to load surface from surface. " << (D3DERR)hr);
				}
			}

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Use D3DXLoadSurfaceFromSurface to decode DirectX textures and FourCCs.
		// -------------------------------------------------------------------------

		// D3DXLoadSurfaceFromSurface, allow color key since these are non-RGB surfaces
		if (!IsMirrorLeftRight &&
			!IsMirrorUpDown &&
			!IsUsingEmulation() &&
			!surface.UsingSurfaceMemory &&
			!IsPixelFormatRGB(pSourceSurface->surfaceDesc2.ddpfPixelFormat) &&
			!IsPixelFormatPalette(pSourceSurface->surfaceDesc2.ddpfPixelFormat))
		{
			ScopedGetMipMapContext Src(pSourceSurface, SrcMipMapLevel);
			ScopedGetMipMapContext Dest(this, MipMapLevel);

			if (Src.GetSurface() && Dest.GetSurface())
			{
				if (IsColorKey)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: color key not supported for DXT or FourCC formats: " <<
						" Format: " << SrcFormat << "-->" << DestFormat);
				}

				hr = D3DXLoadSurfaceFromSurface(Dest.GetSurface(), surface.PaletteEntryArray, &DestRect, Src.GetSurface(), nullptr, &SrcRect, D3DXFilter, 0);

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to load surface from surface. " << (D3DERR)hr);
				}
			}

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// -------------------------------------------------------------------------
		//  Use D3DXLoadSurfaceFromMemory when the source is UsingSurfaceMemory.
		// -------------------------------------------------------------------------

		// D3DXLoadSurfaceFromMemory
		if (!IsColorKey &&
			!IsMirrorLeftRight &&
			!IsMirrorUpDown &&
			!IsUsingEmulation() &&
			!surface.UsingSurfaceMemory &&
			pSourceSurface->surface.UsingSurfaceMemory)
		{
			ScopedGetMipMapContext Dest(this, MipMapLevel);

			if (Dest.GetSurface())
			{
				INT SrcPitch = (pSourceSurface->surfaceDesc2.dwFlags & DDSD_PITCH) && pSourceSurface->surfaceDesc2.lPitch
					? pSourceSurface->surfaceDesc2.lPitch
					: pSourceSurface->surfaceDesc2.dwWidth * pSourceSurface->surface.BitCount / 8;

				if (surface.PaletteEntryArray == pSourceSurface->surface.PaletteEntryArray)
				{
					hr = D3DXLoadSurfaceFromMemory(Dest.GetSurface(), nullptr, &DestRect, pSourceSurface->surfaceDesc2.lpSurface, pSourceSurface->surface.Format, SrcPitch, nullptr, &SrcRect, D3DXFilter, 0);
				}
				else
				{
					hr = D3DXLoadSurfaceFromMemory(Dest.GetSurface(), surface.PaletteEntryArray, &DestRect, pSourceSurface->surfaceDesc2.lpSurface, pSourceSurface->surface.Format, SrcPitch, pSourceSurface->surface.PaletteEntryArray, &SrcRect, D3DXFilter, 0);
				}

				if (FAILED(hr))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to load surface from memory. " << (D3DERR)hr);
				}
			}

			if (SUCCEEDED(hr))
			{
				break;
			}
		}

		// Check for format mismatch
		if ((!IsPixelFormatRGB(surfaceDesc2.ddpfPixelFormat) && !IsPixelFormatPalette(surfaceDesc2.ddpfPixelFormat)) || FormatMismatch)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: copy not implemented for these surfaces! " << SrcFormat << "-->" << DestFormat <<
				" Type: " << pSourceSurface->surface.Type << "-->" << surface.Type <<
				" Usage: " << pSourceSurface->surface.Usage << "-->" << surface.Usage <<
				" Pool: " << pSourceSurface->surface.Pool << "-->" << surface.Pool <<
				" IsPalette: " << pSourceSurface->IsPalette() << "-->" << IsPalette() <<
				" IsUsingEmulation: " << pSourceSurface->IsUsingEmulation() << "-->" << IsUsingEmulation() <<
				" UsingSurfaceMemory: " << pSourceSurface->surface.UsingSurfaceMemory << "-->" << surface.UsingSurfaceMemory <<
				" IsColorKey: " << IsColorKey << " IsMirrorLeftRight: " << IsMirrorLeftRight << " IsMirrorLeftRight: " << IsMirrorUpDown);

			hr = DDERR_GENERIC;
			break;
		}

		// -------------------------------------------------------------------------
		//  Lock source and destination surfaces to do manual copying.
		// -------------------------------------------------------------------------

		const DWORD DestBitCount = surface.BitCount;
		const DWORD ByteCount = DestBitCount / 8;

		if (!ByteCount || ByteCount > 4 || DestBitCount % 8 != 0)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: wrong bit count " << DestBitCount <<
				" Format: " << SrcFormat << "-->" << DestFormat <<
				" Type: " << pSourceSurface->surface.Type << "-->" << surface.Type <<
				" Usage: " << pSourceSurface->surface.Usage << "-->" << surface.Usage <<
				" Pool: " << pSourceSurface->surface.Pool << "-->" << surface.Pool <<
				" IsPalette: " << pSourceSurface->IsPalette() << "-->" << IsPalette() <<
				" IsUsingEmulation: " << pSourceSurface->IsUsingEmulation() << "-->" << IsUsingEmulation() <<
				" UsingSurfaceMemory: " << pSourceSurface->surface.UsingSurfaceMemory << "-->" << surface.UsingSurfaceMemory <<
				" IsColorKey: " << IsColorKey << " IsMirrorLeftRight: " << IsMirrorLeftRight << " IsMirrorUpDown: " << IsMirrorUpDown);

			hr = DDERR_GENERIC;
			break;
		}

		// Lock source
		D3DLOCKED_RECT SrcLockRect = {};
		if (FormatMismatch ||
			(!IsPixelFormatRGB(pSourceSurface->surfaceDesc2.ddpfPixelFormat) &&
				!IsPixelFormatPalette(pSourceSurface->surfaceDesc2.ddpfPixelFormat)))
		{
			// Use offscreen surface to handle DXT, FourCCs or format mismatch

			if (IsColorKey)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: color key not supported for format conversions: " <<
					" Format: " << SrcFormat << "-->" << DestFormat);
			}

			// Create offscreen surface
			if (!pSourceSurface->tmpSystemMem.Offscreen ||
				pSourceSurface->tmpSystemMem.OffscreenFormat != surface.Format)
			{
				// Release offscreen surface
				if (pSourceSurface->tmpSystemMem.Offscreen)
				{
					ULONG ref = pSourceSurface->tmpSystemMem.Offscreen->Release();
					if (ref)
					{
						Logging::Log() << __FUNCTION__ << " Error: there is still a reference to 'tmpSystemMem.Offscreen' " << ref;
					}
					pSourceSurface->tmpSystemMem.Offscreen = nullptr;
					pSourceSurface->tmpSystemMem.OffscreenFormat = D3DFMT_UNKNOWN;
				}

				// Create offscreen surface with dest format
				if (FAILED((*d3d9Device)->CreateOffscreenPlainSurface(pSourceSurface->surface.Width, pSourceSurface->surface.Height, surface.Format, D3DPOOL_SYSTEMMEM, &pSourceSurface->tmpSystemMem.Offscreen, nullptr)))
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create offplain tmpSystemMem.Surface. Size: " << pSourceSurface->surface.Width << "x" << pSourceSurface->surface.Height << " Format: " << surface.Format);

					hr = DDERR_GENERIC;
					break;
				}
				pSourceSurface->tmpSystemMem.OffscreenFormat = surface.Format;
			}

			// Use D3DX to convert the format to dest format (and dest palette)
			if (pSourceSurface->surface.UsingSurfaceMemory)
			{
				INT SrcPitch = (pSourceSurface->surfaceDesc2.dwFlags & DDSD_PITCH) && pSourceSurface->surfaceDesc2.lPitch
					? pSourceSurface->surfaceDesc2.lPitch
					: pSourceSurface->surfaceDesc2.dwWidth * pSourceSurface->surface.BitCount / 8;

				hr = LoadSurfaceFromMemory(pSourceSurface->tmpSystemMem.Offscreen, surface.PaletteEntryArray, SrcRect, pSourceSurface->surfaceDesc2.lpSurface, pSourceSurface->surface.Format, SrcPitch, pSourceSurface->surface.PaletteEntryArray);
			}
			else if (pSourceSurface->IsUsingEmulation())
			{
				hr = LoadSurfaceFromMemory(pSourceSurface->tmpSystemMem.Offscreen, surface.PaletteEntryArray, SrcRect, pSourceSurface->surface.emu->pBits, pSourceSurface->surface.emu->Format, pSourceSurface->surface.emu->Pitch, pSourceSurface->surface.PaletteEntryArray);
			}
			else
			{
				ScopedGetMipMapContext Src(pSourceSurface, SrcMipMapLevel);

				if (!Src.GetSurface())
				{
					LOG_LIMIT(100, __FUNCTION__ << " Error: could not get source surface level: " << Src.GetSurface());

					hr = DDERR_GENERIC;
					break;
				}

				hr = D3DXLoadSurfaceFromSurface(pSourceSurface->tmpSystemMem.Offscreen, surface.PaletteEntryArray, &SrcRect, Src.GetSurface(), pSourceSurface->surface.PaletteEntryArray, &SrcRect, D3DX_FILTER_NONE, 0);
			}

			// Check if failed to convert format
			if (FAILED(hr))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to convert format to offplain tmpSystemMem.Surface. Format: " << pSourceSurface->surface.Format);

				hr = DDERR_GENERIC;
				break;
			}

			// Lock offscreen surface
			if (FAILED(pSourceSurface->tmpSystemMem.Offscreen->LockRect(&SrcLockRect, &SrcRect, D3DLOCK_READONLY)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not lock offscreen source surface " << SrcRect);

				hr = DDERR_GENERIC;
				break;
			}

			UnlockOffscreen = true;
		}
		else
		{
			// Lock source when surface format matches
			if (FAILED(pSourceSurface->IsUsingEmulation()
				? pSourceSurface->LockEmulatedSurface(&SrcLockRect, &SrcRect)
				: pSourceSurface->LockD3d9Surface(&SrcLockRect, &SrcRect, D3DLOCK_READONLY, SrcMipMapLevel)) ||
				!SrcLockRect.pBits)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: could not lock source surface " << SrcRect);
				hr = pSourceSurface->IsSurfaceBusy(MipMapLevel) ?
					DDERR_SURFACEBUSY :
					DDERR_GENERIC;
				break;
			}

			UnlockSrc = true;

			// Use a separate buffer if source and destination are the same surface
			if (pSourceSurface == this && MipMapLevel == SrcMipMapLevel)
			{
				const size_t Size = SrcRectWidth * ByteCount * SrcRectHeight;

				if (Size > ByteArray.size())
				{
					ByteArray.resize(Size);
				}

				BYTE* SrcBuffer = (BYTE*)SrcLockRect.pBits;
				BYTE* DestBuffer = (BYTE*)ByteArray.data();
				const INT DestPitch = SrcRectWidth * ByteCount;

				for (LONG y = 0; y < SrcRectHeight; ++y)
				{
					memcpy(DestBuffer, SrcBuffer, SrcRectWidth * ByteCount);
					SrcBuffer += SrcLockRect.Pitch;
					DestBuffer += DestPitch;
				}

				SrcLockRect.pBits = ByteArray.data();
				SrcLockRect.Pitch = DestPitch;

				if (UnlockSrc)
				{
					pSourceSurface->IsUsingEmulation() ?
						DD_OK : pSourceSurface->UnLockD3d9Surface(SrcMipMapLevel);
					UnlockSrc = false;
				}
			}
		}

		// Lock destination
		if (FAILED(IsUsingEmulation() ?
			LockEmulatedSurface(&DestLockRect, &DestRect) :
			LockD3d9Surface(&DestLockRect, &DestRect, 0, MipMapLevel)) ||
			!DestLockRect.pBits)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not lock destination surface " << DestRect);
			hr = IsSurfaceLocked(MipMapLevel) ?
				DDERR_SURFACEBUSY : DDERR_GENERIC;
			break;
		}

		UnlockDest = true;

		BYTE* SrcBuffer = (BYTE*)SrcLockRect.pBits;
		BYTE* DestBuffer = (BYTE*)DestLockRect.pBits;

		INT DestPitch = DestLockRect.Pitch;
		if (IsMirrorUpDown)
		{
			DestPitch = -DestLockRect.Pitch;
			DestBuffer += DestLockRect.Pitch * (DestRectHeight - 1);
		}

		// Simple memory copy
		if (!IsStretchRect && !IsColorKey && !IsMirrorLeftRight)
		{
			if (!IsMirrorUpDown &&
				SrcLockRect.Pitch == DestLockRect.Pitch &&
				(DWORD)DestRectWidth == DestDesc2.dwWidth)
			{
				memcpy(DestBuffer, SrcBuffer, DestRectHeight * DestPitch);
			}
			else
			{
				for (LONG y = 0; y < DestRectHeight; ++y)
				{
					memcpy(DestBuffer, SrcBuffer, DestRectWidth * ByteCount);
					SrcBuffer += SrcLockRect.Pitch;
					DestBuffer += DestPitch;
				}
			}

			hr = DD_OK;
			break;
		}

		// Simple copy with color key and mirroring
		if (!IsStretchRect)
		{
			switch (ByteCount)
			{
			case 1:
				SimpleColorKeyCopy<BYTE>((BYTE)ColorKey, (BYTE)ColorKeyMask, SrcBuffer, DestBuffer, SrcLockRect.Pitch, DestPitch, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorLeftRight);
				break;

			case 2:
				SimpleColorKeyCopy<WORD>((WORD)ColorKey, (WORD)ColorKeyMask, SrcBuffer, DestBuffer, SrcLockRect.Pitch, DestPitch, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorLeftRight);
				break;

			case 3:
				SimpleColorKeyCopy<TRIBYTE>((TRIBYTE)ColorKey, (TRIBYTE)ColorKeyMask, SrcBuffer, DestBuffer, SrcLockRect.Pitch, DestPitch, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorLeftRight);
				break;

			case 4:
				SimpleColorKeyCopy<DWORD>((DWORD)ColorKey, (DWORD)ColorKeyMask, SrcBuffer, DestBuffer, SrcLockRect.Pitch, DestPitch, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorLeftRight);
				break;
			}

			hr = DD_OK;
			break;
		}

		// Complex copy for stretching, color key, and mirroring
		switch (ByteCount)
		{
		case 1:
			ComplexCopy<BYTE>((BYTE)ColorKey, (BYTE)ColorKeyMask, SrcLockRect, DestLockRect, SrcRectWidth, SrcRectHeight, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorUpDown, IsMirrorLeftRight);
			break;

		case 2:
			ComplexCopy<WORD>((WORD)ColorKey, (WORD)ColorKeyMask, SrcLockRect, DestLockRect, SrcRectWidth, SrcRectHeight, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorUpDown, IsMirrorLeftRight);
			break;

		case 3:
			ComplexCopy<TRIBYTE>((TRIBYTE)ColorKey, (TRIBYTE)ColorKeyMask, SrcLockRect, DestLockRect, SrcRectWidth, SrcRectHeight, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorUpDown, IsMirrorLeftRight);
			break;

		case 4:
			ComplexCopy<DWORD>((DWORD)ColorKey, (DWORD)ColorKeyMask, SrcLockRect, DestLockRect, SrcRectWidth, SrcRectHeight, DestRectWidth, DestRectHeight, IsColorKey, IsMirrorUpDown, IsMirrorLeftRight);
			break;
		}

		hr = DD_OK;
	} while (false);

	if (SUCCEEDED(hr))
	{
		// Remove scanlines before unlocking surface
		if (Config.DdrawRemoveScanlines && IsPrimaryOrBackBuffer())
		{
			LASTLOCK LLock;
			EmuScanLine.ScanlineWidth = DestRectWidth;
			LLock.Rect = DestRect;

			if (IsUsingEmulation())
			{
				LockEmulatedSurface(&LLock.LockedRect, &DestRect);
				RemoveScanlines(LLock);
			}
			else if (UnlockDest)
			{
				LLock.LockedRect = DestLockRect;
				RemoveScanlines(LLock);
			}
		}
	}

	// Unlock surfaces
	if (UnlockSrc)
	{
		pSourceSurface->IsUsingEmulation() ?
			DD_OK : pSourceSurface->UnLockD3d9Surface(SrcMipMapLevel);
	}

	if (UnlockDest)
	{
		IsUsingEmulation() ?
			DD_OK : UnLockD3d9Surface(MipMapLevel);
	}

	if (UnlockOffscreen)
	{
		pSourceSurface->tmpSystemMem.Offscreen->UnlockRect();
	}

	return hr;
}

inline HRESULT m_IDirectDrawSurfaceX::DrawSurfaceToRenderTarget(m_IDirectDrawSurfaceX* pSourceSurface, const RECT& SrcRect, const RECT& DestRect, D3DTEXTUREFILTERTYPE Filter, DWORD SrcMipMapLevel, D3DCOLOR RGBColorKey, bool IsColorKey, bool IsMirrorLeftRight, bool IsMirrorUpDown)
{
	if (!pSourceSurface ||
		(!(surface.Usage & D3DUSAGE_RENDERTARGET) && surface.Type != D3DTYPE_RENDERTARGET))
	{
		return DDERR_UNSUPPORTED;
	}

	// Get the destination surface.
	IDirect3DSurface9* pDestSurface = Get3DSurface();

	if (!pDestSurface)
	{
		return DDERR_GENERIC;
	}

	// Get render target dimensions.
	D3DSURFACE_DESC DestDesc = {};
	if (FAILED(pDestSurface->GetDesc(&DestDesc)))
	{
		return DDERR_GENERIC;
	}

	// Generate MipMaps.
	if (SrcMipMapLevel != 0 && !pSourceSurface->IsMipMapGenerated())
	{
		pSourceSurface->GenerateMipMapLevels();
	}

	// Check if color key changed
	if (pSourceSurface->surface.LastDrawTextureColorKey != RGBColorKey)
	{
		pSourceSurface->surface.IsDrawTextureDirty = true;
	}

	// The source must be usable as a texture.
	IDirect3DTexture9* pTexture =
		pSourceSurface->surface.Texture && !IsColorKey && !pSourceSurface->IsPalette()
		? pSourceSurface->surface.Texture
		: pSourceSurface->GetD9DrawTexture(RGBColorKey, IsColorKey);

	if (!pTexture)
	{
		return DDERR_UNSUPPORTED;
	}

	D3DSURFACE_DESC SrcDesc = {};
	if (FAILED(pTexture->GetLevelDesc(SrcMipMapLevel, &SrcDesc)))
	{
		return DDERR_GENERIC;
	}

	const float SrcWidth = static_cast<float>(SrcDesc.Width);
	const float SrcHeight = static_cast<float>(SrcDesc.Height);

	// Convert source RECT to texture coordinates.
	float u0 = SrcRect.left / SrcWidth;
	float v0 = SrcRect.top / SrcHeight;
	float u1 = SrcRect.right / SrcWidth;
	float v1 = SrcRect.bottom / SrcHeight;

	if (IsMirrorLeftRight)
	{
		std::swap(u0, u1);
	}

	if (IsMirrorUpDown)
	{
		std::swap(v0, v1);
	}

	// D3D9 screen-space coordinates.
	const float x0 = static_cast<float>(DestRect.left) - 0.5f;
	const float y0 = static_cast<float>(DestRect.top) - 0.5f;
	const float x1 = static_cast<float>(DestRect.right) - 0.5f;
	const float y1 = static_cast<float>(DestRect.bottom) - 0.5f;

	struct Vertex
	{
		float x, y, z, rhw;
		DWORD color;
		float u, v;
	};

	Vertex Vertices[4] =
	{
		{ x0, y0, 0.0f, 1.0f, 0xFFFFFFFF, u0, v0 },
		{ x1, y0, 0.0f, 1.0f, 0xFFFFFFFF, u1, v0 },
		{ x0, y1, 0.0f, 1.0f, 0xFFFFFFFF, u0, v1 },
		{ x1, y1, 0.0f, 1.0f, 0xFFFFFFFF, u1, v1 }
	};

	// Set the viewport to the destination render target.
	// The viewport is intentionally not restored.
	D3DVIEWPORT9 Viewport =
	{
		0,
		0,
		DestDesc.Width,
		DestDesc.Height,
		0.0f,
		1.0f
	};

	if (FAILED((*d3d9Device)->SetViewport(&Viewport)))
	{
		return DDERR_GENERIC;
	}

	// Save the current depth stencil.
	ComPtr<IDirect3DSurface9> OldDepthStencil;
	HRESULT hr = (*d3d9Device)->GetDepthStencilSurface(OldDepthStencil.GetAddressOf());
	if (FAILED(hr) && hr != D3DERR_NOTFOUND)
	{
		return DDERR_GENERIC;
	}
	hr = DD_OK;

	// Disable depth stencil.
	if (FAILED((*d3d9Device)->SetDepthStencilSurface(nullptr)))
	{
		return DDERR_GENERIC;
	}

	// Save the current render target.
	ComPtr<IDirect3DSurface9> OldRenderTarget;

	if (FAILED((*d3d9Device)->GetRenderTarget(0, OldRenderTarget.GetAddressOf())))
	{
		(*d3d9Device)->SetDepthStencilSurface(OldDepthStencil.Get());
		return DDERR_GENERIC;
	}

	// Set the destination render target.
	if (FAILED((*d3d9Device)->SetRenderTarget(0, pDestSurface)))
	{
		(*d3d9Device)->SetDepthStencilSurface(OldDepthStencil.Get());
		return DDERR_GENERIC;
	}

	// Save the texture stage states that we change.
	DWORD OldColorOp = 0;
	DWORD OldColorArg1 = 0;
	DWORD OldAlphaOp = 0;
	DWORD OldAlphaArg1 = 0;
	DWORD OldColorOp1 = 0;

	(*d3d9Device)->GetTextureStageState(0, D3DTSS_COLOROP, &OldColorOp);
	(*d3d9Device)->GetTextureStageState(0, D3DTSS_COLORARG1, &OldColorArg1);
	(*d3d9Device)->GetTextureStageState(0, D3DTSS_ALPHAOP, &OldAlphaOp);
	(*d3d9Device)->GetTextureStageState(0, D3DTSS_ALPHAARG1, &OldAlphaArg1);
	(*d3d9Device)->GetTextureStageState(1, D3DTSS_COLOROP, &OldColorOp1);

	// Save the sampler states that we change.
	DWORD OldMinFilter = 0;
	DWORD OldMagFilter = 0;
	DWORD OldMipFilter = 0;
	DWORD OldAddressU = 0;
	DWORD OldAddressV = 0;

	(*d3d9Device)->GetSamplerState(0, D3DSAMP_MINFILTER, &OldMinFilter);
	(*d3d9Device)->GetSamplerState(0, D3DSAMP_MAGFILTER, &OldMagFilter);
	(*d3d9Device)->GetSamplerState(0, D3DSAMP_MIPFILTER, &OldMipFilter);
	(*d3d9Device)->GetSamplerState(0, D3DSAMP_ADDRESSU, &OldAddressU);
	(*d3d9Device)->GetSamplerState(0, D3DSAMP_ADDRESSV, &OldAddressV);

	// Save the render states that we change.
	DWORD OldAlphaBlendEnable = 0;
	DWORD OldFogEnable = 0;
	DWORD OldZEnable = 0;
	DWORD OldStencilEnable = 0;
	DWORD OldCullMode = 0;
	DWORD OldClipping = 0;
	DWORD OldAlphaTestEnable = 0;
	DWORD OldAlphaFunc = 0;
	DWORD OldAlphaRef = 0;

	(*d3d9Device)->GetRenderState(D3DRS_ALPHABLENDENABLE, &OldAlphaBlendEnable);
	(*d3d9Device)->GetRenderState(D3DRS_FOGENABLE, &OldFogEnable);
	(*d3d9Device)->GetRenderState(D3DRS_ZENABLE, &OldZEnable);
	(*d3d9Device)->GetRenderState(D3DRS_STENCILENABLE, &OldStencilEnable);
	(*d3d9Device)->GetRenderState(D3DRS_CULLMODE, &OldCullMode);
	(*d3d9Device)->GetRenderState(D3DRS_CLIPPING, &OldClipping);
	(*d3d9Device)->GetRenderState(D3DRS_ALPHATESTENABLE, &OldAlphaTestEnable);
	(*d3d9Device)->GetRenderState(D3DRS_ALPHAFUNC, &OldAlphaFunc);
	(*d3d9Device)->GetRenderState(D3DRS_ALPHAREF, &OldAlphaRef);

	// Set up a simple textured XYZRHW draw.
	(*d3d9Device)->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	(*d3d9Device)->SetTexture(0, pTexture);

	(*d3d9Device)->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	(*d3d9Device)->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);

	Filter = Filter == D3DTEXF_NONE ? D3DTEXF_POINT : Filter;
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_MINFILTER, Filter);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_MAGFILTER, Filter);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_MIPFILTER, SrcMipMapLevel == 0 ? D3DTEXF_NONE : Filter);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

	// No lighting, fog, blending, or depth testing for a surface copy.
	(*d3d9Device)->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	(*d3d9Device)->SetRenderState(D3DRS_FOGENABLE, FALSE);
	(*d3d9Device)->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
	(*d3d9Device)->SetRenderState(D3DRS_STENCILENABLE, FALSE);
	(*d3d9Device)->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	(*d3d9Device)->SetRenderState(D3DRS_CLIPPING, FALSE);

	if (IsColorKey)
	{
		(*d3d9Device)->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
		(*d3d9Device)->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
		(*d3d9Device)->SetRenderState(D3DRS_ALPHAREF, (DWORD)0x01);
	}
	else
	{
		(*d3d9Device)->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	}

	const bool IsInScene = ddrawParent->IsInScene();
	bool BeganScene = false;

	if (!IsInScene)
	{
		hr = (*d3d9Device)->BeginScene();
		if (SUCCEEDED(hr))
		{
			BeganScene = true;
		}
	}

	if (SUCCEEDED(hr))
	{
		hr = (*d3d9Device)->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, Vertices, sizeof(Vertex));
	}

	if (BeganScene)
	{
		(*d3d9Device)->EndScene();
	}

	// Restore texture stage states.
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_COLOROP, OldColorOp);
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_COLORARG1, OldColorArg1);
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_ALPHAOP, OldAlphaOp);
	(*d3d9Device)->SetTextureStageState(0, D3DTSS_ALPHAARG1, OldAlphaArg1);
	(*d3d9Device)->SetTextureStageState(1, D3DTSS_COLOROP, OldColorOp1);

	// Restore sampler states.
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_MINFILTER, OldMinFilter);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_MAGFILTER, OldMagFilter);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_MIPFILTER, OldMipFilter);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_ADDRESSU, OldAddressU);
	(*d3d9Device)->SetSamplerState(0, D3DSAMP_ADDRESSV, OldAddressV);

	// Restore render states.
	(*d3d9Device)->SetRenderState(D3DRS_ALPHABLENDENABLE, OldAlphaBlendEnable);
	(*d3d9Device)->SetRenderState(D3DRS_FOGENABLE, OldFogEnable);
	(*d3d9Device)->SetRenderState(D3DRS_ZENABLE, OldZEnable);
	(*d3d9Device)->SetRenderState(D3DRS_STENCILENABLE, OldStencilEnable);
	(*d3d9Device)->SetRenderState(D3DRS_CULLMODE, OldCullMode);
	(*d3d9Device)->SetRenderState(D3DRS_CLIPPING, OldClipping);
	(*d3d9Device)->SetRenderState(D3DRS_ALPHATESTENABLE, OldAlphaTestEnable);
	(*d3d9Device)->SetRenderState(D3DRS_ALPHAFUNC, OldAlphaFunc);
	(*d3d9Device)->SetRenderState(D3DRS_ALPHAREF, OldAlphaRef);

	// Restore render target and depth stencil.
	(*d3d9Device)->SetTexture(0, nullptr);
	(*d3d9Device)->SetRenderTarget(0, OldRenderTarget.Get());
	(*d3d9Device)->SetDepthStencilSurface(OldDepthStencil.Get());

	return SUCCEEDED(hr) ? DD_OK : DDERR_GENERIC;
}

HRESULT m_IDirectDrawSurfaceX::CopyZBuffer(m_IDirectDrawSurfaceX* pSourceSurface, RECT* pSourceRect, RECT* pDestRect, bool DepthFill, DWORD DepthColor)
{
	// Check parameters
	if (!pSourceSurface)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: invalid parameters!");
		return DDERR_INVALIDPARAMS;
	}

	// Check and normalize rectangles
	RECT SrcRect = {}, DestRect = {};
	if (!pSourceSurface->CheckCoordinates(SrcRect, pSourceRect, &pSourceSurface->surfaceDesc2) ||
		!CheckCoordinates(DestRect, pDestRect, &surfaceDesc2))
	{
		return DDERR_INVALIDRECT;
	}

	// Check destination system memory compatibility
	if (surface.Pool == D3DPOOL_SYSTEMMEM &&
		(pSourceSurface->surface.Pool != D3DPOOL_SYSTEMMEM || pSourceSurface->surface.Format != surface.Format))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: destination surface cannot be system memory for mismatching surfaces!");
		return DDERR_UNSUPPORTED;
	}

	const bool VideoMemoryBlt =
		pSourceSurface->surface.Pool == D3DPOOL_DEFAULT &&
		surface.Pool == D3DPOOL_DEFAULT;

	// Z-buffer fill value (always scale to 16-bit)
	float depthValue = static_cast<float>(DepthColor & 0xFFFF) / static_cast<float>(0xFFFF);
	depthValue = CLAMP(depthValue, 0.0f, 1.0f);

	// Validate Z-buffer copy
	if (!DepthFill)
	{
		if (pSourceSurface == this)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: source and destination surfaces cannot be the same!");
			return DDERR_UNSUPPORTED;
		}

		if (pSourceSurface->surface.Format != surface.Format)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: source and destination surfaces must be the same format: " << pSourceSurface->surface.Format << " -> " << surface.Format);
			return DDERR_UNSUPPORTED;
		}

		if (VideoMemoryBlt &&
			(DestRect.left || DestRect.top ||
				DestRect.right < (LONG)surface.Width ||
				DestRect.bottom < (LONG)surface.Height ||
				SrcRect.left || SrcRect.top ||
				SrcRect.right != DestRect.right ||
				SrcRect.bottom != DestRect.bottom ||
				SrcRect.right < (LONG)pSourceSurface->surface.Width ||
				SrcRect.bottom < (LONG)pSourceSurface->surface.Height))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: depth buffer copy cannot copy sub-rectangles!");
			return DDERR_UNSUPPORTED;
		}

		if (abs((SrcRect.right - SrcRect.left) - (DestRect.right - DestRect.left)) > 1 ||
			abs((SrcRect.bottom - SrcRect.top) - (DestRect.bottom - DestRect.top)) > 1)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: stretched rect not supported!");
			return DDERR_UNSUPPORTED;
		}

		if (pSourceSurface->surface.BitCount != 16 &&
			pSourceSurface->surface.BitCount != 24 &&
			pSourceSurface->surface.BitCount != 32)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid BitCount for source depth buffer: " << pSourceSurface->surface.BitCount);
			return DDERR_UNSUPPORTED;
		}
	}

	// Clip source and destination rectangles to the same dimensions
	const LONG Width = min(SrcRect.right - SrcRect.left, DestRect.right - DestRect.left);
	const LONG Height = min(SrcRect.bottom - SrcRect.top, DestRect.bottom - DestRect.top);

	SrcRect.right = SrcRect.left + Width;
	SrcRect.bottom = SrcRect.top + Height;
	DestRect.right = DestRect.left + Width;
	DestRect.bottom = DestRect.top + Height;

	ScopedCriticalSection ThreadLockDD(
		DdrawWrapper::GetDDCriticalSection(),
		DdrawWrapper::GetDDCriticalSection() != GetCriticalSection());
	ScopedCriticalSection ThreadLock(GetCriticalSection());

	// Check interface after critical section
	CheckOnlyInterfaceSafty(this, __FUNCTION__, false);
	if (pSourceSurface != this)
	{
		CheckOnlyInterfaceSafty(pSourceSurface, __FUNCTION__, false);
	}

	// System-memory depth buffer
	if (surface.Pool == D3DPOOL_SYSTEMMEM)
	{
		if (DepthFill)
		{
			// Note: Not sure if clearing stencil is correct but it simplifies the depth fill
			// when using system memory because there is no need to merge stencil and depth.

			DWORD BPP = 0;
			DWORD Color = GetDepthColor(depthValue, surface.Format, BPP);

			if (BPP != 16 && BPP != 32)
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: incorrect BPP: " << BPP << " Format: " << surface.Format);
				return DDERR_GENERIC;
			}

			D3DLOCKED_RECT LockedRect = {};
			if (FAILED(surface.Surface->LockRect(&LockedRect, &DestRect, 0)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock surface!");
				return DDERR_GENERIC;
			}

			BYTE* BaseLine = reinterpret_cast<BYTE*>(LockedRect.pBits);

			if (BPP == 16)
			{
				WORD* Line = reinterpret_cast<WORD*>(BaseLine);
				const WORD FillColor = static_cast<WORD>(Color);

				for (LONG x = 0; x < Width; ++x)
				{
					Line[x] = FillColor;
				}
			}
			else
			{
				DWORD* Line = reinterpret_cast<DWORD*>(BaseLine);

				for (LONG x = 0; x < Width; ++x)
				{
					Line[x] = Color;
				}
			}

			for (LONG y = 1; y < Height; ++y)
			{
				memcpy(BaseLine + y * LockedRect.Pitch, BaseLine, LockedRect.Pitch);
			}

			surface.Surface->UnlockRect();
			return DD_OK;
		}

		if (pSourceSurface->surface.Pool == D3DPOOL_SYSTEMMEM)
		{
			D3DLOCKED_RECT SrcLockedRect = {}, DestLockedRect = {};

			if (FAILED(pSourceSurface->surface.Surface->LockRect(
				&SrcLockedRect, &SrcRect, D3DLOCK_READONLY)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock source surface!");
				return DDERR_GENERIC;
			}

			if (FAILED(surface.Surface->LockRect(&DestLockedRect, &DestRect, 0)))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to lock destination surface!");
				pSourceSurface->surface.Surface->UnlockRect();
				return DDERR_GENERIC;
			}

			const DWORD CopyPitch = min(SrcLockedRect.Pitch, DestLockedRect.Pitch);
			BYTE* SrcBuffer = reinterpret_cast<BYTE*>(SrcLockedRect.pBits);
			BYTE* DestBuffer = reinterpret_cast<BYTE*>(DestLockedRect.pBits);

			for (LONG y = 0; y < Height; ++y)
			{
				memcpy(DestBuffer, SrcBuffer, CopyPitch);
				SrcBuffer += SrcLockedRect.Pitch;
				DestBuffer += DestLockedRect.Pitch;
			}

			surface.Surface->UnlockRect();
			pSourceSurface->surface.Surface->UnlockRect();

			return DD_OK;
		}

		LOG_LIMIT(100, __FUNCTION__ << " Error: Bltting from video memory zbuffer to system memory not implemented!");
		return DDERR_UNSUPPORTED;
	}

	// Video-memory depth buffer copy
	if (!DepthFill && VideoMemoryBlt)
	{
		// Doesn't work on some games so keep disabled for now.
		/*
		bool InScene = ddrawParent->IsInScene();
		if (InScene)
		{
			(*d3d9Device)->EndScene();
		}

		HRESULT hr = (*d3d9Device)->StretchRect(
			pSourceSurface->surface.Surface, nullptr,
			surface.Surface, nullptr, D3DTEXF_NONE);

		if (FAILED(hr))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not copy depth buffer: "
				<< pSourceSurface->surfaceDesc2.ddsCaps << " -> "
				<< surfaceDesc2.ddsCaps << " "
				<< pSourceSurface->surface.Format << " -> "
				<< surface.Format << " " << (D3DERR)hr);
			hr = DDERR_GENERIC;
		}

		if (InScene)
		{
			(*d3d9Device)->BeginScene();
		}

		return hr;
		*/

		LOG_LIMIT(100, __FUNCTION__ << " Error: video memory zbuffer Blt not implemented!");
		return DDERR_UNSUPPORTED;
	}

	const bool IsUsingCurrentZBuffer =
		(ddrawParent->GetDepthStencilSurface() == this);

	// Set new depth stencil
	ComPtr<IDirect3DSurface9> pDepthStencil;
	if (!IsUsingCurrentZBuffer)
	{
		HRESULT hr = (*d3d9Device)->GetDepthStencilSurface(pDepthStencil.GetAddressOf());
		if (FAILED(hr) && hr != D3DERR_NOTFOUND)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get depth buffer: " << (DDERR)hr);
			return DDERR_GENERIC;
		}

		hr = (*d3d9Device)->SetDepthStencilSurface(surface.Surface);
		if (FAILED(hr))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to set depth buffer: " << (DDERR)hr);
			return DDERR_GENERIC;
		}
	}

	// Query surface sizes
	D3DSURFACE_DESC dsDesc = {};
	surface.Surface->GetDesc(&dsDesc);

	D3DSURFACE_DESC rtDesc = {};
	ComPtr<IDirect3DSurface9> pRenderTarget;

	if (SUCCEEDED((*d3d9Device)->GetRenderTarget(0, pRenderTarget.GetAddressOf())))
	{
		pRenderTarget->GetDesc(&rtDesc);
	}

	if (rtDesc.Width != dsDesc.Width || rtDesc.Height != dsDesc.Height)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: render target (" << rtDesc.Width << "x" << rtDesc.Height << ")"
			<< " and depth buffer (" << dsDesc.Width << "x" << dsDesc.Height << ") dimensions do not match!");
	}

	D3DVIEWPORT9 Viewport = { 0, 0, dsDesc.Width, dsDesc.Height, 0.0f, 1.0f };
	(*d3d9Device)->SetViewport(&Viewport);

	HRESULT hr = DD_OK;

	if (DepthFill)
	{
		RECT* pClearRect = pDestRect ? &DestRect : nullptr;

		// Note: Not sure if clearing stencil is correct but it makes video memory
		// consistent with system memory depth fills.
		DWORD Flags = D3DCLEAR_ZBUFFER;
		DWORD Stencil = 0;

		if (HasStencil(surface.Format))
		{
			Flags |= D3DCLEAR_STENCIL;
			Stencil = 0xFF;
		}

		hr = (*d3d9Device)->Clear(pClearRect ? 1 : 0, reinterpret_cast<D3DRECT*>(pClearRect), Flags, 0, depthValue, Stencil);

		if (FAILED(hr))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: failed to fill depth buffer: " << (DDERR)hr);
		}
	}
	else
	{
		switch (pSourceSurface->surface.BitCount)
		{
		case 16:
			hr = ComplexZBufferCopy<WORD>(*d3d9Device, pSourceSurface->surface.Surface, SrcRect, DestRect, surface.Format);
			break;

		case 24: // Depth surfaces are always padded to multiples of 4 bytes per pixel.
		case 32:
			hr = ComplexZBufferCopy<DWORD>(*d3d9Device, pSourceSurface->surface.Surface, SrcRect, DestRect, surface.Format);
			break;
		}
	}

	// Restore previous depth stencil
	if (!IsUsingCurrentZBuffer)
	{
		(*d3d9Device)->SetDepthStencilSurface(pDepthStencil.Get());
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::CopyToDrawTexture(LPRECT lpDestRect, D3DCOLOR RGBColorKey, bool OverRideColorKey)
{
	if (!surface.DrawTexture || (!surface.Texture && !surface.Surface))
	{
		return DDERR_GENERIC;
	}

	IDirect3DSurface9* SrcSurface = Get3DMipMapSurface(0);
	ComPtr<IDirect3DSurface9> DestSurface;
	if (!SrcSurface || FAILED(surface.DrawTexture->GetSurfaceLevel(0, DestSurface.GetAddressOf())))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get surface texture!");
		return DDERR_GENERIC;
	}

	// Update palette data
	const bool UsingPalette = IsPalette();
	if (UsingPalette)
	{
		UpdatePaletteData();
	}

	// Get color key
	if (!OverRideColorKey && (surfaceDesc2.dwFlags & DDSD_CKSRCBLT))
	{
		if (UsingPalette)
		{
			if (surface.PaletteEntryArray)
			{
				RGBQUAD PaletteEntry = surface.RGBPaletteArray[surfaceDesc2.ddckCKSrcBlt.dwColorSpaceLowValue & 0xFF];
				RGBColorKey = D3DCOLOR_ARGB(PaletteEntry.rgbReserved, PaletteEntry.rgbRed, PaletteEntry.rgbGreen, PaletteEntry.rgbBlue);
			}
		}
		else if (surfaceDesc2.ddpfPixelFormat.dwRGBBitCount)
		{
			RGBColorKey = GetARGBColorKey(surfaceDesc2.ddckCKSrcBlt.dwColorSpaceLowValue, surfaceDesc2.ddpfPixelFormat);
		}
	}

	if (IsUsingEmulation() &&
		FAILED(D3DXLoadSurfaceFromMemory(DestSurface.Get(), nullptr, lpDestRect, surface.emu->pBits, surface.emu->Format, surface.emu->Pitch, surface.PaletteEntryArray, lpDestRect, D3DX_FILTER_NONE, RGBColorKey)))
	{
		Logging::Log() << __FUNCTION__ " Error: failed to copy data from emulated surface: " << surface.Format << " " << (void*)RGBColorKey << " " << lpDestRect;
		return DDERR_GENERIC;
	}
	else if (FAILED(D3DXLoadSurfaceFromSurface(DestSurface.Get(), nullptr, lpDestRect, SrcSurface, surface.PaletteEntryArray, lpDestRect, D3DX_FILTER_NONE, RGBColorKey)))
	{
		Logging::Log() << __FUNCTION__ " Error: failed to copy data from surface: " << surface.Format << " " << (void*)RGBColorKey << " " << lpDestRect;
		return DDERR_GENERIC;
	}

	surface.IsDrawTextureDirty = false;
	surface.LastDrawTextureColorKey = RGBColorKey;

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::LoadSurfaceFromMemory(LPDIRECT3DSURFACE9 pDestSurface, const PALETTEENTRY* pDestPalette, const RECT& Rect, LPCVOID pSrcMemory, D3DFORMAT SrcFormat, UINT SrcPitch, const PALETTEENTRY* pSrcPalette)
{
	if (!pDestSurface)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: destination surface is NULL!");
		return DDERR_GENERIC;
	}

	if (!pSrcMemory)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: source memory is NULL!");
		return DDERR_GENERIC;
	}

	// Get actual surface format
	D3DSURFACE_DESC Desc = {};
	if (FAILED(pDestSurface->GetDesc(&Desc)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: failed to get surface description!");
		return DDERR_GENERIC;
	}

	// Validate rectangle dimensions
	if (Rect.left < 0 || Rect.top < 0 ||
		Rect.right > (LONG)Desc.Width || Rect.bottom > (LONG)Desc.Height ||
		Rect.left >= Rect.right || Rect.top >= Rect.bottom)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: invalid rectangle dimensions!");
		return DDERR_INVALIDRECT;
	}

	// Ensure bit counts match for manual copy
	const UINT SrcBitCount = GetBitCount(SrcFormat);
	const UINT DestBitCount = GetBitCount(Desc.Format);

	while (pSrcPalette == pDestPalette &&
		SrcBitCount == DestBitCount &&
		(SrcBitCount == 8 || SrcBitCount == 16 || SrcBitCount == 24 || SrcBitCount == 32) &&
		!(Desc.Usage & D3DUSAGE_RENDERTARGET) &&
		(SrcFormat == Desc.Format || GetFailoverFormat(SrcFormat) == Desc.Format))
	{
		// Calculate bytes per pixel
		const UINT BytesPerPixel = SrcBitCount / 8;
		const UINT RequiredPitch = (Rect.right - Rect.left) * BytesPerPixel;

		if (SrcPitch < RequiredPitch)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: source pitch is too small!");
			return DDERR_GENERIC;
		}

		// Lock destination surface
		D3DLOCKED_RECT LockedRect = {};
		if (FAILED(pDestSurface->LockRect(&LockedRect, nullptr, 0)) || !LockedRect.pBits)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: failed to lock destination surface!");
			break;
		}

		// Calculate source and destination buffers
		const BYTE* SrcBuffer = (const BYTE*)pSrcMemory + (SrcPitch * Rect.top) + (BytesPerPixel * Rect.left);
		BYTE* DestBuffer = (BYTE*)LockedRect.pBits + (LockedRect.Pitch * Rect.top) + (BytesPerPixel * Rect.left);

		// Calculate copy pitch and height
		const LONG CopyPitch = (Rect.right - Rect.left) * BytesPerPixel;
		const LONG CopyHeight = Rect.bottom - Rect.top;

		// Copy surface data row by row
		for (LONG row = 0; row < CopyHeight; ++row)
		{
			memcpy(DestBuffer, SrcBuffer, CopyPitch);
			SrcBuffer += SrcPitch;
			DestBuffer += LockedRect.Pitch;
		}

		// Unlock destination surface
		pDestSurface->UnlockRect();

		return DD_OK;
	}

	LOG_LIMIT(100, __FUNCTION__ << " Warning: using slower D3DXLoadSurfaceFromMemory for copy: " << SrcFormat << " -> " << Desc.Format);

	// Use D3DXLoadSurfaceFromMemory for format conversion
	if (FAILED(D3DXLoadSurfaceFromMemory(pDestSurface, pDestPalette, &Rect, pSrcMemory, SrcFormat, SrcPitch, pSrcPalette, &Rect, D3DX_FILTER_NONE, 0)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not copy surface using D3DXLoadSurfaceFromMemory!");
		return DDERR_GENERIC;
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CopyFromEmulatedSurface(LPRECT lpDestRect)
{
	if (!IsUsingEmulation())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not using emulation!");
		return DDERR_GENERIC;
	}

	// Update rect
	RECT DestRect = {};
	if (!CheckCoordinates(DestRect, lpDestRect, nullptr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpDestRect);
		return DDERR_INVALIDRECT;
	}

	// Get real d3d9 surface
	IDirect3DSurface9* pDestSurfaceD9 = Get3DMipMapSurface(0);
	if (!pDestSurfaceD9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not get real surface!");
		return DDERR_GENERIC;
	}

	// LoadSurfaceFromMemory to copy to the surface
	const D3DFORMAT Format = surface.Format == D3DFMT_P8 ? GetFailoverFormat(surface.Format) : surface.Format;
	if (FAILED(LoadSurfaceFromMemory(pDestSurfaceD9, DestRect, surface.emu->pBits, Format, surface.emu->Pitch)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not copy emulated surface: " << surface.Format);
		return DDERR_GENERIC;
	}

	// Update palette surface data
	if (!surface.DisplayTexture || FAILED(CopyEmulatedPaletteSurface(&DestRect)))
	{
		surface.IsPaletteDirty = IsPalette();
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CopyToEmulatedSurface(LPRECT lpDestRect)
{
	if (!IsUsingEmulation())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not using emulation!");
		return DDERR_GENERIC;
	}

	// Update rect
	RECT DestRect = {};
	if (!CheckCoordinates(DestRect, lpDestRect, nullptr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpDestRect);
		return DDERR_INVALIDRECT;
	}

	// Get lock for emulated surface
	D3DLOCKED_RECT EmulatedLockRect = {};
	if (FAILED(LockEmulatedSurface(&EmulatedLockRect, &DestRect)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not get emulated surface lock!");
		return DDERR_GENERIC;
	}

	// Get lock for real surface
	D3DLOCKED_RECT SrcLockRect = {};
	if (FAILED(LockD3d9Surface(&SrcLockRect, &DestRect, D3DLOCK_READONLY, 0)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not lock destination surface " << DestRect);
		return (IsSurfaceLocked()) ? DDERR_SURFACEBUSY : DDERR_GENERIC;
	}

	// Create buffer variables
	BYTE* EmulatedBuffer = (BYTE*)EmulatedLockRect.pBits;
	BYTE* SurfaceBuffer = (BYTE*)SrcLockRect.pBits;

	DWORD Height = (DestRect.bottom - DestRect.top);
	INT WidthPitch = min(SrcLockRect.Pitch, EmulatedLockRect.Pitch);

	HRESULT hr = DD_OK;

	// Copy real surface data to emulated surface
	switch ((DWORD)surface.Format)
	{
	case D3DFMT_X4R4G4B4:
	case D3DFMT_A4R4G4B4:
		for (LONG x = DestRect.top; x < DestRect.bottom; x++)
		{
			WORD* EmulatedBufferLoop = (WORD*)EmulatedBuffer;
			DWORD* SurfaceBufferLoop = (DWORD*)SurfaceBuffer;
			for (LONG y = DestRect.left; y < DestRect.right; y++)
			{
				*EmulatedBufferLoop = D3DFMT_A8R8G8B8_TO_A4R4G4B4(*SurfaceBufferLoop);
				EmulatedBufferLoop++;
				SurfaceBufferLoop++;
			}
			EmulatedBuffer += EmulatedLockRect.Pitch;
			SurfaceBuffer += SrcLockRect.Pitch;
		}
		break;
	case D3DFMT_R8G8B8:
		for (LONG x = DestRect.top; x < DestRect.bottom; x++)
		{
			TRIBYTE* EmulatedBufferLoop = (TRIBYTE*)EmulatedBuffer;
			DWORD* SurfaceBufferLoop = (DWORD*)SurfaceBuffer;
			for (LONG y = DestRect.left; y < DestRect.right; y++)
			{
				*EmulatedBufferLoop = *(TRIBYTE*)SurfaceBufferLoop;
				EmulatedBufferLoop++;
				SurfaceBufferLoop++;
			}
			EmulatedBuffer += EmulatedLockRect.Pitch;
			SurfaceBuffer += SrcLockRect.Pitch;
		}
		break;
	case D3DFMT_B8G8R8:
		for (LONG x = DestRect.top; x < DestRect.bottom; x++)
		{
			TRIBYTE* EmulatedBufferLoop = (TRIBYTE*)EmulatedBuffer;
			DWORD* SurfaceBufferLoop = (DWORD*)SurfaceBuffer;
			for (LONG y = DestRect.left; y < DestRect.right; y++)
			{
				DWORD Pixel = D3DFMT_X8R8G8B8_TO_B8G8R8(*SurfaceBufferLoop);
				*EmulatedBufferLoop = *(TRIBYTE*)&Pixel;
				EmulatedBufferLoop++;
				SurfaceBufferLoop++;
			}
			EmulatedBuffer += EmulatedLockRect.Pitch;
			SurfaceBuffer += SrcLockRect.Pitch;
		}
		break;
	case D3DFMT_X8B8G8R8:
	case D3DFMT_A8B8G8R8:
		for (LONG x = DestRect.top; x < DestRect.bottom; x++)
		{
			DWORD* EmulatedBufferLoop = (DWORD*)EmulatedBuffer;
			DWORD* SurfaceBufferLoop = (DWORD*)SurfaceBuffer;
			for (LONG y = DestRect.left; y < DestRect.right; y++)
			{
				*EmulatedBufferLoop = D3DFMT_A8R8G8B8_TO_A8B8G8R8(*SurfaceBufferLoop);
				EmulatedBufferLoop++;
				SurfaceBufferLoop++;
			}
			EmulatedBuffer += EmulatedLockRect.Pitch;
			SurfaceBuffer += SrcLockRect.Pitch;
		}
		break;
	default:
		if (SrcLockRect.Pitch == EmulatedLockRect.Pitch && (DWORD)(DestRect.right - DestRect.left) == surfaceDesc2.dwWidth)
		{
			memcpy(EmulatedBuffer, SurfaceBuffer, SrcLockRect.Pitch * Height);
		}
		else if (surface.emu->bmi->bmiHeader.biBitCount == surface.BitCount)
		{
			for (UINT x = 0; x < Height; x++)
			{
				memcpy(EmulatedBuffer, SurfaceBuffer, WidthPitch);
				EmulatedBuffer += EmulatedLockRect.Pitch;
				SurfaceBuffer += SrcLockRect.Pitch;
			}
		}
		else
		{
			hr = DDERR_GENERIC;
			LOG_LIMIT(100, __FUNCTION__ << " Error: emulated surface format not supported: " << surface.Format);
		}
	}

	// Unlock surface
	UnLockD3d9Surface(0);

	// Update palette surface data
	if (!surface.DisplayTexture || FAILED(CopyEmulatedPaletteSurface(&DestRect)))
	{
		surface.IsPaletteDirty = IsPalette();
	}

	return hr;
}

HRESULT m_IDirectDrawSurfaceX::CopyEmulatedPaletteSurface(LPRECT lpDestRect)
{
	if (!IsPalette() || !d3d9Device || !*d3d9Device)
	{
		return DDERR_GENERIC;
	}

	if (!IsUsingEmulation())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not using emulation!");
		return DDERR_GENERIC;
	}

	ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection());

	// Set new palette data
	UpdatePaletteData();

	// Check for palette entry data
	if (!surface.PaletteEntryArray)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: could not get palette data!");
		return DDERR_GENERIC;
	}

	// Create emulated texture for palettes
	if (!surface.DisplayTexture)
	{
		const D3DPOOL TexturePool = IsPrimaryOrBackBuffer() ? D3DPOOL_MANAGED :
			(surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ? D3DPOOL_SYSTEMMEM : D3DPOOL_MANAGED;
		const DWORD Width = surface.Width;
		const DWORD Height = surfaceDesc2.dwHeight;
		LOG_LIMIT(3, __FUNCTION__ << " Creating palette display surface texture. Size: " << Width << "x" << Height << " dwCaps: " << surfaceDesc2.ddsCaps);
		if (FAILED(((*d3d9Device)->CreateTexture(Width, Height, 1, 0, D3DFMT_X8R8G8B8, TexturePool, &surface.DisplayTexture, nullptr))))
		{
			// Try failover format
			if (FAILED(((*d3d9Device)->CreateTexture(Width, Height, 1, 0, GetFailoverFormat(D3DFMT_X8R8G8B8), TexturePool, &surface.DisplayTexture, nullptr))))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Error: failed to create palette display surface texture. Size: " << Width << "x" << Height << " Format: " << D3DFMT_X8R8G8B8 << " dwCaps: " << surfaceDesc2.ddsCaps);
				return DDERR_GENERIC;
			}
		}
	}

	// Update rect, if palette surface is dirty then update the whole surface
	RECT DestRect = {};
	if (!CheckCoordinates(DestRect, (surface.IsPaletteDirty ? nullptr : lpDestRect), nullptr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpDestRect);
		return DDERR_INVALIDRECT;
	}

	// Get palette display context surface
	if (!surface.DisplayContext)
	{
		if (FAILED(surface.DisplayTexture->GetSurfaceLevel(0, &surface.DisplayContext)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not get palette display context surface!");
			return DDERR_GENERIC;
		}
	}

	// Use LoadSurfaceFromMemory to copy to the surface
	if (FAILED(LoadSurfaceFromMemory(surface.DisplayContext, DestRect, surface.emu->pBits, D3DFMT_P8, surface.emu->Pitch)))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: could not copy palette display texture: " << surface.Format);
		return DDERR_GENERIC;
	}

	// Reset palette texture dirty flag
	surface.IsPaletteDirty = false;

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::GetFlipList(std::vector<m_IDirectDrawSurfaceX*>& FlipList, LPDIRECTDRAWSURFACE7 lpDDSurfaceTargetOverride)
{
	FlipList.push_back(this);

	// If SurfaceTargetOverride then use that surface
	if (lpDDSurfaceTargetOverride)
	{
		m_IDirectDrawSurfaceX* lpTargetSurface = nullptr;

		lpDDSurfaceTargetOverride->QueryInterface(IID_GetInterfaceX, (LPVOID*)&lpTargetSurface);

		// Check backbuffer
		HRESULT hr = CheckBackBufferForFlip(lpTargetSurface);
		if (FAILED(hr))
		{
			return hr;
		}

		FlipList.push_back(lpTargetSurface);
	}
	// Get list for all attached surfaces
	else
	{
		m_IDirectDrawSurfaceX* lpTargetSurface = this;
		do {
			DWORD dwCaps = 0;

			// Loop through each surface
			m_IDirectDrawSurfaceX* lpLastTargetSurface = lpTargetSurface;
			for (const auto& it : lpTargetSurface->AttachedSurfaceMap)
			{
				dwCaps = it.pSurface->GetSurfaceCaps().dwCaps;
				if (dwCaps & DDSCAPS_FLIP)
				{
					lpTargetSurface = it.pSurface;
					break;
				}
			}

			// Stop looping when frontbuffer is found
			if (!lpTargetSurface || lpTargetSurface == this || lpTargetSurface == lpLastTargetSurface || dwCaps & DDSCAPS_FRONTBUFFER)
			{
				break;
			}

			// Check backbuffer
			HRESULT hr = CheckBackBufferForFlip(lpTargetSurface);
			if (FAILED(hr))
			{
				return hr;
			}

			// Add target surface to list
			FlipList.push_back(lpTargetSurface);

		} while (true);
	}

	return DD_OK;
}

void m_IDirectDrawSurfaceX::CopyGDIToPrimaryAndBackbuffer()
{
	if (Config.D3d9to9Ex || Config.EnableWindowMode)
	{
		return;
	}

	// Check for device interface
	HRESULT c_hr = CheckInterface(__FUNCTION__, true, true, false);
	if (FAILED(c_hr))
	{
		return;
	}

	// Create flip list
	std::vector<m_IDirectDrawSurfaceX*> FlipList;
	if (FAILED(GetFlipList(FlipList, nullptr)))
	{
		return;
	}

	HWND hWnd = ddrawParent->GetPresentationHwnd();
	if (!IsWindow(hWnd) || IsIconic(hWnd))
	{
		Logging::Log() << __FUNCTION__ << " Error: Failed to copy from GDI after device lost!";
		return;
	}

	HDC hdcWindow = ::GetDC(nullptr);
	if (!hdcWindow)
	{
		Logging::Log() << __FUNCTION__ << " Error: Failed to get window DC after device lost!";
		return;
	}

	for (const auto& entry : FlipList)
	{
		HDC hdcSurface = nullptr;
		if (FAILED(entry->GetDC(&hdcSurface, 0)))
		{
			Logging::Log() << __FUNCTION__ << " Error: Failed to get surface DC after device lost!";
			break;
		}

		if (!BitBlt(hdcSurface, 0, 0, surface.Width, surface.Height, hdcWindow, 0, 0, SRCCOPY))
		{
			Logging::Log() << __FUNCTION__ << " Error: Failed to BitBlt GDI to surface after device lost!";
		}
		entry->LostDeviceBackup.clear();

		entry->ReleaseDC(hdcSurface, 0);
	}

	::ReleaseDC(nullptr, hdcWindow);
}

HRESULT m_IDirectDrawSurfaceX::CopyEmulatedSurfaceFromGDI(LPRECT lpDestRect)
{
	if (!IsUsingEmulation())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not using emulation!");
		return DDERR_GENERIC;
	}

	// Check for forground window
	HWND DDraw_hWnd = ddrawParent->GetHwnd();
	HWND Forground_hWnd = Utils::GetTopLevelWindowOfCurrentProcess();
	bool UsingForgroundWindow = (DDraw_hWnd != Forground_hWnd && Utils::IsWindowRectEqualOrLarger(Forground_hWnd, DDraw_hWnd));

	// Get hWnd
	HWND hWnd = (UsingForgroundWindow) ? Forground_hWnd : DDraw_hWnd;
	if (!hWnd || !DDraw_hWnd)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Cannot get window handle!");
		return DDERR_GENERIC;
	}

	// Check for iconic window
	if (IsIconic(hWnd) || IsIconic(DDraw_hWnd))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Window is iconic!");
		return DDERR_GENERIC;
	}

	// Update rect
	RECT DestRect = {};
	if (!CheckCoordinates(DestRect, lpDestRect, nullptr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpDestRect);
		return DDERR_INVALIDRECT;
	}

	// Clip rect
	RECT ClientRect = {};
	if (GetClientRect(DDraw_hWnd, &ClientRect) && MapWindowPoints(DDraw_hWnd, HWND_DESKTOP, (LPPOINT)&ClientRect, 2))
	{
		DestRect.left = max(DestRect.left, ClientRect.left);
		DestRect.top = max(DestRect.top, ClientRect.top);
		DestRect.right = min(DestRect.right, ClientRect.right);
		DestRect.bottom = min(DestRect.bottom, ClientRect.bottom);
	}

	// Validate rect
	if (DestRect.left >= DestRect.right || DestRect.top >= DestRect.bottom)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid DestRect: " << DestRect);
		return DDERR_GENERIC;
	}

	// Get rect size
	RECT MapRect = DestRect;
	MapWindowPoints(hWnd, HWND_DESKTOP, (LPPOINT)&MapRect, 2);

	// Get hdc
	HDC hdc = (UsingForgroundWindow) ? ::GetDC(hWnd) : ddrawParent->GetDC();
	if (!hdc)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Cannot get window DC!");
		return DDERR_GENERIC;
	}

	// Set new palette data
	UpdatePaletteData();

	// Blt to GDI
	BitBlt(surface.emu->DC, MapRect.left, MapRect.top, MapRect.right - MapRect.left, MapRect.bottom - MapRect.top, hdc, DestRect.left, DestRect.top, SRCCOPY);

	// Release DC
	if (UsingForgroundWindow)
	{
		::ReleaseDC(hWnd, hdc);
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::CopyEmulatedSurfaceToGDI(LPRECT lpDestRect)
{
	if (!IsUsingEmulation())
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not using emulation!");
		return DDERR_GENERIC;
	}

	// Check for forground window
	HWND DDraw_hWnd = ddrawParent->GetHwnd();
	HWND Forground_hWnd = Utils::GetTopLevelWindowOfCurrentProcess();
	bool UsingForgroundWindow = (DDraw_hWnd != Forground_hWnd && Utils::IsWindowRectEqualOrLarger(Forground_hWnd, DDraw_hWnd));

	// Get hWnd
	HWND hWnd = (UsingForgroundWindow) ? Forground_hWnd : DDraw_hWnd;
	if (!hWnd || !DDraw_hWnd)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Cannot get window handle!");
		return DDERR_GENERIC;
	}

	// Check for iconic window
	if (IsIconic(hWnd) || IsIconic(DDraw_hWnd))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Window is iconic!");
		return DDERR_GENERIC;
	}

	// Update rect
	RECT DestRect = {};
	if (!CheckCoordinates(DestRect, lpDestRect, nullptr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << lpDestRect);
		return DDERR_INVALIDRECT;
	}

	// Clip rect
	RECT ClientRect = {};
	if (GetClientRect(DDraw_hWnd, &ClientRect) && MapWindowPoints(DDraw_hWnd, HWND_DESKTOP, (LPPOINT)&ClientRect, 2))
	{
		DestRect.left = max(DestRect.left, ClientRect.left);
		DestRect.top = max(DestRect.top, ClientRect.top);
		DestRect.right = min(DestRect.right, ClientRect.right);
		DestRect.bottom = min(DestRect.bottom, ClientRect.bottom);
	}

	// Validate rect
	if (DestRect.left >= DestRect.right || DestRect.top >= DestRect.bottom)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << DestRect);
		return DDERR_GENERIC;
	}

	// Get rect size
	RECT MapRect = DestRect;
	MapWindowPoints(HWND_DESKTOP, hWnd, (LPPOINT)&MapRect, 2);

	// Get hdc
	HDC hdc = (UsingForgroundWindow) ? ::GetDC(hWnd) : ddrawParent->GetDC();
	if (!hdc)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Cannot get window DC!");
		return DDERR_GENERIC;
	}

	// Set new palette data
	UpdatePaletteData();

	// Blt to GDI
	BitBlt(hdc, MapRect.left, MapRect.top, MapRect.right - MapRect.left, MapRect.bottom - MapRect.top, surface.emu->DC, DestRect.left, DestRect.top, SRCCOPY);

	// Release DC
	if (UsingForgroundWindow)
	{
		::ReleaseDC(hWnd, hdc);
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::GetPresentWindowRect(LPRECT pRect, RECT& DestRect)
{
	if (!PrimaryDisplayTexture)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Primary display texture missing!");
		return DDERR_GENERIC;
	}

	// Get hWnd
	HWND hWnd = ddrawParent->GetHwnd();
	if (!hWnd)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Cannot get window handle!");
		return DDERR_GENERIC;
	}

	// Check for iconic window
	if (IsIconic(hWnd))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Window is iconic!");
		return DDERR_GENERIC;
	}

	// Clip rect
	RECT Rect = pRect ? *pRect : RECT{ 0, 0, (LONG)surfaceDesc2.dwWidth, (LONG)surfaceDesc2.dwHeight };
	RECT ClientRect = {};
	if (GetClientRect(hWnd, &ClientRect) && MapWindowPoints(hWnd, HWND_DESKTOP, (LPPOINT)&ClientRect, 2))
	{
		Rect.left = max(Rect.left, ClientRect.left);
		Rect.top = max(Rect.top, ClientRect.top);
		Rect.right = min(Rect.right, ClientRect.right);
		Rect.bottom = min(Rect.bottom, ClientRect.bottom);
	}

	// Get map points
	RECT MapClient = Rect;
	MapWindowPoints(HWND_DESKTOP, hWnd, (LPPOINT)&MapClient, 2);

	// Validate MapClient rect
	if (!ClipRectToBounds(&MapClient, surfaceDesc2.dwWidth, surfaceDesc2.dwHeight))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid MapClient rect: " << Rect);
		return DDERR_GENERIC;
	}

	// Validate rect
	if (!ClipRectToBounds(&Rect, surfaceDesc2.dwWidth, surfaceDesc2.dwHeight))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Invalid rect: " << Rect);
		return DDERR_GENERIC;
	}

	// Get source surface
	IDirect3DSurface9* pSourceSurfaceD9 = Get3DMipMapSurface(0);
	if (!pSourceSurfaceD9)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Failed to get source surface!");
		return DDERR_GENERIC;
	}

	// Get destination surface
	ComPtr<IDirect3DSurface9> pDestSurfaceD9;
	if (FAILED(PrimaryDisplayTexture->GetSurfaceLevel(0, pDestSurfaceD9.GetAddressOf())))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Failed to get destination surface!");
		return DDERR_GENERIC;
	}

	// Copy surface
	HRESULT hr = DDERR_GENERIC;
	if (IsD9UsingVideoMemory())
	{
		hr = (*d3d9Device)->StretchRect(pSourceSurfaceD9, &Rect, pDestSurfaceD9.Get(), &MapClient, D3DTEXF_NONE);
	}
	else
	{
		hr = (*d3d9Device)->UpdateSurface(pSourceSurfaceD9, &Rect, pDestSurfaceD9.Get(), (LPPOINT)&MapClient);
	}

	if (FAILED(hr))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: Failed to copy surface: " << Rect << " -> " << MapClient);
		return DDERR_GENERIC;
	}

	DestRect = MapClient;

	return DD_OK;
}

void m_IDirectDrawSurfaceX::RemoveClipper(m_IDirectDrawClipper* ClipperToRemove)
{
	if (ClipperToRemove == attachedClipper)
	{
		SetClipper(nullptr);
	}
}

void m_IDirectDrawSurfaceX::RemovePalette(m_IDirectDrawPalette* PaletteToRemove)
{
	if (PaletteToRemove == attachedPalette)
	{
		SetPalette(nullptr);
	}
}

void m_IDirectDrawSurfaceX::UpdatePaletteData()
{
	// Check surface format
	if (!IsPalette())
	{
		return;
	}

	DWORD NewPaletteUSN = 0;
	const PALETTEENTRY* NewPaletteEntry = nullptr;
	const RGBQUAD* NewRGBPalette = nullptr;

	// Get palette data
	if (attachedPalette)
	{
		NewPaletteUSN = attachedPalette->GetPaletteUSN();
		NewPaletteEntry = attachedPalette->GetPaletteEntries();
		NewRGBPalette = attachedPalette->GetRGBPalette();
	}
	// Get palette from primary surface if this is not primary
	else if (!IsPrimarySurface())
	{
		m_IDirectDrawSurfaceX* lpPrimarySurface = ddrawParent->GetPrimarySurface();
		if (lpPrimarySurface)
		{
			m_IDirectDrawPalette* lpPalette = lpPrimarySurface->GetAttachedPalette();
			if (lpPalette)
			{
				NewPaletteUSN = lpPalette->GetPaletteUSN();
				NewPaletteEntry = lpPalette->GetPaletteEntries();
				NewRGBPalette = lpPalette->GetRGBPalette();
			}
		}
	}

	const bool IsPrimaryPaletteUpdated = (primary.PaletteTexture && NewPaletteEntry && NewRGBPalette && primary.LastPaletteUSN != NewPaletteUSN);
	const bool IsEmulatedPaletteUpdated = (IsUsingEmulation() && NewRGBPalette && surface.emu->LastPaletteUSN != NewPaletteUSN);
	const bool IsPaletteDataUpdated = (NewPaletteEntry && NewRGBPalette && surface.LastPaletteUSN != NewPaletteUSN);

	ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection(), IsPrimaryPaletteUpdated || IsEmulatedPaletteUpdated || IsPaletteDataUpdated);

	// Add palette data to texture
	if (IsPrimaryPaletteUpdated)
	{
		// Get palette display context surface
		ComPtr<IDirect3DSurface9> paletteSurface;
		if (SUCCEEDED(primary.PaletteTexture->GetSurfaceLevel(0, paletteSurface.GetAddressOf())))
		{
			// Use LoadSurfaceFromMemory to copy to the surface
			RECT Rect = { 0, 0, MaxPaletteSize, 1 };
			if (FAILED(LoadSurfaceFromMemory(paletteSurface.Get(), Rect, NewRGBPalette, D3DFMT_X8R8G8B8, MaxPaletteSize * sizeof(D3DCOLOR))))
			{
				LOG_LIMIT(100, __FUNCTION__ << " Warning: could not full palette textur!");
			}
			primary.LastPaletteUSN = NewPaletteUSN;
		}
	}

	// Set color palette for emulation device context
	if (IsEmulatedPaletteUpdated)
	{
		SetDIBColorTable(surface.emu->DC, 0, MaxPaletteSize, NewRGBPalette);
		SetDIBColorTable(surface.emu->GameDC, 0, MaxPaletteSize, NewRGBPalette);
		surface.emu->LastPaletteUSN = NewPaletteUSN;
	}

	// Set new palette data
	if (IsPaletteDataUpdated)
	{
		surface.IsPaletteDirty = true;
		surface.LastPaletteUSN = NewPaletteUSN;
		surface.PaletteEntryArray = NewPaletteEntry;
		surface.RGBPaletteArray = NewRGBPalette;
	}
}

m_IDirectDrawSurfaceX* m_IDirectDrawSurfaceX::GetAttachedDepthStencil()
{
	for (const auto& it : AttachedSurfaceMap)
	{
		if (it.pSurface->IsDepthStencil())
		{
			if (surfaceDesc2.dwWidth != it.pSurface->surfaceDesc2.dwWidth ||
				surfaceDesc2.dwHeight != it.pSurface->surfaceDesc2.dwHeight ||
				((it.pSurface->surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) && !(it.pSurface->surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_3DDEVICE)))
			{
				if (surface.Surface)
				{
					LOG_LIMIT(100, __FUNCTION__ << " Warning: updating a depth stencil that has already created the Direct3D9 surface!");

					it.pSurface->ReleaseD9Surface(false, false, false);
				}
				it.pSurface->surfaceDesc2.dwWidth = surfaceDesc2.dwWidth;
				it.pSurface->surfaceDesc2.dwHeight = surfaceDesc2.dwHeight;
				it.pSurface->surfaceDesc2.ddsCaps.dwCaps |=
					(it.pSurface->surfaceDesc2.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ? DDSCAPS_3DDEVICE : (DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM);
			}

			return it.pSurface;
		}
	}
	return nullptr;
}

HRESULT m_IDirectDrawSurfaceX::GetMipMapLevelAddr(LPDIRECTDRAWSURFACE7 FAR* lplpDDAttachedSurface, MIPMAP& MipMapSurface, DWORD MipMapLevel, DWORD DirectXVersion)
{
	switch (DirectXVersion)
	{
	case 1:
		if (!MipMapSurface.Addr)
		{
			MipMapSurface.Addr = new m_IDirectDrawSurface(this, MipMapLevel);
		}
		*lplpDDAttachedSurface = (LPDIRECTDRAWSURFACE7)MipMapSurface.Addr;
		break;
	case 2:
		if (!MipMapSurface.Addr2)
		{
			MipMapSurface.Addr2 = new m_IDirectDrawSurface2(this, MipMapLevel);
		}
		*lplpDDAttachedSurface = (LPDIRECTDRAWSURFACE7)MipMapSurface.Addr2;
		break;
	case 3:
		if (!MipMapSurface.Addr3)
		{
			MipMapSurface.Addr3 = new m_IDirectDrawSurface3(this, MipMapLevel);
		}
		*lplpDDAttachedSurface = (LPDIRECTDRAWSURFACE7)MipMapSurface.Addr3;
		break;
	case 4:
		if (!MipMapSurface.Addr4)
		{
			MipMapSurface.Addr4 = new m_IDirectDrawSurface4(this, MipMapLevel);
		}
		*lplpDDAttachedSurface = (LPDIRECTDRAWSURFACE7)MipMapSurface.Addr4;
		break;
	case 7:
		if (!MipMapSurface.Addr7)
		{
			MipMapSurface.Addr7 = new m_IDirectDrawSurface7(this, MipMapLevel);
		}
		*lplpDDAttachedSurface = (LPDIRECTDRAWSURFACE7)MipMapSurface.Addr7;
		break;
	default:
		LOG_LIMIT(100, __FUNCTION__ << " Error: incorrect DirectX version: " << DirectXVersion);
		return DDERR_NOTFOUND;
	}

	return DD_OK;
}

HRESULT m_IDirectDrawSurfaceX::GetMipMapSubLevel(LPDIRECTDRAWSURFACE7 FAR* lplpDDAttachedSurface, DWORD MipMapLevel, DWORD DirectXVersion)
{
	// Check for device interface to ensure correct max MipMap level
	CheckInterface(__FUNCTION__, true, true, false);

	if (MaxMipMapLevel > MipMapLevel)
	{
		while (MipMaps.size() < MipMapLevel + 1)
		{
			MIPMAP MipMap;
			MipMaps.push_back(MipMap);
		}

		return GetMipMapLevelAddr(lplpDDAttachedSurface, MipMaps[MipMapLevel], MipMapLevel + 1, DirectXVersion);
	}
	return DDERR_NOTFOUND;
}

HRESULT m_IDirectDrawSurfaceX::CheckBackBufferForFlip(m_IDirectDrawSurfaceX* lpTargetSurface)
{
	// Check if target surface exists
	if (!lpTargetSurface || lpTargetSurface == this || !DoesFlipBackBufferExist(lpTargetSurface))
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: invalid surface!");
		return DDERR_INVALIDPARAMS;
	}

	// Make sure that surface description on target is updated
	lpTargetSurface->UpdateSurfaceDesc();

	// Check for device interface
	HRESULT c_hr = lpTargetSurface->CheckInterface(__FUNCTION__, true, true, true);
	if (FAILED(c_hr))
	{
		return c_hr;
	}

	// Check if surface format and size matches
	if (surface.Format != lpTargetSurface->surface.Format ||
		surfaceDesc2.dwWidth != lpTargetSurface->surfaceDesc2.dwWidth ||
		surfaceDesc2.dwHeight != lpTargetSurface->surfaceDesc2.dwHeight)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Error: backbuffer surface does not match: " <<
			surface.Format << " -> " << lpTargetSurface->surface.Format << " " <<
			surfaceDesc2.dwWidth << "x" << surfaceDesc2.dwHeight << " -> " <<
			lpTargetSurface->surfaceDesc2.dwWidth << "x" << lpTargetSurface->surfaceDesc2.dwHeight);
		return DDERR_INVALIDPARAMS;
	}

	return DD_OK;
}

bool m_IDirectDrawSurfaceX::GetColorKeyForPrimaryShader(float(&lowColorKey)[4], float(&highColorKey)[4])
{
	// Primary 2D surface background color
	if (IsPrimarySurface())
	{
		if (!primary.ShaderColorKey.IsSet)
		{
			GetColorKeyArray(primary.ShaderColorKey.lowColorKey, primary.ShaderColorKey.highColorKey, Config.DdrawFlipFillColor, Config.DdrawFlipFillColor, surfaceDesc2.ddpfPixelFormat);
			primary.ShaderColorKey.IsSet = true;
		}
		lowColorKey[0] = primary.ShaderColorKey.lowColorKey[0];
		lowColorKey[1] = primary.ShaderColorKey.lowColorKey[1];
		lowColorKey[2] = primary.ShaderColorKey.lowColorKey[2];
		lowColorKey[3] = primary.ShaderColorKey.lowColorKey[3];
		highColorKey[0] = primary.ShaderColorKey.highColorKey[0];
		highColorKey[1] = primary.ShaderColorKey.highColorKey[1];
		highColorKey[2] = primary.ShaderColorKey.highColorKey[2];
		highColorKey[3] = primary.ShaderColorKey.highColorKey[3];
		return true;
	}
	return false;
}

bool m_IDirectDrawSurfaceX::GetColorKeyForShader(float(&lowColorKey)[4], float(&highColorKey)[4])
{
	// Surface low and high color space
	if (!ShaderColorKey.IsSet)
	{
		if (surfaceDesc2.dwFlags & DDSD_CKSRCBLT)
		{
			GetColorKeyArray(ShaderColorKey.lowColorKey, ShaderColorKey.highColorKey,
				surfaceDesc2.ddckCKSrcBlt.dwColorSpaceLowValue, surfaceDesc2.ddckCKSrcBlt.dwColorSpaceHighValue, surfaceDesc2.ddpfPixelFormat);
			ShaderColorKey.IsSet = true;
		}
		else
		{
			return false;
		}
	}
	lowColorKey[0] = ShaderColorKey.lowColorKey[0];
	lowColorKey[1] = ShaderColorKey.lowColorKey[1];
	lowColorKey[2] = ShaderColorKey.lowColorKey[2];
	lowColorKey[3] = ShaderColorKey.lowColorKey[3];
	highColorKey[0] = ShaderColorKey.highColorKey[0];
	highColorKey[1] = ShaderColorKey.highColorKey[1];
	highColorKey[2] = ShaderColorKey.highColorKey[2];
	highColorKey[3] = ShaderColorKey.highColorKey[3];
	return true;
}

void m_IDirectDrawSurfaceX::FixTextureFlags(LPDDSURFACEDESC2 lpDDSurfaceDesc2)
{
	if (lpDDSurfaceDesc2)
	{
		if (lpDDSurfaceDesc2->dwFlags & DDSD_PITCH)
		{
			lpDDSurfaceDesc2->dwFlags |= DDSD_LINEARSIZE;
		}
		lpDDSurfaceDesc2->dwFlags &= ~(DDSD_PITCH | DDSD_LPSURFACE);
	}
}

HRESULT m_IDirectDrawSurfaceX::LockD3d9Surface(D3DLOCKED_RECT* pLockedRect, RECT* pRect, DWORD Flags, DWORD MipMapLevel)
{
	Flags |= Config.DdrawNoDrawBufferSysLock ? D3DLOCK_NOSYSLOCK : 0;
	if (surface.UsingSurfaceMemory)
	{
		pLockedRect->Pitch = (surfaceDesc2.dwFlags & DDSD_PITCH) && surfaceDesc2.lPitch ? surfaceDesc2.lPitch : surfaceDesc2.dwWidth * surface.BitCount / 8;
		pLockedRect->pBits = (pRect) ? (void*)((DWORD)surfaceDesc2.lpSurface + ((pRect->top * pLockedRect->Pitch) + (pRect->left * (surface.BitCount / 8)))) : surfaceDesc2.lpSurface;
		return DD_OK;
	}
	// Lock shadow surface
	else if (IsUsingShadowSurface())
	{
		HRESULT hr = surface.Shadow->LockRect(pLockedRect, pRect, Flags);
		if (FAILED(hr) && (Flags & D3DLOCK_NOSYSLOCK))
		{
			hr = surface.Shadow->LockRect(pLockedRect, pRect, Flags & ~D3DLOCK_NOSYSLOCK);
		}
		return hr;
	}
	// Lock 3D surface
	else if (surface.Surface)
	{
		HRESULT hr = surface.Surface->LockRect(pLockedRect, pRect, Flags);
		if (FAILED(hr) && (Flags & D3DLOCK_NOSYSLOCK))
		{
			hr = surface.Surface->LockRect(pLockedRect, pRect, Flags & ~D3DLOCK_NOSYSLOCK);
		}
		return hr;
	}
	// Lock surface texture
	else if (surface.Texture)
	{
		HRESULT hr = surface.Texture->LockRect(GetD9MipMapLevel(MipMapLevel), pLockedRect, pRect, Flags);
		if (FAILED(hr) && (Flags & D3DLOCK_NOSYSLOCK))
		{
			hr = surface.Texture->LockRect(GetD9MipMapLevel(MipMapLevel), pLockedRect, pRect, Flags & ~D3DLOCK_NOSYSLOCK);
		}
		return hr;
	}

	return DDERR_GENERIC;
}

HRESULT m_IDirectDrawSurfaceX::UnLockD3d9Surface(DWORD MipMapLevel)
{
	if (surface.UsingSurfaceMemory)
	{
		return DD_OK;
	}
	// Unlock shadow surface
	else if (IsUsingShadowSurface())
	{
		return surface.Shadow->UnlockRect();
	}
	// Unlock 3D surface
	else if (surface.Surface)
	{
		return surface.Surface->UnlockRect();
	}
	// Unlock surface texture
	else if (surface.Texture)
	{
		return surface.Texture->UnlockRect(GetD9MipMapLevel(MipMapLevel));
	}

	return DDERR_GENERIC;
}

HRESULT m_IDirectDrawSurfaceX::PresentOverlay(LPRECT lpSrcRect)
{
	HRESULT hr = DD_OK;
	if (SurfaceOverlay.OverlayEnabled)
	{
		RECT SrcRect = {};
		if (!lpSrcRect || SurfaceOverlay.isSrcRectNull || GetOverlappingRect(*lpSrcRect, SurfaceOverlay.SrcRect, SrcRect))
		{
			LPRECT lpNewSrcRect = SurfaceOverlay.isSrcRectNull ? nullptr : &SurfaceOverlay.SrcRect;
			LPRECT lpNewDestRect = SurfaceOverlay.isDestRectNull ? nullptr : &SurfaceOverlay.DestRect;

			DWORD DDBltFxFlags = SurfaceOverlay.DDBltFxFlags;
			DDBLTFX DDBltFx = SurfaceOverlay.DDBltFx;

			// Handle color keying
			if (!(DDBltFxFlags & (DDBLT_KEYDESTOVERRIDE | DDBLT_KEYSRCOVERRIDE)))
			{
				if ((SurfaceOverlay.DDOverlayFxFlags & DDOVER_KEYDEST) && (SurfaceOverlay.lpDDDestSurfaceX->surfaceDesc2.dwFlags & DDSD_CKDESTOVERLAY))
				{
					DDBltFxFlags |= (DDBLT_DDFX | DDBLT_KEYDESTOVERRIDE);
					DDBltFx.ddckDestColorkey = SurfaceOverlay.lpDDDestSurfaceX->surfaceDesc2.ddckCKDestOverlay;
				}
				else if ((SurfaceOverlay.DDOverlayFxFlags & DDOVER_KEYSRC) && (surfaceDesc2.dwFlags & DDSD_CKSRCOVERLAY))
				{
					DDBltFxFlags |= (DDBLT_DDFX | DDBLT_KEYSRCOVERRIDE);
					DDBltFx.ddckSrcColorkey = surfaceDesc2.ddckCKSrcOverlay;
				}
			}

			const bool ShouldPresent = SurfaceOverlay.lpDDDestSurfaceX != this;

			hr = SurfaceOverlay.lpDDDestSurfaceX->Blt(lpNewDestRect, (LPDIRECTDRAWSURFACE7)GetWrapperInterfaceX(0), lpNewSrcRect, DDBltFxFlags, &DDBltFx, 0, true, ShouldPresent);
		}
	}
	return hr;
}

// ******************************
// External static functions
// ******************************

void m_IDirectDrawSurfaceX::StartSharedEmulatedMemory()
{
	ShareEmulatedMemory = true;
}

void m_IDirectDrawSurfaceX::DeleteEmulatedMemory(EMUSURFACE **ppEmuSurface)
{
	if (!ppEmuSurface || !*ppEmuSurface)
	{
		return;
	}

	LOG_LIMIT(100, __FUNCTION__ << " Deleting emulated surface (" << *ppEmuSurface << ")");

	ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection());

	// Release device context memory
	if ((*ppEmuSurface)->DC)
	{
		SelectObject((*ppEmuSurface)->DC, (*ppEmuSurface)->OldDCObject);
		DeleteDC((*ppEmuSurface)->DC);
	}
	if ((*ppEmuSurface)->GameDC)
	{
		if ((*ppEmuSurface)->OldGameDCObject)
		{
			SelectObject((*ppEmuSurface)->GameDC, (*ppEmuSurface)->OldGameDCObject);
		}
		DeleteDC((*ppEmuSurface)->GameDC);
	}
	if ((*ppEmuSurface)->bitmap)
	{
		DeleteObject((*ppEmuSurface)->bitmap);
		(*ppEmuSurface)->pBits = nullptr;
	}
	if ((*ppEmuSurface)->pBits)
	{
		HeapFree(GetProcessHeap(), NULL, (*ppEmuSurface)->pBits);
		(*ppEmuSurface)->pBits = nullptr;
	}
	delete (*ppEmuSurface);
	*ppEmuSurface = nullptr;
}

void m_IDirectDrawSurfaceX::CleanupSharedEmulatedMemory()
{
	// Disable shared memory
	ShareEmulatedMemory = false;
	
	LOG_LIMIT(100, __FUNCTION__ << " Deleting " << memorySurfaces.size() << " emulated surface" << ((memorySurfaces.size() != 1) ? "s" : "") << "!");

	ScopedCriticalSection ThreadLockPE(DdrawWrapper::GetPECriticalSection());

	// Clean up unused emulated surfaces
	for (EMUSURFACE* pEmuSurface: memorySurfaces)
	{
		DeleteEmulatedMemory(&pEmuSurface);
	}
	memorySurfaces.clear();
}

void m_IDirectDrawSurfaceX::SizeDummySurface(size_t size)
{
	dummySurface.resize(size);
}

void m_IDirectDrawSurfaceX::CleanupDummySurface()
{
	dummySurface.clear();
}
