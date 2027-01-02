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

#include <objbase.h>
#include "ddraw.h"
#include "Utils\Utils.h"

namespace {
	bool GetD3DPath = true;
	char D3DImPath[MAX_PATH] = { '\0' };
	char D3DIm700Path[MAX_PATH] = { '\0' };
	HMODULE hD3DIm = nullptr;
	HMODULE hD3DIm700 = nullptr;
}

using namespace DdrawWrapper;

// ******************************
// IUnknown functions
// ******************************

HRESULT m_IDirect3DX::QueryInterface(REFIID riid, LPVOID FAR * ppvObj, DWORD DirectXVersion)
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
		return D3D_OK;
	}
	if (riid == IID_GetInterfaceX)
	{
		*ppvObj = this;
		return D3D_OK;
	}

	if (riid == IID_IDirectDraw || riid == IID_IDirectDraw2 || riid == IID_IDirectDraw3 || riid == IID_IDirectDraw4 || riid == IID_IDirectDraw7)
	{
		DWORD DxVersion = GetGUIDVersion(riid);

		if (ddrawParent)
		{
			*ppvObj = ddrawParent->GetWrapperInterfaceX(DxVersion);

			ddrawParent->AddRef(DxVersion);

			return D3D_OK;
		}
	}

	DWORD DxVersion = (Config.Dd7to9 && CheckWrapperType(riid)) ? GetGUIDVersion(riid) : DirectXVersion;

	if (riid == GetWrapperType(DxVersion) || riid == IID_IUnknown)
	{
		if (Config.Dd7to9 && riid != IID_IUnknown && ddrawParent && ((ddrawParent->IsCreatedEx() && riid != IID_IDirect3D7) || (!ddrawParent->IsCreatedEx() && riid == IID_IDirect3D7)))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Query Not Implemented for " << riid << " from " << GetWrapperType(DirectXVersion));

			return E_NOINTERFACE;
		}

		*ppvObj = GetWrapperInterfaceX(DxVersion);

		AddRef(DxVersion);

		return D3D_OK;
	}

	if (GetWrapperType(DirectXVersion) == IID_IUnknown)
	{
		LOG_LIMIT(100, __FUNCTION__ << " Warning: DirectXVersion is unsupported version: " << DirectXVersion);
	}

	return ProxyQueryInterface(ProxyInterface, riid, ppvObj, GetWrapperType(DirectXVersion));
}

ULONG m_IDirect3DX::AddRef(DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Direct3D shares reference count with DirectDraw
		if (ddrawParent && !IsCreatedByDDFactory())
		{
			return ddrawParent->AddRef(DDrawVersion);
		}

		ScopedAtomicFlagSet ScopeGuard(RefCountLock);

		if (ddrawParent && IsCreatedByDDFactory())
		{
			return ++RefCount1 + ddrawParent->GetRef();
		}

		switch (DirectXVersion)
		{
		case 1:
			return ++RefCount1;
		case 2:
			return ++RefCount2;
		case 3:
			return ++RefCount3;
		case 7:
			return ++RefCount7;
		default:
			LOG_LIMIT(100, __FUNCTION__ << " Error: wrapper interface version not found: " << DirectXVersion);
			return 0;
		}
	}

	return ProxyInterface->AddRef();
}

ULONG m_IDirect3DX::Release(DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Direct3D shares reference count with DirectDraw
		if (ddrawParent && !IsCreatedByDDFactory())
		{
			return ddrawParent->Release(DDrawVersion);
		}

		if (RefCount1 + RefCount2 + RefCount3 + RefCount7 == 0)
		{
			return 0;
		}

		ULONG ref, TotalRefCount;
		{
			ScopedAtomicFlagSet ScopeGuard(RefCountLock);

			if (ddrawParent && IsCreatedByDDFactory())
			{
				return (RefCount1 ? --RefCount1 : 0) + ddrawParent->GetRef();
			}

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
				AtomicRead(RefCount7);
		}

		if (TotalRefCount == 0)
		{
			delete this;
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
void m_IDirect3DX::DeleteMe()
{
	RefCount1 = 1;
	RefCount2 = 0;
	RefCount3 = 0;
	RefCount7 = 0;
	Release(1);
}

// ******************************
// IDirect3D v1 functions
// ******************************

HRESULT m_IDirect3DX::Initialize(REFCLSID rclsid)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// The method returns DDERR_ALREADYINITIALIZED because the IDirect3D object is initialized when it is created.
		return DDERR_ALREADYINITIALIZED;
	}

	return GetProxyInterfaceV1()->Initialize(rclsid);
}

HRESULT m_IDirect3DX::EnumDevices(LPD3DENUMDEVICESCALLBACK lpEnumDevicesCallback, LPVOID lpUserArg, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		return EnumDevices7(nullptr, lpEnumDevicesCallback, lpUserArg, false, DirectXVersion);
	}

	switch (ProxyDirectXVersion)
	{
	case 1:
		return GetProxyInterfaceV1()->EnumDevices(lpEnumDevicesCallback, lpUserArg);
	case 2:
		return GetProxyInterfaceV2()->EnumDevices(lpEnumDevicesCallback, lpUserArg);
	case 3:
		return GetProxyInterfaceV3()->EnumDevices(lpEnumDevicesCallback, lpUserArg);
	case 7:
	default:
		return DDERR_GENERIC;
	}
}

