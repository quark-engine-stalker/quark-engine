#include "stdafx.h"

void CRenderTarget::phase_nightvision()
{
	PIX_EVENT(phase_nightvision);
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);

	Fvector2 p0, p1;
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);
	
	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
	const ref_rt& dest_rt = pp_target();
	u_setrt(dest_rt, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element((pp_source_is_generic() ? s_nightvision_pp : s_nightvision)->E[ps_r2_nightvision]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	
	pp_swap();
};


//crookr
void CRenderTarget::phase_fakescope()
{
	PIX_EVENT(phase_fakescope);
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);

	Fvector2 p0, p1;
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);

	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
	const ref_rt& dest_rt = pp_target();
	u_setrt(dest_rt, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element((pp_source_is_generic() ? s_fakescope_pp : s_fakescope)->E[ps_r2_nightvision]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	pp_swap();
};

//--DSR-- HeatVision_start
void CRenderTarget::phase_heatvision()
{
	PIX_EVENT(phase_heatvision);
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(Device.dwWidth);
	float h = float(Device.dwHeight);

	Fvector2 p0, p1;
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);

	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
	const ref_rt& dest_rt = pp_target();
	u_setrt(dest_rt, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element((pp_source_is_generic() ? s_heatvision_pp : s_heatvision)->E[ps_r2_heatvision]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	pp_swap();
};
//--DSR-- HeatVision_start

void CRenderTarget::phase_3DSSReticle()
{
	PIX_EVENT(phase_3DSSReticle);
	if (!RImplementation.mapScopeHUDSorted.size())
		return;

	const ref_rt& sceneRT = pp_source_is_generic() ? rt_Generic : rt_Generic_0;
	if (rt_ssfx_3dssmask)
	{
		const FLOAT zero[4] = {};
		HW.pContext->ClearRenderTargetView(rt_ssfx_3dssmask->pRT, zero);
		u_setrt(rt_ssfx_3dssmask, nullptr, nullptr, nullptr, rt_ssfx_hud_depth->pZRT);
		RImplementation.r_dsgraph_render_scope_mask(false);
		u_setrt(sceneRT, nullptr, nullptr, nullptr, nullptr);
		RImplementation.r_dsgraph_render_scope_mask(true);
	}
	if (!RImplementation.o.ssfx_pos_upscale)
		HW.pContext->CopyResource(rt_Generic_2->pSurface, rt_Position->pSurface);
	HW.pContext->CopyResource(rt_Generic_temp->pSurface, sceneRT->pSurface);

	if (RImplementation.o.ssfx_pos_upscale)
		u_setrt(sceneRT, nullptr, nullptr, nullptr, rt_ssfx_hud_depth->pZRT);
	else
		u_setrt(sceneRT, rt_Position, 0, HW.pBaseZB);

	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();

	RImplementation.render_Reticle();
};
