#include "stdafx.h"
#include "dxEnvironmentRender.h"

#include "dxRenderDeviceRender.h"

#include "../../xrEngine/environment.h"
#include "../../xrCore/quark_memory_management.h"
#include "../../Layers/xrRender/ResourceManager.h"

#include "../../xrEngine/xr_efflensflare.h"

static Fmatrix mSky_prev = Fidentity;

//////////////////////////////////////////////////////////////////////////
// half box def
static Fvector3 hbox_verts[24] =
{
	{-1.f, -1.f, -1.f}, {-1.f, -1.01f, -1.f}, // down
	{1.f, -1.f, -1.f}, {1.f, -1.01f, -1.f}, // down
	{-1.f, -1.f, 1.f}, {-1.f, -1.01f, 1.f}, // down
	{1.f, -1.f, 1.f}, {1.f, -1.01f, 1.f}, // down
	/* AVO: sky box stretch fix
	{-1.f,	 2.f,	-1.f}, {-1.f,	 1.f,	-1.f},
	{ 1.f,	 2.f,	-1.f}, { 1.f,	 1.f,	-1.f},
	{-1.f,	 2.f,	 1.f}, {-1.f,	 1.f,	 1.f},
	{ 1.f,	 2.f,	 1.f}, { 1.f,	 1.f,	 1.f},
	*/
	{-1.f, 1.f, -1.f}, {-1.f, 1.f, -1.f},
	{1.f, 1.f, -1.f}, {1.f, 1.f, -1.f},
	{-1.f, 1.f, 1.f}, {-1.f, 1.f, 1.f},
	{1.f, 1.f, 1.f}, {1.f, 1.f, 1.f},
	/* AVO: end */
	{-1.f, 0.f, -1.f}, {-1.f, -1.f, -1.f}, // half
	{1.f, 0.f, -1.f}, {1.f, -1.f, -1.f}, // half
	{1.f, 0.f, 1.f}, {1.f, -1.f, 1.f}, // half
	{-1.f, 0.f, 1.f}, {-1.f, -1.f, 1.f} // half
};
static u16 hbox_faces[20 * 3] =
{
	0, 2, 3,
	3, 1, 0,
	4, 5, 7,
	7, 6, 4,
	0, 1, 9,
	9, 8, 0,
	8, 9, 5,
	5, 4, 8,
	1, 3, 10,
	10, 9, 1,
	9, 10, 7,
	7, 5, 9,
	3, 2, 11,
	11, 10, 3,
	10, 11, 6,
	6, 7, 10,
	2, 0, 8,
	8, 11, 2,
	11, 8, 4,
	4, 6, 11
};

#pragma pack(push,1)
struct v_skybox
{
	Fvector3 p;
	u32 color;
	Fvector3 uv [2];

	void set(Fvector3& _p, u32 _c, Fvector3& _tc)
	{
		p = _p;
		color = _c;
		uv[0] = _tc;
		uv[1] = _tc;
	}
};

const u32 v_skybox_fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2 | D3DFVF_TEXCOORDSIZE3(0) | D3DFVF_TEXCOORDSIZE3(1);

struct v_clouds
{
	Fvector3 p;
	u32 color;
	u32 intensity;

	void set(Fvector3& _p, u32 _c, u32 _i)
	{
		p = _p;
		color = _c;
		intensity = _i;
	}
};

const u32 v_clouds_fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
#pragma pack(pop)

void dxEnvDescriptorRender::Copy(IEnvDescriptorRender& _in)
{
	*this = *(dxEnvDescriptorRender*)&_in;
}

void dxEnvDescriptorMixerRender::Copy(IEnvDescriptorMixerRender& _in)
{
	*this = *(dxEnvDescriptorMixerRender*)&_in;
}

void dxEnvironmentRender::Copy(IEnvironmentRender& _in)
{
	*this = *(dxEnvironmentRender*)&_in;
}

particles_systems::library_interface const& dxEnvironmentRender::particles_systems_library()
{
	return (RImplementation.PSLibrary);
}

void dxEnvDescriptorMixerRender::Destroy()
{
	sky_r_textures.clear();
	sky_r_textures_env.clear();
	clouds_r_textures.clear();
}

void dxEnvDescriptorMixerRender::Clear()
{
	std::pair<u32, ref_texture> zero = mk_pair(u32(0), ref_texture(0));
	sky_r_textures.clear();
	sky_r_textures.push_back(zero);
	sky_r_textures.push_back(zero);
	sky_r_textures.push_back(zero);

	sky_r_textures_env.clear();
	sky_r_textures_env.push_back(zero);
	sky_r_textures_env.push_back(zero);
	sky_r_textures_env.push_back(zero);

	clouds_r_textures.clear();
	clouds_r_textures.push_back(zero);
	clouds_r_textures.push_back(zero);
	clouds_r_textures.push_back(zero);
}