HRESULT m_IDirect3DX::CreateLight(LPDIRECT3DLIGHT* lplpDirect3DLight, LPUNKNOWN pUnkOuter)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpDirect3DLight)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpDirect3DLight = nullptr;

		if (pUnkOuter)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Warning: 'pUnkOuter' is not null: " << pUnkOuter);
		}

		// Check for device
		if (!ddrawParent)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		m_IDirect3DLight* Interface = m_IDirect3DLight::CreateDirect3DLight(nullptr, this);

		*lplpDirect3DLight = (LPDIRECT3DLIGHT)Interface;

		return D3D_OK;
	}

	HRESULT hr = DDERR_GENERIC;

	switch (ProxyDirectXVersion)
	{
	case 1:
		hr = GetProxyInterfaceV1()->CreateLight(lplpDirect3DLight, pUnkOuter);
		break;
	case 2:
		hr = GetProxyInterfaceV2()->CreateLight(lplpDirect3DLight, pUnkOuter);
		break;
	case 3:
		hr = GetProxyInterfaceV3()->CreateLight(lplpDirect3DLight, pUnkOuter);
		break;
	case 7:
	default:
		if (lplpDirect3DLight)
		{
			*lplpDirect3DLight = nullptr;
		}
		return DDERR_GENERIC;
	}

	if (SUCCEEDED(hr) && lplpDirect3DLight)
	{
		*lplpDirect3DLight = m_IDirect3DLight::CreateDirect3DLight(*lplpDirect3DLight, nullptr);
	}

	return hr;
}

HRESULT m_IDirect3DX::CreateMaterial(LPDIRECT3DMATERIAL3* lplpDirect3DMaterial, LPUNKNOWN pUnkOuter, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpDirect3DMaterial)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpDirect3DMaterial = nullptr;

		if (pUnkOuter)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Warning: 'pUnkOuter' is not null: " << pUnkOuter);
		}

		// Check for device
		if (!ddrawParent)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		m_IDirect3DMaterialX* Interface = new m_IDirect3DMaterialX(this, DirectXVersion);

		*lplpDirect3DMaterial = (LPDIRECT3DMATERIAL3)Interface->GetWrapperInterfaceX(DirectXVersion);

		return D3D_OK;
	}

	HRESULT hr = DDERR_GENERIC;

	switch (ProxyDirectXVersion)
	{
	case 1:
		hr = GetProxyInterfaceV1()->CreateMaterial((LPDIRECT3DMATERIAL*)lplpDirect3DMaterial, pUnkOuter);
		break;
	case 2:
		hr = GetProxyInterfaceV2()->CreateMaterial((LPDIRECT3DMATERIAL2*)lplpDirect3DMaterial, pUnkOuter);
		break;
	case 3:
		hr = GetProxyInterfaceV3()->CreateMaterial(lplpDirect3DMaterial, pUnkOuter);
		break;
	case 7:
	default:
		if (lplpDirect3DMaterial)
		{
			*lplpDirect3DMaterial = nullptr;
		}
		return DDERR_GENERIC;
	}

	if (SUCCEEDED(hr) && lplpDirect3DMaterial)
	{
		m_IDirect3DMaterialX* Interface = new m_IDirect3DMaterialX((IDirect3DMaterial3*)*lplpDirect3DMaterial, DirectXVersion);

		*lplpDirect3DMaterial = (LPDIRECT3DMATERIAL3)Interface->GetWrapperInterfaceX(DirectXVersion);
	}

	return hr;
}

HRESULT m_IDirect3DX::CreateViewport(LPDIRECT3DVIEWPORT3* lplpD3DViewport, LPUNKNOWN pUnkOuter, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpD3DViewport)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpD3DViewport = nullptr;

		if (pUnkOuter)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Warning: 'pUnkOuter' is not null: " << pUnkOuter);
		}

		// Check for device
		if (!ddrawParent)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		m_IDirect3DViewportX* Interface = new m_IDirect3DViewportX(this, DirectXVersion);

		*lplpD3DViewport = (LPDIRECT3DVIEWPORT3)Interface->GetWrapperInterfaceX(DirectXVersion);

		return D3D_OK;
	}

	HRESULT hr = DDERR_GENERIC;

	switch (ProxyDirectXVersion)
	{
	case 1:
		hr = GetProxyInterfaceV1()->CreateViewport((LPDIRECT3DVIEWPORT*)lplpD3DViewport, pUnkOuter);
		break;
	case 2:
		hr = GetProxyInterfaceV2()->CreateViewport((LPDIRECT3DVIEWPORT2*)lplpD3DViewport, pUnkOuter);
		break;
	case 3:
		hr = GetProxyInterfaceV3()->CreateViewport(lplpD3DViewport, pUnkOuter);
		break;
	case 7:
	default:
		if (lplpD3DViewport)
		{
			*lplpD3DViewport = nullptr;
		}
		return DDERR_GENERIC;
	}

	if (SUCCEEDED(hr) && lplpD3DViewport)
	{
		m_IDirect3DViewportX* Interface = new m_IDirect3DViewportX((IDirect3DViewport3*)*lplpD3DViewport, DirectXVersion);

		*lplpD3DViewport = (LPDIRECT3DVIEWPORT3)Interface->GetWrapperInterfaceX(DirectXVersion);
	}

	return hr;
}

