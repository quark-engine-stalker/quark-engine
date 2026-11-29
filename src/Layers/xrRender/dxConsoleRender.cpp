#include "stdafx.h"
#include "dxConsoleRender.h"

dxConsoleRender::dxConsoleRender()
{
	m_Shader.create("hud\\crosshair");
	m_Geom.create(FVF::F_TL, RCache.Vertex.Buffer(), RCache.QuadIB);
}

void dxConsoleRender::Copy(IConsoleRender& _in)
{
	*this = *(dxConsoleRender*)&_in;
}

void dxConsoleRender::OnRender(bool bGame)
{
	VERIFY(HW.pDevice);


	const float width = static_cast<float>(Device.dwWidth);
	const float height = static_cast<float>(bGame ? Device.dwHeight / 2 : Device.dwHeight);

	u32 vOffset = 0;
	//	TODO: DX10: Implement console background clearing for DX10
	FVF::TL* verts = (FVF::TL*)RCache.Vertex.Lock(4, m_Geom->vb_stride, vOffset);
	verts->set(0.0f, height, D3DCOLOR_XRGB(32, 32, 32), 0, 0);
	verts++;
	verts->set(0.0f, 0.0f, D3DCOLOR_XRGB(32, 32, 32), 0, 0);
	verts++;
	verts->set(width, height, D3DCOLOR_XRGB(32, 32, 32), 0, 0);
	verts++;
	verts->set(width, 0.0f, D3DCOLOR_XRGB(32, 32, 32), 0, 0);
	verts++;
	RCache.Vertex.Unlock(4, m_Geom->vb_stride);

	RCache.set_Element(m_Shader->E[0]);
	RCache.set_Geometry(m_Geom);

	RCache.Render(D3DPT_TRIANGLELIST, vOffset, 0, 4, 0, 2);
}
