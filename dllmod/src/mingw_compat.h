// MinGW's d3d12.h lacks this typedef, which the ImGui DX12 backend uses.
// Only force-included in MinGW builds (local compile checks); MSVC has it.
#pragma once
#include <d3d12.h>
#ifndef QS_HAVE_PFN_SERIALIZE_ROOT_SIGNATURE
typedef HRESULT(WINAPI* PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION,
                                                           ID3DBlob**, ID3DBlob**);
#endif