HRESULT m_IDirect3DX::FindDevice(LPD3DFINDDEVICESEARCH lpD3DFDS, LPD3DFINDDEVICERESULT lpD3DFDR, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpD3DFDS || !lpD3DFDR)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid parameters!");
			return DDERR_INVALIDPARAMS;
		}

		DWORD Size = (lpD3DFDR->dwSize - sizeof(DWORD) - sizeof(GUID)) / 2;
		if (Size != D3DDEVICEDESC1_SIZE && Size != D3DDEVICEDESC5_SIZE && Size != D3DDEVICEDESC6_SIZE)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Incorrect result dwSize: " << Size << " v" << DirectXVersion);
			return DDERR_INVALIDPARAMS;
		}

		if (lpD3DFDS->dwSize != sizeof(D3DFINDDEVICESEARCH))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: Incorrect search dwSize: " << lpD3DFDS->dwSize << " v" << DirectXVersion);
			return DDERR_INVALIDPARAMS;
		}

		if (lpD3DFDS->dwFlags == 0)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: blank dwFlags!");
			return DDERR_INVALIDPARAMS;
		}

		struct EnumFindDevice
		{
			bool Found = false;
			LPD3DFINDDEVICESEARCH lpD3DFDS = nullptr;
			GUID Guid = {};
			D3DDEVICEDESC ddHwDesc = {};
			D3DDEVICEDESC ddSwDesc = {};

			static HRESULT CALLBACK ConvertCallback(GUID FAR* lpGuid, LPSTR lpDeviceDescription, LPSTR lpDeviceName, LPD3DDEVICEDESC lpddHwDesc, LPD3DDEVICEDESC lpddSwDesc, LPVOID lpContext)
			{
				UNREFERENCED_PARAMETER(lpDeviceDescription);
				UNREFERENCED_PARAMETER(lpDeviceName);

				EnumFindDevice* self = (EnumFindDevice*)lpContext;

				// Note: the D3DFDS_HARDWARE flag indicates that the bHardware value is to be used.  Default to hardware unless the game specifies otherwise.
				LPD3DDEVICEDESC lpdd = (self->lpD3DFDS->dwFlags & D3DFDS_HARDWARE) && !self->lpD3DFDS->bHardware ? lpddSwDesc : lpddHwDesc;

				if ((self->lpD3DFDS->dwFlags & D3DFDS_COLORMODEL) &&
					(lpdd->dcmColorModel != self->lpD3DFDS->dcmColorModel))
				{
					return DDENUMRET_OK;	// Doesn't match continue
				}

				const bool CheckGuid = (self->lpD3DFDS->dwFlags & D3DFDS_GUID) && lpGuid;
				const bool GuidRGBMatch = CheckGuid && (IsEqualGUID(*lpGuid, IID_IDirect3DRGBDevice) &&
					(IsEqualGUID(self->lpD3DFDS->guid, IID_IDirect3DMMXDevice) || IsEqualGUID(self->lpD3DFDS->guid, IID_IDirect3DRefDevice)));
				const bool GuidREFMatch = CheckGuid && (IsEqualGUID(*lpGuid, IID_IDirect3DHALDevice) &&
					(IsEqualGUID(self->lpD3DFDS->guid, IID_IDirect3DNullDevice) || IsEqualGUID(self->lpD3DFDS->guid, GUID_NULL)));

				if (CheckGuid && !GuidRGBMatch && !GuidREFMatch &&
					!IsEqualGUID(self->lpD3DFDS->guid, *lpGuid))
				{
					return DDENUMRET_OK;	// Doesn't match continue
				}

				std::vector<LPD3DPRIMCAPS> PrimCaps;

				if (self->lpD3DFDS->dwFlags & D3DFDS_TRIANGLES)
				{
					PrimCaps.push_back(&lpdd->dpcTriCaps);
				}

				if (self->lpD3DFDS->dwFlags & D3DFDS_LINES)
				{
					PrimCaps.push_back(&lpdd->dpcLineCaps);
				}

				for (const auto& lpPrimCaps : PrimCaps)
				{
					if ((self->lpD3DFDS->dwFlags & D3DFDS_MISCCAPS) &&
						((lpPrimCaps->dwMiscCaps & self->lpD3DFDS->dpcPrimCaps.dwMiscCaps) != self->lpD3DFDS->dpcPrimCaps.dwMiscCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_RASTERCAPS) &&
						((lpPrimCaps->dwRasterCaps & self->lpD3DFDS->dpcPrimCaps.dwRasterCaps) != self->lpD3DFDS->dpcPrimCaps.dwRasterCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_ZCMPCAPS) &&
						((lpPrimCaps->dwZCmpCaps & self->lpD3DFDS->dpcPrimCaps.dwZCmpCaps) != self->lpD3DFDS->dpcPrimCaps.dwZCmpCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_ALPHACMPCAPS) &&
						((lpPrimCaps->dwAlphaCmpCaps & self->lpD3DFDS->dpcPrimCaps.dwAlphaCmpCaps) != self->lpD3DFDS->dpcPrimCaps.dwAlphaCmpCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_SRCBLENDCAPS) &&
						((lpPrimCaps->dwSrcBlendCaps & self->lpD3DFDS->dpcPrimCaps.dwSrcBlendCaps) != self->lpD3DFDS->dpcPrimCaps.dwSrcBlendCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_DSTBLENDCAPS) &&
						((lpPrimCaps->dwDestBlendCaps & self->lpD3DFDS->dpcPrimCaps.dwDestBlendCaps) != self->lpD3DFDS->dpcPrimCaps.dwDestBlendCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_SHADECAPS) &&
						((lpPrimCaps->dwShadeCaps & self->lpD3DFDS->dpcPrimCaps.dwShadeCaps) != self->lpD3DFDS->dpcPrimCaps.dwShadeCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_TEXTURECAPS) &&
						((lpPrimCaps->dwTextureCaps & self->lpD3DFDS->dpcPrimCaps.dwTextureCaps) != self->lpD3DFDS->dpcPrimCaps.dwTextureCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_TEXTUREFILTERCAPS) &&
						((lpPrimCaps->dwTextureFilterCaps & self->lpD3DFDS->dpcPrimCaps.dwTextureFilterCaps) != self->lpD3DFDS->dpcPrimCaps.dwTextureFilterCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_TEXTUREBLENDCAPS) &&
						((lpPrimCaps->dwTextureBlendCaps & self->lpD3DFDS->dpcPrimCaps.dwTextureBlendCaps) != self->lpD3DFDS->dpcPrimCaps.dwTextureBlendCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}

					if ((self->lpD3DFDS->dwFlags & D3DFDS_TEXTUREADDRESSCAPS) &&
						((lpPrimCaps->dwTextureAddressCaps & self->lpD3DFDS->dpcPrimCaps.dwTextureAddressCaps) != self->lpD3DFDS->dpcPrimCaps.dwTextureAddressCaps))
					{
						return DDENUMRET_OK;	// Doesn't match continue
					}
				}

				// All requested flags matched
				self->Found = true;
				self->Guid = *lpGuid;
				self->ddHwDesc = *lpddHwDesc;
				self->ddSwDesc = *lpddSwDesc;

				return DDENUMRET_CANCEL;
			}
		} CallbackContext;
		CallbackContext.lpD3DFDS = lpD3DFDS;

		HRESULT hr = EnumDevices7(nullptr, EnumFindDevice::ConvertCallback, &CallbackContext, true, DirectXVersion);

		if (FAILED(hr))
		{
			return hr;
		}

		if (!CallbackContext.Found)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: could not find device: "
				<< lpD3DFDS->guid
				<< " Flags: " << Logging::hex(lpD3DFDS->dwFlags)
				<< " Hardware: " << lpD3DFDS->bHardware
				<< " ColorModel: " << lpD3DFDS->dcmColorModel
				<< " Caps: " << Logging::hex(lpD3DFDS->dwCaps)
				<< " PrimCaps: " << lpD3DFDS->dpcPrimCaps);

			return DDERR_NOTFOUND;
		}

		lpD3DFDR->guid = CallbackContext.Guid;

		LPD3DDEVICEDESC lpddHwDesc = &lpD3DFDR->ddHwDesc;
		memcpy(lpddHwDesc, &CallbackContext.ddHwDesc, Size);
		lpddHwDesc->dwSize = Size;

		LPD3DDEVICEDESC lpddSwDesc = (LPD3DDEVICEDESC)(((BYTE*)lpddHwDesc) + Size);
		memcpy(lpddSwDesc, &CallbackContext.ddSwDesc, Size);
		lpddSwDesc->dwSize = Size;

		return hr;
	}

	switch (ProxyDirectXVersion)
	{
	case 1:
		return GetProxyInterfaceV1()->FindDevice(lpD3DFDS, lpD3DFDR);
	case 2:
		return GetProxyInterfaceV2()->FindDevice(lpD3DFDS, lpD3DFDR);
	case 3:
		return GetProxyInterfaceV3()->FindDevice(lpD3DFDS, lpD3DFDR);
	case 7:
	default:
		return DDERR_GENERIC;
	}
}