void dxEnvDescriptorMixerRender::lerp(IEnvDescriptorRender* inA, IEnvDescriptorRender* inB)
{
	dxEnvDescriptorRender* pA = (dxEnvDescriptorRender *)inA;
	dxEnvDescriptorRender* pB = (dxEnvDescriptorRender *)inB;

	pA->EnsureTextures();
	pB->EnsureTextures();
	pA->last_used_time = pB->last_used_time = Device.dwTimeContinual;

	sky_r_textures.clear();
	sky_r_textures.push_back(mk_pair(0, pA->sky_texture));
	sky_r_textures.push_back(mk_pair(1, pB->sky_texture));

	sky_r_textures_env.clear();

	sky_r_textures_env.push_back(mk_pair(0, pA->sky_texture_env));
	sky_r_textures_env.push_back(mk_pair(1, pB->sky_texture_env));

	clouds_r_textures.clear();
	clouds_r_textures.push_back(mk_pair(0, pA->clouds_texture));
	clouds_r_textures.push_back(mk_pair(1, pB->clouds_texture));
}

void dxEnvDescriptorRender::EnsureTextures()
{
	if (textures_loaded)
		return;
	if (sky_name.size()) sky_texture.create(sky_name.c_str());
	if (sky_env_name.size()) sky_texture_env.create(sky_env_name.c_str());
	if (clouds_name.size()) clouds_texture.create(clouds_name.c_str());
	textures_loaded = true;
}

void dxEnvDescriptorRender::OnDeviceCreate(CEnvDescriptor& owner)
{
	sky_name = owner.sky_texture_name;
	sky_env_name = owner.sky_texture_env_name;
	clouds_name = owner.clouds_texture_name;
	textures_loaded = false;

	CEnvironment& env = g_pGamePersistent->Environment();
#ifndef _EDITOR
	// Bulk creation on load/reset records the names. The mixer resolves the
	// selected pair, while a script editing CurrentEnv still updates it here.
	if (quark_memory::enabled() && !env.m_paused && &owner != env.CurrentEnv)
		return;
#endif

	EnsureTextures();
	if (!env.m_paused)
		return;

	auto& mixRen = static_cast<dxEnvDescriptorMixerRender&>(*env.CurrentEnv->m_pDescriptorMixer);

	if (owner.sky_texture_name.size())
	{
		mixRen.sky_r_textures.clear();
		mixRen.sky_r_textures.push_back(mk_pair(0, sky_texture));
		mixRen.sky_r_textures.push_back(mk_pair(1, sky_texture));
	}

	if (owner.sky_texture_env_name.size())
	{
		mixRen.sky_r_textures_env.clear();
		mixRen.sky_r_textures_env.push_back(mk_pair(0, sky_texture_env));
		mixRen.sky_r_textures_env.push_back(mk_pair(1, sky_texture_env));
	}

	if (owner.clouds_texture_name.size())
	{
		mixRen.clouds_r_textures.clear();
		mixRen.clouds_r_textures.push_back(mk_pair(0, clouds_texture));
		mixRen.clouds_r_textures.push_back(mk_pair(1, clouds_texture));
	}
}

bool dxEnvDescriptorRender::ReleaseTextures()
{
	if (!sky_texture && !sky_texture_env && !clouds_texture)
		return false;
	sky_texture.destroy();
	sky_texture_env.destroy();
	clouds_texture.destroy();
	textures_loaded = false;
	return true;
}

void dxEnvDescriptorRender::OnDeviceDestroy()
{
	ReleaseTextures();
}

u32 dxEnvironmentRender::TrimWeatherTextures(CEnvironment& env, u32 limit, u32 inactive_idle_ms, u32 active_idle_ms)
{
	if (!limit)
		return 0;

	const u32 now = Device.dwTimeContinual;
	u32 released = 0;
	for (const auto* weathers : {&env.WeatherCycles, &env.WeatherFXs})
	{
		for (const auto& entry : *weathers)
		{
			// Keep recently used frames of the active cycle longer for time jumps.
			const u32 keep_recent_ms = &entry.second == env.CurrentWeather ? active_idle_ms : inactive_idle_ms;
			for (const CEnvDescriptor* desc : entry.second)
			{
				if (desc == env.Current[0] || desc == env.Current[1] ||
					(env.bWFX && (desc == env.WFX_end_desc[0] || desc == env.WFX_end_desc[1])))
					continue;
				auto& render = static_cast<dxEnvDescriptorRender&>(*desc->m_pDescriptor);
				if (now - render.last_used_time >= keep_recent_ms &&
					render.ReleaseTextures() && ++released == limit)
					return released;
			}
		}
	}
	return released;
}

