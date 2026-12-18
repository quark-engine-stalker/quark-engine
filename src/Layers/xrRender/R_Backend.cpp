#include "stdafx.h"
#pragma hdrstop

#include "../xrRenderDX10/dx10BufferUtils.h"
#include "../../xrEngine/IRenderable.h"

#include <wrl/client.h>


namespace geometry_overdraw
{
bool capture = false;

namespace
{
using Microsoft::WRL::ComPtr;
ComPtr<ID3D11Texture2D> heatmap;
ComPtr<ID3D11RenderTargetView> heatmap_rtv;
ComPtr<ID3D11PixelShader> heatmap_ps;
ComPtr<ID3D11BlendState> additive;
ComPtr<ID3D11RasterizerState> wireframe;
D3D11_TEXTURE2D_DESC heatmap_desc{};

bool create_states()
{
	static constexpr char source[] =
		"float4 main() : SV_Target { return float4(0.12, 0.043, 0.012, 0.0); }";
	ComPtr<ID3DBlob> code;
	if (FAILED(D3DCompile(source, sizeof(source) - 1, "geometry_overdraw", nullptr, nullptr, "main", "ps_4_0",
		0, 0, code.GetAddressOf(), nullptr)) ||
		FAILED(HW.pDevice->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
			heatmap_ps.ReleaseAndGetAddressOf())))
		return false;

	D3D11_BLEND_DESC blend{};
	auto& color = blend.RenderTarget[0];
	color.BlendEnable = TRUE;
	color.SrcBlend = color.DestBlend = D3D11_BLEND_ONE;
	color.BlendOp = D3D11_BLEND_OP_ADD;
	color.SrcBlendAlpha = D3D11_BLEND_ZERO;
	color.DestBlendAlpha = D3D11_BLEND_ONE;
	color.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	color.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	if (FAILED(HW.pDevice->CreateBlendState(&blend, additive.ReleaseAndGetAddressOf())))
		return false;