// ******************************
// IDirect3D v2 functions
// ******************************

HRESULT m_IDirect3DX::CreateDevice(REFCLSID rclsid, LPDIRECTDRAWSURFACE7 lpDDS, LPDIRECT3DDEVICE7* lplpD3DDevice, LPUNKNOWN pUnkOuter, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lplpD3DDevice || !lpDDS)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpD3DDevice = nullptr;

		if (pUnkOuter)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Warning: 'pUnkOuter' is not null: " << pUnkOuter);
		}

		// Check for device
		if (!ddrawParent)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		// Get surfaceX
		m_IDirectDrawSurfaceX* DdrawSurface3D = nullptr;
		lpDDS->QueryInterface(IID_GetInterfaceX, (LPVOID*)&DdrawSurface3D);

		// Check for Direct3D surface
		if (!DdrawSurface3D || !DdrawSurface3D->IsSurface3D())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: surface is not a Direct3D surface!");
			return DDERR_INVALIDPARAMS;
		}

		// Check for existing device
		if (!D3DDeviceList.empty())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: Direct3DDevice is already setup. Multiple Direct3DDevice's not fully implemented!");
		}

		if (!IsValid3DDeviceGUID(rclsid))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: Device class ID not supported: " << rclsid);
		}

		m_IDirect3DDeviceX* Interface = new m_IDirect3DDeviceX(ddrawParent, this, lpDDS, rclsid, nullptr, DirectXVersion);

		if (ddrawParent && ddrawParent->IsCreatedEx())
		{
			for (auto& entry : D3DDeviceList)
			{
				if (entry.Interface == Interface)
				{
					entry.RefCount = 7;
					entry.DxVersion = DirectXVersion;

					for (UINT x = 0; x < entry.RefCount; x++)
					{
						AddRef(DirectXVersion);
					}

					break;
				}
			}
		}

		*lplpD3DDevice = (LPDIRECT3DDEVICE7)Interface->GetWrapperInterfaceX(DirectXVersion);

		return D3D_OK;
	}

	REFCLSID riid =
		(rclsid == IID_IDirect3DRampDevice) ? IID_IDirect3DRGBDevice :
		(rclsid == IID_IDirect3DTnLHalDevice && ProxyDirectXVersion != 7) ? IID_IDirect3DHALDevice :
		(rclsid == IID_IDirect3DTnLHalDevice || rclsid == IID_IDirect3DHALDevice || rclsid == IID_IDirect3DRGBDevice || rclsid == IID_IDirect3DRampDevice) ? rclsid : IID_IDirect3DRGBDevice;

	HRESULT hr = DDERR_GENERIC;

	if (lpDDS)
	{
		lpDDS->QueryInterface(IID_GetRealInterface, (LPVOID*)&lpDDS);
	}

	switch (ProxyDirectXVersion)
	{
	case 1:
	default:
		if (lplpD3DDevice)
		{
			*lplpD3DDevice = nullptr;
		}
		return DDERR_GENERIC;
	case 2:
		hr = GetProxyInterfaceV2()->CreateDevice(riid, (LPDIRECTDRAWSURFACE)lpDDS, (LPDIRECT3DDEVICE2*)lplpD3DDevice);
		break;
	case 3:
		hr = GetProxyInterfaceV3()->CreateDevice(riid, (LPDIRECTDRAWSURFACE4)lpDDS, (LPDIRECT3DDEVICE3*)lplpD3DDevice, pUnkOuter);
		break;
	case 7:
		hr = GetProxyInterfaceV7()->CreateDevice(riid, lpDDS, lplpD3DDevice);
		break;
	}

	if (SUCCEEDED(hr) && lplpD3DDevice)
	{
		m_IDirect3DDeviceX* Interface = new m_IDirect3DDeviceX((m_IDirect3DDevice7*)*lplpD3DDevice, DirectXVersion);

		*lplpD3DDevice = (LPDIRECT3DDEVICE7)Interface->GetWrapperInterfaceX(DirectXVersion);
	}

	return hr;
}

