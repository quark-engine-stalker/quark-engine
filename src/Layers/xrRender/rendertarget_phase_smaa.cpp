#include "stdafx.h"

void CRenderTarget::phase_ssfx_upscale_pos()
{
	PIX_EVENT(phase_ssfx_upscale_pos);
	const FLOAT zero[4] = {};
	HW.pContext->ClearRenderTargetView(rt_ssfx_hud_position->pRT, zero);
	HW.pContext->ClearDepthStencilView(rt_ssfx_hud_depth->pZRT,
		D3D_CLEAR_DEPTH | D3D_CLEAR_STENCIL, 1.f, 0);
	u_setrt(rt_ssfx_hud_position, nullptr, nullptr, nullptr, rt_ssfx_hud_depth->pZRT);
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	RImplementation.r_dsgraph_render_hud_fullres();
	// Zero HUD depth inside the lens so thermal shading uses world normals.
	if (scope_3D_fake_enabled && rt_ssfx_3dssmask && RImplementation.mapScopeHUDSorted.size())
		RImplementation.r_dsgraph_render_scope_mask(false);

	if (!need_motion_vectors())
		HW.pContext->ClearRenderTargetView(rt_ssfx_motion_vectors->pRT, zero);
	if (RImplementation.o.dx10_msaa)
	{
		HW.pContext->ResolveSubresource(rt_ssfx_resolved_pos->pSurface, 0, rt_Position->pSurface, 0,
			DXGI_FORMAT_R16G16B16A16_FLOAT);
		HW.pContext->ResolveSubresource(rt_ssfx_resolved_heat->pSurface, 0, rt_Heat->pSurface, 0,
			DXGI_FORMAT_R8G8B8A8_UNORM);
		HW.pContext->ResolveSubresource(rt_ssfx_resolved_mv->pSurface, 0, rt_ssfx_motion_vectors->pSurface, 0,
			DXGI_FORMAT_R16G16B16A16_FLOAT);
	}

	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	const u32 color = color_rgba(0, 0, 0, 255);
	for (u32 pass = 0; pass != 2; ++pass)
	{
		if (pass == 0) u_setrt(rt_upscaled_pos, rt_upscaled_heat, nullptr, nullptr);
		else u_setrt(rt_upscaled_pos_pv, rt_upscaled_data_pv, nullptr, nullptr);
		RCache.set_CullMode(CULL_NONE);
		RCache.set_Stencil(FALSE);
		u32 offset;
		FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
		pv->set(0, h, EPS_S, 1.f, color, 0.f, 1.f); ++pv;
		pv->set(0, 0, EPS_S, 1.f, color, 0.f, 0.f); ++pv;
		pv->set(w, h, EPS_S, 1.f, color, 1.f, 1.f); ++pv;
		pv->set(w, 0, EPS_S, 1.f, color, 1.f, 0.f); ++pv;
		RCache.Vertex.Unlock(4, g_combine->vb_stride);
		RCache.set_Element(s_ssfx_upscale_pos->E[pass]);
		RCache.set_Geometry(g_combine);
		RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
	}
}


void CRenderTarget::phase_smaa()
{
	PIX_EVENT(phase_smaa);
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);
	FLOAT ColorRGBA[4] = {0.0f, 0.0f, 0.0f, 0.0f};

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);

	Fvector2 p0, p1;
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);

	//////////////////////////////////////////////////////////////////////////
	//Edge detection
	u_setrt(rt_smaa_edgetex, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x1, 0, 0, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
	HW.pContext->ClearRenderTargetView(rt_smaa_edgetex->pRT, ColorRGBA);

	// Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element((pp_source_is_generic() ? s_smaa_pp : s_smaa)->E[0]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	//////////////////////////////////////////////////////////////////////////
	//Blending
	u_setrt(rt_smaa_blendtex, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x1, 0, 0, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
	HW.pContext->ClearRenderTargetView(rt_smaa_blendtex->pRT, ColorRGBA);

	// Fill vertex buffer
	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element((pp_source_is_generic() ? s_smaa_pp : s_smaa)->E[1]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
	const ref_rt& dest_rt = pp_target();
	u_setrt(dest_rt, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	// Fill vertex buffer
	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element((pp_source_is_generic() ? s_smaa_pp : s_smaa)->E[2]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	pp_swap();
}


void CRenderTarget::phase_ssfx_taa()
{
	PIX_EVENT(phase_ssfx_taa);
	const bool sourceGeneric = pp_source_is_generic();
	const ref_shader& taaShader = sourceGeneric ? s_ssfx_taa_pp : s_ssfx_taa;

	u32 Offset = 0;
	Fvector2 p0, p1;

	u32 C = color_rgba(255, 255, 255, 255);
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);
	float d_Z = EPS_S;
	float d_W = 1.f;

	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);

	// Temp motion vectors
	u_setrt(rt_ssfx_accum, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(taaShader->E[0]);

	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	
	HW.pContext->CopyResource(rt_ssfx_taa->pSurface, rt_ssfx_accum->pSurface);

	// A level transition invalidates the persistent temporal surfaces. Seed the
	// first frame from the current scene before running the blend, otherwise TAA
	// can project geometry/lighting from the previous save onto this one.
	if (!m_temporal_history_valid)
	{
		const ref_rt& current_rt = sourceGeneric ? rt_Generic : rt_Generic_0;
		HW.pContext->CopyResource(rt_ssfx_prev_frame->pSurface, current_rt->pSurface);
		HW.pContext->CopyResource(rt_ssfx_prevPos->pSurface, rt_Position->pSurface);
	}

	// TAA
	// Avoid reading and writing rt_Generic in the same pass when the ping-pong chain
	// currently ends there. Non-MSAA writes to rt_Color as before.
	ref_rt dest_rt = RImplementation.o.dx10_msaa ? (sourceGeneric ? rt_Generic_0 : rt_Generic) : rt_Color;

	u_setrt(dest_rt, nullptr, nullptr, nullptr); // rt_ssfx_taa
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(taaShader->E[1]);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	// Accumulate
	HW.pContext->CopyResource(rt_ssfx_prev_frame->pSurface, dest_rt->pSurface);

	// Sharpening phase
	u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	// Draw COLOR
	RCache.set_Element(taaShader->E[2]);
	
	RCache.set_c("taa_setup", ps_ssfx_taa);

	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	// Sharpening always leaves the final image in rt_Generic_0.
	pp_begin();
}