	D3D11_RASTERIZER_DESC raster{};
	raster.FillMode = D3D11_FILL_WIREFRAME;
	raster.CullMode = D3D11_CULL_NONE;
	raster.DepthClipEnable = TRUE;
	return SUCCEEDED(HW.pDevice->CreateRasterizerState(&raster, wireframe.ReleaseAndGetAddressOf()));
}

struct Targets
{
	ID3D11RenderTargetView* colors[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
	ID3D11DepthStencilView* depth = nullptr;

	Targets() { HW.pContext->OMGetRenderTargets(_countof(colors), colors, &depth); }

	~Targets()
	{
		HW.pContext->OMSetRenderTargets(_countof(colors), colors, depth);
		for (auto*& color : colors)
			_RELEASE(color);
		_RELEASE(depth);
	}
};
} // namespace

bool begin(bool enabled)
{
	if (!enabled)
	{
		heatmap_rtv.Reset();
		heatmap.Reset();
		return false;
	}
	if (!wireframe && !create_states())
		return false;

	ComPtr<ID3D11Resource> backbuffer;
	HW.pBaseRT->GetResource(backbuffer.GetAddressOf());
	ComPtr<ID3D11Texture2D> output;
	if (FAILED(backbuffer.As(&output)))
		return false;
	D3D11_TEXTURE2D_DESC desc{};
	output->GetDesc(&desc);
	if (!heatmap_rtv || desc.Width != heatmap_desc.Width || desc.Height != heatmap_desc.Height ||
		desc.Format != heatmap_desc.Format || desc.SampleDesc.Count != heatmap_desc.SampleDesc.Count ||
		desc.SampleDesc.Quality != heatmap_desc.SampleDesc.Quality)
	{
		heatmap_rtv.Reset();
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_RENDER_TARGET;
		desc.CPUAccessFlags = 0;
		desc.MiscFlags = 0;
		if (FAILED(HW.pDevice->CreateTexture2D(&desc, nullptr, heatmap.ReleaseAndGetAddressOf())) ||
			FAILED(HW.pDevice->CreateRenderTargetView(heatmap.Get(), nullptr, heatmap_rtv.GetAddressOf())))
			return false;
		heatmap_desc = desc;
	}
	const float black[]{0.f, 0.f, 0.f, 1.f};
	HW.pContext->ClearRenderTargetView(heatmap_rtv.Get(), black);
	return true;
}

void draw(UINT count, UINT start, INT base_vertex, bool indexed)
{
	auto* context = HW.pContext;
	Targets targets;
	ComPtr<ID3D11RasterizerState> raster;
	ComPtr<ID3D11BlendState> blend;
	ComPtr<ID3D11PixelShader> pixel;
	ComPtr<ID3D11Predicate> predicate;
	float blend_factor[4];
	UINT sample_mask;
	BOOL predicate_value;
	context->RSGetState(raster.GetAddressOf());
	context->OMGetBlendState(blend.GetAddressOf(), blend_factor, &sample_mask);
	context->PSGetShader(pixel.GetAddressOf(), nullptr, nullptr);
	context->GetPredication(predicate.GetAddressOf(), &predicate_value);

	D3D11_VIEWPORT views[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
	UINT view_count = _countof(views);
	context->RSGetViewports(&view_count, views);
	const D3D11_VIEWPORT full{0.f, 0.f, float(heatmap_desc.Width), float(heatmap_desc.Height), 0.f, 1.f};
	context->RSSetViewports(1, &full);
	context->RSSetState(wireframe.Get());
	context->OMSetRenderTargets(1, heatmap_rtv.GetAddressOf(), nullptr);
	context->OMSetBlendState(additive.Get(), nullptr, ~0u);
	context->PSSetShader(heatmap_ps.Get(), nullptr, 0);
	context->SetPredication(nullptr, FALSE); // Show the draws submitted by the CPU, including GPU-predicated draws.
	if (indexed)
		context->DrawIndexed(count, start, base_vertex);
	else
		context->Draw(count, start);
	context->SetPredication(predicate.Get(), predicate_value);
	context->PSSetShader(pixel.Get(), nullptr, 0);
	context->OMSetBlendState(blend.Get(), blend_factor, sample_mask);
	context->RSSetState(raster.Get());
	context->RSSetViewports(view_count, views);
}

void present()
{
	Targets targets;
	ComPtr<ID3D11Resource> output;
	HW.pBaseRT->GetResource(output.GetAddressOf());
	HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
	HW.pContext->CopyResource(output.Get(), heatmap.Get());
}

void release()
{
	capture = false;
	heatmap_rtv.Reset();
	heatmap.Reset();
	heatmap_ps.Reset();
	additive.Reset();
	wireframe.Reset();
}
} // namespace geometry_overdraw

CBackend RCache;

// Create Quad-IB

void CBackend::RestoreQuadIBData()
{
}

void CBackend::CreateQuadIB()
{
	static const u32 dwTriCount = 4 * 1024;
	static const u32 dwIdxCount = dwTriCount * 2 * 3;
	u16 IndexBuffer[dwIdxCount];
	u16* Indices = IndexBuffer;

	D3D_BUFFER_DESC desc;
	desc.ByteWidth = dwIdxCount * 2;

	desc.Usage = D3D_USAGE_DEFAULT;
	desc.BindFlags = D3D_BIND_INDEX_BUFFER;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;

	D3D_SUBRESOURCE_DATA subData;
	subData.pSysMem = IndexBuffer;

	{
		int Cnt = 0;
		int ICnt = 0;
		for (int i = 0; i < dwTriCount; i++)
		{
			Indices[ICnt++] = u16(Cnt + 0);
			Indices[ICnt++] = u16(Cnt + 1);
			Indices[ICnt++] = u16(Cnt + 2);

			Indices[ICnt++] = u16(Cnt + 3);
			Indices[ICnt++] = u16(Cnt + 2);
			Indices[ICnt++] = u16(Cnt + 1);

			Cnt += 4;
		}
	}

	R_CHK(HW.pDevice->CreateBuffer ( &desc, &subData, &QuadIB));
	HW.stats_manager.increment_stats_ib(QuadIB);
}


// Device dependance
void CBackend::OnDeviceCreate()
{
	CreateQuadIB();

	// streams
	Vertex.Create();
	Index.Create();

	InitDebugDraw();

	// invalidate caching
	Invalidate();
}

void CBackend::OnDeviceDestroy()
{
	geometry_overdraw::release();
	// streams
	Index.Destroy();
	Vertex.Destroy();

	DestroyDebugDraw();

	// Quad
	HW.stats_manager.decrement_stats_ib(QuadIB);
	_RELEASE(QuadIB);
}

void R_bus_object::map(R_constant* C, ShaderBus::lane* l)
{
	RCache.set_c(C, l->bound.x, l->bound.y, l->bound.z, l->bound.w);
	if (count < ShaderBus::max_object_lanes)
	{
		c[count] = C;
		lanes[count++] = l;
	}
}

void R_bus_object::write_object(IRenderable* O)
{
	const ShaderBus::object_values* block = O ? O->renderable.bus_values : nullptr;
	for (u32 i = 0; i < count; ++i)
	{
		const Fvector4& v = ShaderBus::object_bound(lanes[i], block);
		RCache.set_c(c[i], v.x, v.y, v.z, v.w);
	}
	object_applied = true;
}

void R_bus_object::write_defaults()
{
	// the material step right after an object draw keeps that object's values
	if (object_applied)
	{
		object_applied = false;
		return;
	}

	for (u32 i = 0; i < count; ++i)
		RCache.set_c(c[i], lanes[i]->bound.x, lanes[i]->bound.y, lanes[i]->bound.z, lanes[i]->bound.w);
}