// ******************************
// IDirect3D v3 functions
// ******************************

HRESULT m_IDirect3DX::CreateVertexBuffer(LPD3DVERTEXBUFFERDESC lpVBDesc, LPDIRECT3DVERTEXBUFFER7* lplpD3DVertexBuffer, DWORD dwFlags, LPUNKNOWN pUnkOuter, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	DWORD DxVersion = DirectXVersion == 7 ? DirectXVersion : 1;

	if (Config.Dd7to9)
	{
		if (!lplpD3DVertexBuffer || !lpVBDesc)
		{
			return DDERR_INVALIDPARAMS;
		}
		*lplpD3DVertexBuffer = nullptr;

		if (pUnkOuter)
		{
			LOG_LIMIT(3, __FUNCTION__ << " Warning: 'pUnkOuter' is not null: " << pUnkOuter);
		}

		if (!lpVBDesc->dwNumVertices)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid number of vertices: " << *lpVBDesc);
			return DDERR_INVALIDPARAMS;
		}

		// Check FVF format
		if (!IsValidFVF(lpVBDesc->dwFVF))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: invalid or unsupported vertex buffer FVF: " << Logging::hex(lpVBDesc->dwFVF));
			return D3DERR_INVALIDVERTEXFORMAT;
		}

		// Check for device
		if (!ddrawParent)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		m_IDirect3DVertexBufferX* Interface = new m_IDirect3DVertexBufferX(ddrawParent, this, lpVBDesc, DxVersion);

		if (DirectXVersion > 3)
		{
			for (auto& entry : VertexBufferList)
			{
				if (entry.Interface == Interface)
				{
					entry.DxVersion = DirectXVersion;

					if (entry.RefCount == 0)
					{
						entry.RefCount = 1;

						AddRef(entry.DxVersion);
					}

					break;
				}
			}
		}

		*lplpD3DVertexBuffer = (LPDIRECT3DVERTEXBUFFER7)Interface->GetWrapperInterfaceX(DxVersion);

		return D3D_OK;
	}

	HRESULT hr = DDERR_GENERIC;

	switch (ProxyDirectXVersion)
	{
	case 1:
	case 2:
	default:
		if (lplpD3DVertexBuffer)
		{
			*lplpD3DVertexBuffer = nullptr;
		}
		return DDERR_GENERIC;
	case 3:
		hr = GetProxyInterfaceV3()->CreateVertexBuffer(lpVBDesc, (LPDIRECT3DVERTEXBUFFER*)lplpD3DVertexBuffer, dwFlags, pUnkOuter);
		break;
	case 7:
		hr = GetProxyInterfaceV7()->CreateVertexBuffer(lpVBDesc, lplpD3DVertexBuffer, dwFlags);
		break;
	}

	if (SUCCEEDED(hr) && lplpD3DVertexBuffer)
	{
		m_IDirect3DVertexBufferX* Interface = new m_IDirect3DVertexBufferX((m_IDirect3DVertexBuffer7*)*lplpD3DVertexBuffer, DxVersion);

		*lplpD3DVertexBuffer = (LPDIRECT3DVERTEXBUFFER7)Interface->GetWrapperInterfaceX(DxVersion);
	}

	return hr;
}

HRESULT m_IDirect3DX::EnumZBufferFormats(REFCLSID riidDevice, LPD3DENUMPIXELFORMATSCALLBACK lpEnumCallback, LPVOID lpContext)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpEnumCallback)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Check for device
		if (!ddrawParent)
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: no ddraw parent!");
			return DDERR_INVALIDOBJECT;
		}

		// Update Cap9 cache
		GetCap9Cache();

		// Check cache
		if (D9Cache.empty())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not get Cap9 cache!");
			return DDERR_INVALIDOBJECT;
		}

		if (!IsValid3DDeviceGUID(riidDevice))
		{
			LOG_LIMIT(100, __FUNCTION__ << " Warning: Device class ID not supported: " << riidDevice);
		}

		// Send supported formats to callback function
		for (const auto& Format : D9Cache.zFormat)
		{
			DDPIXELFORMAT PixelFormat = {};
			PixelFormat.dwSize = sizeof(DDPIXELFORMAT);

			SetPixelDisplayFormat(Format, PixelFormat);

			if (PixelFormat.dwFlags && lpEnumCallback(&PixelFormat, lpContext) == DDENUMRET_CANCEL)
			{
				return D3D_OK;
			}
		}

		return D3D_OK;
	}

	switch (ProxyDirectXVersion)
	{
	case 1:
	case 2:
	default:
		return DDERR_GENERIC;
	case 3:
		return GetProxyInterfaceV3()->EnumZBufferFormats(riidDevice, lpEnumCallback, lpContext);
	case 7:
		return GetProxyInterfaceV7()->EnumZBufferFormats(riidDevice, lpEnumCallback, lpContext);
	}
}