dxEnvironmentRender::dxEnvironmentRender()
{
	tsky0 = DEV->CreateTextureRef("$user$sky0");
	tsky1 = DEV->CreateTextureRef("$user$sky1");
}

void dxEnvironmentRender::OnFrame(CEnvironment& env)
{
	dxEnvDescriptorMixerRender& mixRen = *(dxEnvDescriptorMixerRender*)&*env.CurrentEnv->m_pDescriptorMixer;

	if (::Render->get_generation() == IRender_interface::GENERATION_R2)
	{
		//. very very ugly hack
		if (HW.Caps.raster_major >= 3 && HW.Caps.geometry.bVTF)
		{
			// tonemapping in VS
			mixRen.sky_r_textures.push_back(mk_pair(u32(D3DVERTEXTEXTURESAMPLER0), tonemap)); //. hack
			mixRen.sky_r_textures_env.push_back(mk_pair(u32(D3DVERTEXTEXTURESAMPLER0), tonemap)); //. hack
			mixRen.clouds_r_textures.push_back(mk_pair(u32(D3DVERTEXTEXTURESAMPLER0), tonemap)); //. hack
		}
		else
		{
			// tonemapping in PS
			mixRen.sky_r_textures.push_back(mk_pair(2, tonemap)); //. hack
			mixRen.sky_r_textures_env.push_back(mk_pair(2, tonemap)); //. hack
			mixRen.clouds_r_textures.push_back(mk_pair(2, tonemap)); //. hack
		}
	}

	//. Setup skybox textures, somewhat ugly
	ID3DBaseTexture* e0 = mixRen.sky_r_textures[0].second->surface_get();
	ID3DBaseTexture* e1 = mixRen.sky_r_textures[1].second->surface_get();

	tsky0->surface_set(e0);
	_RELEASE(e0);
	tsky1->surface_set(e1);
	_RELEASE(e1);

	// ******************** Environment params (setting)
	//	TODO: DX10: Implement environment parameters setting for DX10 (if necessary)
}

void dxEnvironmentRender::OnLoad()
{
	tonemap = DEV->CreateTextureRef("$user$tonemap"); //. hack
}

void dxEnvironmentRender::OnUnload()
{
	tonemap = 0;
}

void dxEnvironmentRender::RenderSky(CEnvironment& env, bool OnlyMV)
{
	// clouds_sh.create		("clouds","null");
	//. this is the bug-fix for the case when the sky is broken
	//. for some unknown reason the geoms happen to be invalid sometimes
	//. if vTune show this in profile, please add simple cache (move-to-forward last found) 
	//. to the following functions:
	//.		CResourceManager::_CreateDecl
	//.		CResourceManager::CreateGeom
	if (env.bNeed_re_create_env)
	{
		sh_2sky.create(&m_b_skybox, "skybox_2t");
		sh_2geom.create(v_skybox_fvf, RCache.Vertex.Buffer(), RCache.Index.Buffer());
		clouds_sh.create("clouds", "null");
		clouds_geom.create(v_clouds_fvf, RCache.Vertex.Buffer(), RCache.Index.Buffer());
		env.bNeed_re_create_env = FALSE;
	}
	::Render->rmFar();

	dxEnvDescriptorMixerRender& mixRen = *(dxEnvDescriptorMixerRender*)&*env.CurrentEnv->m_pDescriptorMixer;

	// draw sky box
	Fmatrix mSky;
	mSky.rotateY(env.CurrentEnv->sky_rotation);
	mSky.translate_over(Device.vCameraPosition);

	u32 i_offset, v_offset;
	u32 C = color_rgba(iFloor(env.CurrentEnv->sky_color.x * 255.f), iFloor(env.CurrentEnv->sky_color.y * 255.f),
	                   iFloor(env.CurrentEnv->sky_color.z * 255.f), iFloor(env.CurrentEnv->weight * 255.f));

	// Fill index buffer
	u16* pib = RCache.Index.Lock(20 * 3, i_offset);
	CopyMemory(pib, hbox_faces, 20*3*2);
	RCache.Index.Unlock(20 * 3);

	// Fill vertex buffer
	v_skybox* pv = (v_skybox*)RCache.Vertex.Lock(12, sh_2geom.stride(), v_offset);
	for (u32 v = 0; v < 12; v++) pv[v].set(hbox_verts[v * 2], C, hbox_verts[v * 2 + 1]);
	RCache.Vertex.Unlock(12, sh_2geom.stride());

	// Apply skybox matrix
	RCache.set_xform_world(mSky);

	if (OnlyMV)
	{
		RCache.set_xform_world_prev(mSky_prev);
		mSky_prev = mSky;

		RCache.set_Geometry(sh_2geom);
		RCache.set_Shader(sh_2sky);
		RCache.set_Element(sh_2sky->E[1]);
		RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, 12, i_offset, 20);

		RCache.set_xform_world_prev(Fidentity);
	}
	else
	{
		RCache.set_Geometry(sh_2geom);
		RCache.set_Shader(sh_2sky);
		RCache.set_Element(sh_2sky->E[0]);
		RCache.set_Textures(&mixRen.sky_r_textures);
		RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, 12, i_offset, 20);
	}

	// Sun
	::Render->rmNormal();

	if (!OnlyMV)
	{
		//
		// This hack is done to make sure that the state is set for sure:
		// The state may be not set by RCache if the state is changed using API SetRenderState() function before 
		// and the RCache flag will remain unchanged to it's old value. 
		// 
		RCache.set_Z(FALSE);
		RCache.set_Z(TRUE);
		env.eff_LensFlare->Render(TRUE, FALSE, FALSE);
		RCache.set_Z(FALSE);
	}
}