HRESULT m_IDirect3DX::EvictManagedTextures()
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		// Textures are loaded as managed in Direct3D9, so there is no need to manualy evict the texture
		return D3D_OK;
	}

	switch (ProxyDirectXVersion)
	{
	case 1:
	case 2:
	default:
		return DDERR_GENERIC;
	case 3:
		return GetProxyInterfaceV3()->EvictManagedTextures();
	case 7:
		return GetProxyInterfaceV7()->EvictManagedTextures();
	}
}

// ******************************
// IDirect3D v7 functions
// ******************************

HRESULT m_IDirect3DX::EnumDevices7(LPD3DENUMDEVICESCALLBACK7 lpEnumDevicesCallback7, LPD3DENUMDEVICESCALLBACK lpEnumDevicesCallback, LPVOID lpUserArg, bool ReverseOrder, DWORD DirectXVersion)
{
	Logging::LogDebug() << __FUNCTION__ << " (" << this << ")";

	if (Config.Dd7to9)
	{
		if (!lpEnumDevicesCallback7 && !lpEnumDevicesCallback)
		{
			return DDERR_INVALIDPARAMS;
		}

		// Update Cap9 cache
		GetCap9Cache();

		// Check cache
		if (D9Cache.empty())
		{
			LOG_LIMIT(100, __FUNCTION__ << " Error: could not get Cap9 cache!");
			return DDERR_INVALIDOBJECT;
		}

		DWORD DevSize =
			(DirectXVersion == 1) ? D3DDEVICEDESC1_SIZE :
			(DirectXVersion == 2) ? D3DDEVICEDESC5_SIZE :
			(DirectXVersion == 3) ? D3DDEVICEDESC6_SIZE : sizeof(D3DDEVICEDESC);

		static constexpr DWORD DeviceTypesForward[] = { D3DDEVTYPE_RAMP, D3DDEVTYPE_RGB, D3DDEVTYPE_HAL, D3DDEVTYPE_TNLHAL };
		static constexpr DWORD DeviceTypesReverse[] = { D3DDEVTYPE_TNLHAL, D3DDEVTYPE_HAL, D3DDEVTYPE_RGB, D3DDEVTYPE_RAMP };

		const auto& DeviceTypeList = ReverseOrder ? DeviceTypesReverse : DeviceTypesForward;

		// Loop through all adapters
		for (const auto& Type : DeviceTypeList)
		{
			// Get Device Caps
			D3DCAPS9 Caps9 = D9Cache.Caps9;

			// Convert device desc
			D3DDEVICEDESC7 DeviceDesc7;
			Caps9.DeviceType = (D3DDEVTYPE)Type;
			ConvertDeviceDesc(DeviceDesc7, Caps9, D9Cache.dwDeviceZBufferBitDepth, nullptr, DirectXVersion);

			LPSTR lpDescription = nullptr, lpName = nullptr;

			switch (Type)
			{
			case D3DDEVTYPE_RAMP:
				lpName = "Direct3D Ramp Device";
				lpDescription = "Microsoft Direct3D Ramp Software Emulation";
				break;

			default:
			case D3DDEVTYPE_RGB:
				lpName = "RGB Emulation";
				lpDescription = "Microsoft Direct3D RGB Software Emulation";
				break;

			case D3DDEVTYPE_HAL:
				lpName = "Direct3D HAL";
				lpDescription = "Microsoft Direct3D Hardware acceleration through Direct3D HAL";
				break;

			case D3DDEVTYPE_TNLHAL:
				lpName = "Direct3D T&L HAL";
				lpDescription = "Microsoft Direct3D Hardware Transform and Lighting acceleration capable device";
				break;
			}

			char Desc[MAX_PATH] = {};
			char Name[MAX_PATH] = {};

			strcpy_s(Desc, lpDescription);
			strcpy_s(Name, lpName);

			if (lpEnumDevicesCallback && Type != D3DDEVTYPE_TNLHAL)
			{
				// Get device GUID
				GUID deviceGUID = DeviceDesc7.deviceGUID;

				// For conversion
				D3DDEVICEDESC D3DDRVDevDesc = {}, D3DSWDevDesc = {};
				D3DDRVDevDesc.dwSize = sizeof(D3DDEVICEDESC);
				D3DSWDevDesc.dwSize = sizeof(D3DDEVICEDESC);

				// Get D3DDRVDevDesc data (D3DDEVTYPE_HAL)
				Caps9.DeviceType = D3DDEVTYPE_HAL;
				ConvertDeviceDesc(DeviceDesc7, Caps9, D9Cache.dwDeviceZBufferBitDepth, nullptr, DirectXVersion);
				ConvertDeviceDesc(D3DDRVDevDesc, DeviceDesc7);

				// Get D3DSWDevDesc data (D3DDEVTYPE_RAMP / D3DDEVTYPE_RGB)
				Caps9.DeviceType = (D3DDEVTYPE)(Type == D3DDEVTYPE_RAMP ? D3DDEVTYPE_RAMP : D3DDEVTYPE_RGB);
				ConvertDeviceDesc(DeviceDesc7, Caps9, D9Cache.dwDeviceZBufferBitDepth, nullptr, DirectXVersion);
				ConvertDeviceDesc(D3DSWDevDesc, DeviceDesc7);

				// Software devices have no hardware description. Games check dcmColorModel in the
				// hardware description to tell hardware devices from software emulation.
				if (Type == D3DDEVTYPE_RAMP || Type == D3DDEVTYPE_RGB)
				{
					D3DDRVDevDesc = {};
				}

				// Special handling for Ramp
				if (Type == D3DDEVTYPE_RAMP)
				{
					D3DSWDevDesc.dwFlags = 0;
					D3DSWDevDesc.dcmColorModel = D3DCOLOR_MONO;
				}

				D3DDRVDevDesc.dwSize = DevSize;
				D3DSWDevDesc.dwSize = DevSize;

				if (lpEnumDevicesCallback(&deviceGUID, Desc, Name, &D3DDRVDevDesc, &D3DSWDevDesc, lpUserArg) == DDENUMRET_CANCEL)
				{
					return D3D_OK;
				}
			}
			else if (lpEnumDevicesCallback7 && Type != D3DDEVTYPE_RAMP)
			{
				if (lpEnumDevicesCallback7(Desc, Name, &DeviceDesc7, lpUserArg) == DDENUMRET_CANCEL)
				{
					return D3D_OK;
				}
			}
		}

		return D3D_OK;
	}

	return GetProxyInterfaceV7()->EnumDevices(lpEnumDevicesCallback7, lpUserArg);
}