void dxEnvironmentRender::RenderClouds(CEnvironment& env)
{
	::Render->rmFar();

	Fmatrix mXFORM, mScale;
	mScale.scale(10, 0.4f, 10);
	mXFORM.rotateY(env.CurrentEnv->sky_rotation);
	mXFORM.mulB_43(mScale);
	mXFORM.translate_over(Device.vCameraPosition);

	Fvector wd0, wd1;
	Fvector4 wind_dir;
	wd0.setHP(PI_DIV_4, 0);
	wd1.setHP(PI_DIV_4 + PI_DIV_8, 0);
	wind_dir.set(wd0.x, wd0.z, wd1.x, wd1.z).mul(0.5f).add(0.5f).mul(255.f);
	u32 i_offset, v_offset;
	u32 C0 = color_rgba(iFloor(wind_dir.x), iFloor(wind_dir.y), iFloor(wind_dir.w), iFloor(wind_dir.z));
	u32 C1 = color_rgba(iFloor(env.CurrentEnv->clouds_color.x * 255.f), iFloor(env.CurrentEnv->clouds_color.y * 255.f),
	                    iFloor(env.CurrentEnv->clouds_color.z * 255.f), iFloor(env.CurrentEnv->clouds_color.w * 255.f));

	// Fill index buffer
	u16* pib = RCache.Index.Lock(env.CloudsIndices.size(), i_offset);
	CopyMemory(pib, &env.CloudsIndices.front(), env.CloudsIndices.size()*sizeof(u16));
	RCache.Index.Unlock(env.CloudsIndices.size());

	// Fill vertex buffer
	v_clouds* pv = (v_clouds*)RCache.Vertex.Lock(env.CloudsVerts.size(), clouds_geom.stride(), v_offset);
	for (FvectorIt it = env.CloudsVerts.begin(); it != env.CloudsVerts.end(); it++, pv++)
		pv->set(*it, C0, C1);
	RCache.Vertex.Unlock(env.CloudsVerts.size(), clouds_geom.stride());

	// Render
	RCache.set_xform_world(mXFORM);
	RCache.set_Geometry(clouds_geom);
	RCache.set_Shader(clouds_sh);
	dxEnvDescriptorMixerRender& mixRen = *(dxEnvDescriptorMixerRender*)&*env.CurrentEnv->m_pDescriptorMixer;
	RCache.set_Textures(&mixRen.clouds_r_textures);
	RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, env.CloudsVerts.size(), i_offset, env.CloudsIndices.size() / 3);

	::Render->rmNormal();
}

void dxEnvironmentRender::OnDeviceCreate()
{
	sh_2sky.create(&m_b_skybox, "skybox_2t");
	sh_2geom.create(v_skybox_fvf, RCache.Vertex.Buffer(), RCache.Index.Buffer());
	clouds_sh.create("clouds", "null");
	clouds_geom.create(v_clouds_fvf, RCache.Vertex.Buffer(), RCache.Index.Buffer());
}

void dxEnvironmentRender::OnDeviceDestroy()
{
	tsky0->surface_set(NULL);
	tsky1->surface_set(NULL);

	sh_2sky.destroy();
	sh_2geom.destroy();
	clouds_sh.destroy();
	clouds_geom.destroy();
}