// ******************************
// Helper functions
// ******************************

void m_IDirect3DX::InitInterface(DWORD DirectXVersion)
{
	if (!Config.Dd7to9)
	{
		ResolutionHack();

		return;
	}

	if (ddrawParent)
	{
		CreatedByDDFactory = ddrawParent->IsCreatedByDDFactory();
	}

	AddRef(DirectXVersion);

	// Get Cap9 cache
	GetCap9Cache();
}

void m_IDirect3DX::ReleaseInterface()
{
	if (Config.Exiting)
	{
		return;
	}

	// Don't delete wrapper interface
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface);
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface2);
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface3);
	ProxyAddressLookupTableDdraw.SaveInterfaceAddress(WrapperInterface7);

	// Release device
	for (auto& entry : D3DDeviceList)
	{
		entry.Interface->ClearD3D(this);
	}

	// Release Light
	for (auto& entry : LightList)
	{
		entry->ClearD3D();
	}

	// Release Material
	for (auto& entry : MaterialList)
	{
		entry->ClearD3D();
	}

	// Release Vertex Buffer
	for (auto& entry : VertexBufferList)
	{
		entry.Interface->ClearD3D();
	}

	// Release Viewport
	for (auto& entry : ViewportList)
	{
		entry->ClearD3D();
	}
}

void* m_IDirect3DX::GetWrapperInterfaceX(DWORD DirectXVersion)
{
	switch (DirectXVersion)
	{
	case 0:
		if (WrapperInterface7) return WrapperInterface7;
		if (WrapperInterface3) return WrapperInterface3;
		if (WrapperInterface2) return WrapperInterface2;
		if (WrapperInterface) return WrapperInterface;
		break;
	case 1:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface, (LPDIRECT3D)ProxyInterface, this);
	case 2:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface2, (LPDIRECT3D2)ProxyInterface, this);
	case 3:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface3, (LPDIRECT3D3)ProxyInterface, this);
	case 7:
		return ProxyAddressLookupTableDdraw.GetInterfaceAddress(WrapperInterface7, (LPDIRECT3D7)ProxyInterface, this);
	}
	LOG_LIMIT(100, __FUNCTION__ << " Error: wrapper interface version not found: " << DirectXVersion);
	return nullptr;
}

void m_IDirect3DX::GetCap9Cache()
{
	// Check for device
	if (ddrawParent)
	{
		ddrawParent->GetD9Caps(D9Cache.Caps9, D9Cache.dwDeviceZBufferBitDepth, D9Cache.zFormat);
	}
}

void m_IDirect3DX::AddLight(m_IDirect3DLight* lpLight)
{
	if (!lpLight)
	{
		return;
	}

	LightList.insert(lpLight);
}

void m_IDirect3DX::ClearLight(m_IDirect3DLight* lpLight)
{
	// Find and remove the light from the list
	auto it = std::find(LightList.begin(), LightList.end(), lpLight);
	if (it != LightList.end())
	{
		LightList.erase(it);
	}
	// Remove light from all viewports
	for (auto& entry : ViewportList)
	{
		entry->DeleteLight(lpLight);
	}
	// Remove light from all D3D devices
	for (auto& entry : D3DDeviceList)
	{
		entry.Interface->ClearLight(lpLight);
	}
}

void m_IDirect3DX::SetTextureHandle(D3DTEXTUREHANDLE& tHandle, m_IDirect3DTextureX* pTextureX)
{
	if (tHandle && pTextureX)
	{
		// Ensure that the handle is unique
		while (GetTexture(tHandle))
		{
			tHandle += 4;
		}

		TextureHandleMap[tHandle] = pTextureX;
	}
}

void m_IDirect3DX::SwapTextureHandles(D3DTEXTUREHANDLE tHandle1, m_IDirect3DTextureX* pTextureX1, D3DTEXTUREHANDLE tHandle2, m_IDirect3DTextureX* pTextureX2)
{
	if (tHandle1 && pTextureX1 && tHandle2 && pTextureX2)
	{
		// Swap texture handle1
		pTextureX1->SetHandle(tHandle2);
		TextureHandleMap[tHandle2] = pTextureX1;

		// Swap texture handle2
		pTextureX2->SetHandle(tHandle1);
		TextureHandleMap[tHandle1] = pTextureX2;
	}
}

void m_IDirect3DX::ClearTextureHandle(D3DTEXTUREHANDLE tHandle)
{
	if (tHandle)
	{
		TextureHandleMap.erase(tHandle);

		for (auto& entry : D3DDeviceList)
		{
			entry.Interface->ClearTextureHandle(tHandle);
		}
	}
}

void m_IDirect3DX::AddMaterial(m_IDirect3DMaterialX* lpMaterialX)
{
	if (!lpMaterialX)
	{
		return;
	}

	MaterialList.insert(lpMaterialX);
}

void m_IDirect3DX::SetMaterialHandle(D3DMATERIALHANDLE& mHandle, m_IDirect3DMaterialX* lpMaterial)
{
	if (mHandle && lpMaterial)
	{
		// Ensure that the handle is unique
		while (GetMaterial(mHandle))
		{
			mHandle += 4;
		}

		MaterialHandleMap[mHandle] = lpMaterial;
	}
}

void m_IDirect3DX::ClearMaterial(m_IDirect3DMaterialX* lpMaterialX, D3DMATERIALHANDLE mHandle)
{
	// Find and remove the material from the list
	auto it = std::find(MaterialList.begin(), MaterialList.end(), lpMaterialX);
	if (it != MaterialList.end())
	{
		MaterialList.erase(it);
	}
	// Remove material handle for all D3D devices
	if (mHandle)
	{
		MaterialHandleMap.erase(mHandle);

		for (auto& entry : D3DDeviceList)
		{
			entry.Interface->ClearMaterialHandle(mHandle);
		}
	}
}

void m_IDirect3DX::AddViewport(m_IDirect3DViewportX* lpViewportX)
{
	if (!lpViewportX)
	{
		return;
	}

	ViewportList.insert(lpViewportX);
}

void m_IDirect3DX::ClearViewport(m_IDirect3DViewportX* lpViewportX)
{
	// Find and remove the viewport from the list
	auto it = std::find(ViewportList.begin(), ViewportList.end(), lpViewportX);
	if (it != ViewportList.end())
	{
		ViewportList.erase(it);
	}
}

void m_IDirect3DX::GetViewportResolution(DWORD& Width, DWORD& Height)
{
	if (ddrawParent)
	{
		ddrawParent->GetViewportResolution(Width, Height);
	}
}

void m_IDirect3DX::AddD3DDevice(m_IDirect3DDeviceX* lpD3DDevice)
{
	if (!lpD3DDevice)
	{
		return;
	}

	D3DDeviceList.push_back({ lpD3DDevice, 0, 0 });
}

void m_IDirect3DX::ClearD3DDevice(m_IDirect3DDeviceX* lpD3DDevice)
{
	// Find and remove the device from the list
	auto it = std::find_if(D3DDeviceList.begin(), D3DDeviceList.end(),
		[lpD3DDevice](auto entry) {
			return entry.Interface == lpD3DDevice;
		});
	if (it != D3DDeviceList.end())
	{
		DWORD RefCount = it->RefCount;
		DWORD DxVersion = it->DxVersion;
		D3DDeviceList.erase(it);	// Erase from list before releasing
		if (ddrawParent && D3DDeviceList.empty())
		{
			ddrawParent->ClearD3DDevice();
		}
		if (RefCount)
		{
			for (UINT x = 0; x < RefCount; x++)
			{
				ULONG ref = Release(DxVersion);
				if (ref == 0)
				{
					break;
				}
			}
		}
	}
}

void m_IDirect3DX::AddVertexBuffer(m_IDirect3DVertexBufferX* lpVertexBufferX)
{
	if (!lpVertexBufferX)
	{
		return;
	}

	// Check if buffer is already in the list
	auto it = std::find_if(VertexBufferList.begin(), VertexBufferList.end(),
		[lpVertexBufferX](auto entry) {
		return entry.Interface == lpVertexBufferX;
	});
	if (it != VertexBufferList.end())
	{
		return;
	}

	VertexBufferList.push_back({ lpVertexBufferX, 0, 0 });
}

void m_IDirect3DX::ClearVertexBuffer(m_IDirect3DVertexBufferX* lpVertexBufferX)
{
	// Find and remove the buffer from the list
	auto it = std::find_if(VertexBufferList.begin(), VertexBufferList.end(),
		[lpVertexBufferX](auto entry) {
			return entry.Interface == lpVertexBufferX;
		});
	if (it != VertexBufferList.end())
	{
		DWORD RefCount = it->RefCount;
		DWORD DxVersion = it->DxVersion;
		VertexBufferList.erase(it);	// Erase from list before releasing
		if (RefCount == 1)
		{
			Release(DxVersion);
		}
	}
}

void m_IDirect3DX::ClearSurface(m_IDirectDrawSurfaceX* lpSurfaceX)
{
	for (auto& entry : ViewportList)
	{
		entry->ClearSurface(lpSurfaceX);
	}
}

void m_IDirect3DX::ResolutionHack()
{
	if (Config.DdrawResolutionHack)
	{
		if (GetD3DPath)
		{
			GetD3DPath = false;
			GetSystemDirectoryA(D3DImPath, MAX_PATH);
			strcpy_s(D3DIm700Path, MAX_PATH, D3DImPath);
			strcat_s(D3DImPath, MAX_PATH, "\\d3dim.dll");
			strcat_s(D3DIm700Path, MAX_PATH, "\\d3dim700.dll");
		}

		if (!hD3DIm)
		{
			hD3DIm = GetModuleHandleA(D3DImPath);
			if (hD3DIm)
			{
				LOG_LIMIT(3, __FUNCTION__ << " Found loaded dll: 'd3dim.dll'");
				Utils::DDrawResolutionHack(hD3DIm);
			}
		}

		if (!hD3DIm700)
		{
			hD3DIm700 = GetModuleHandleA(D3DIm700Path);
			if (hD3DIm700)
			{
				LOG_LIMIT(3, __FUNCTION__ << " Found loaded dll: 'd3dim700.dll'");
				Utils::DDrawResolutionHack(hD3DIm700);
			}
		}
	}
}

void m_IDirect3DX::ClearDdraw()
{
	for (auto& entry : D3DDeviceList)
	{
		entry.Interface->ClearDdraw();
	}

	ddrawParent = nullptr;
}
